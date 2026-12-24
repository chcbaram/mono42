#include "service/rf/rf_peer.h"
#include "service/rf/rf_link.h"
#include "service/rf/rf.h"

#define PEER_REQ_MS       500
#define PEER_ROOM_MS      3000                    // 이만큼 광고가 안 보이면 목록에서 뺀다
#define PEER_PING_MS      37                      // 게임 한 프레임
#define PEER_HIST_MAX     256                     // 1 ms 씩, 마지막 칸은 그 이상

#define PEER_RX_LEN       4096                    // 2 의 거듭제곱. [길이 u8][메시지] 를 이어 담는다
#define PEER_RX_MASK      (PEER_RX_LEN - 1)

#define PEER_MSG_PING     0xF0                    // [seq u16][보낸 시각 us u32] → 받은 쪽 rf 스레드가 PONG 으로 바꿔 돌려준다
#define PEER_MSG_PONG     0xF1

typedef struct
{
  rf_link_state_t   st;
  volatile uint8_t  state;
  bool              is_hold;                      // studio 쪽을 끄고 있다
  bool              is_pc;                        // 그 전에 studio 쪽이 켜져 있었다
  volatile int      found_cnt;
  rf_peer_found_t   found[RF_PEER_FOUND_MAX];
  uint32_t          found_ms[RF_PEER_FOUND_MAX];
  uint32_t          rx_msgs;
  uint32_t          rx_over;                      // 자리가 없어 버린 메시지
  volatile uint32_t rx_in;                        // rf 스레드가 넣고, 받는 스레드가 뺀다
  volatile uint32_t rx_out;
  volatile uint32_t rx_start;                     // 이번 연결의 첫 바이트 — 앞 연결에서 남은 것은 버린다
  volatile uint32_t gen;
  uint32_t          rx_gen;
  uint8_t           rx_buf[PEER_RX_LEN];

  // ping
  volatile uint32_t pong_cnt;
  volatile uint32_t pong_bad;                     // 차례가 어긋난 것
  uint16_t          pong_seq;
  uint32_t          max_us;
  uint32_t          echo_cnt;                     // 상대의 ping 에 답한 수
  uint16_t          hist[PEER_HIST_MAX];
  uint8_t           echo[1 + 7];                  // rf 스레드
} peer_t;

static peer_t pr PSRAM_BSS;                       // 0 으로 시작하지 않는다 → rfPeerInit




void rfPeerInit(void)
{
  memset(&pr, 0, sizeof(pr));
}

void rfPeerReset(void)
{
  pr.state     = RF_LINK_OFF;
  pr.found_cnt = 0;
}

uint8_t rfPeerState(void)
{
  return rfIsReady() ? pr.state : RF_LINK_OFF;
}

static bool peerBegin(void)
{
  if (!(rfGetCaps() & RF_CAP_PEER))
    return false;
  if (!pr.is_hold)
  {
    pr.is_hold = true;
    pr.is_pc   = rfLinkIsOn();
    if (pr.is_pc)
      rfLinkSet(false);
  }
  pr.state = RF_LINK_OFF;                         // 앞 일의 상태를 새 일의 것으로 보지 않게
  return true;
}

bool rfPeerHost(const rf_peer_host_t *p_host)
{
  return peerBegin() && rfRequest(RF_CMD_LINK_HOST, p_host, sizeof(*p_host), NULL, 0, NULL, PEER_REQ_MS) == OK;
}

bool rfPeerScan(void)
{
  uint8_t on = 1;

  if (!peerBegin())
    return false;
  pr.found_cnt = 0;
  return rfRequest(RF_CMD_LINK_SCAN, &on, 1, NULL, 0, NULL, PEER_REQ_MS) == OK;
}

bool rfPeerJoin(int idx)
{
  rf_peer_found_t f;

  if (!rfPeerFound(idx, &f, NULL) || !peerBegin())
    return false;
  return rfRequest(RF_CMD_LINK_OPEN, f.addr, sizeof(f.addr), NULL, 0, NULL, PEER_REQ_MS) == OK;
}

void rfPeerClose(void)
{
  if (rfIsReady())
    rfRequest(RF_CMD_LINK_CLOSE, NULL, 0, NULL, 0, NULL, PEER_REQ_MS);
  if (pr.is_hold)
  {
    pr.is_hold = false;
    if (pr.is_pc)
      rfLinkSet(true);
  }
}

int rfPeerFoundCount(void)
{
  return pr.found_cnt;
}

bool rfPeerFound(int idx, rf_peer_found_t *p_found, uint32_t *p_age_ms)
{
  if (idx < 0 || idx >= pr.found_cnt)
    return false;
  *p_found = pr.found[idx];
  if (p_age_ms != NULL)
    *p_age_ms = millis() - pr.found_ms[idx];
  return true;
}

void rfPeerName(char name[RF_PEER_NAME_LEN + 1])
{
  rf_info_t ri;

  rfGetInfo(&ri);
  snprintf(name, RF_PEER_NAME_LEN + 1, "%02X%02X", ri.mac[4], ri.mac[5]);
}

static void rxPut(const uint8_t *p, uint32_t length)
{
  uint32_t in = pr.rx_in;

  if (PEER_RX_LEN - (in - pr.rx_out) < length + 1)
  {
    pr.rx_over++;
    return;
  }
  pr.rx_buf[in++ & PEER_RX_MASK] = (uint8_t)length;
  for (uint32_t i = 0; i < length; i++)
    pr.rx_buf[in++ & PEER_RX_MASK] = p[i];
  __dmb();                                        // 읽는 쪽은 다른 코어일 수 있다
  pr.rx_in = in;
}

uint32_t rfPeerRecv(void *p_data, uint32_t max)
{
  uint8_t *p = p_data;
  uint32_t out, n;

  if (pr.rx_gen != pr.gen)
  {
    pr.rx_gen = pr.gen;
    __dmb();
    pr.rx_out = pr.rx_start;
  }
  out = pr.rx_out;
  if (out == pr.rx_in)
    return 0;
  __dmb();
  n = pr.rx_buf[out++ & PEER_RX_MASK];
  for (uint32_t i = 0; i < n; i++, out++)
  {
    if (i < max)
      p[i] = pr.rx_buf[out & PEER_RX_MASK];
  }
  __dmb();
  pr.rx_out = out;
  return n < max ? n : max;
}

bool rfPeerSend(const void *p_data, uint32_t length)
{
  uint8_t buf[1 + RF_PEER_CHUNK];

  if (length < 1 || length > RF_PEER_CHUNK || rfPeerState() != RF_LINK_OPEN)
    return false;
  buf[0] = RF_LINK_PEER;
  memcpy(&buf[1], p_data, length);
  return rfSend(RF_CMD_LINK_DATA, buf, 1 + length);
}

// 같은 방이면 고치고, 없으면 더한다. 차례는 바꾸지 않는다 (고르는 중에 줄이 움직이지 않게)
static void foundPut(const rf_peer_found_t *p)
{
  int n = pr.found_cnt, idx = n;

  for (int i = 0; i < n; i++)
  {
    if (memcmp(pr.found[i].addr, p->addr, sizeof(p->addr)) == 0)
    {
      idx = i;
      break;
    }
    if (idx == n && millis() - pr.found_ms[i] > PEER_ROOM_MS && n == RF_PEER_FOUND_MAX)
      idx = i;
  }
  if (idx >= RF_PEER_FOUND_MAX)
    return;
  pr.found[idx]    = *p;
  pr.found_ms[idx] = millis();
  if (idx == n)
  {
    __dmb();
    pr.found_cnt = n + 1;
  }
}

static void msgProcess(const uint8_t *p, uint32_t length)
{
  pr.rx_msgs++;
  if (p[0] == PEER_MSG_PING && length == 7)
  {
    pr.echo[0] = RF_LINK_PEER;
    memcpy(&pr.echo[1], p, 7);
    pr.echo[1] = PEER_MSG_PONG;
    pr.echo_cnt++;
    rfSend(RF_CMD_LINK_DATA, pr.echo, sizeof(pr.echo));
  }
  if (p[0] == PEER_MSG_PONG && length == 7)
  {
    uint16_t seq;
    uint32_t t;

    memcpy(&seq, &p[1], 2);
    memcpy(&t, &p[3], 4);
    t = time_us_32() - t;
    if (seq != pr.pong_seq)
      pr.pong_bad++;
    pr.pong_seq = seq + 1;
    if (t > pr.max_us)
      pr.max_us = t;
    t /= 1000;
    pr.hist[t < PEER_HIST_MAX ? t : PEER_HIST_MAX - 1]++;
    pr.pong_cnt++;
  }
  if (p[0] < 0xF0)
    rxPut(p, length);
}

bool rfPeerProcess(const cmd_packet_t *pkt)
{
  if (pkt->cmd == RF_EVT_LINK_FOUND)
  {
    if (pkt->length >= sizeof(rf_peer_found_t))
    {
      rf_peer_found_t f;

      memcpy(&f, pkt->data, sizeof(f));
      foundPut(&f);
    }
    return true;
  }
  if (pkt->length < 2 || pkt->data[0] != RF_LINK_PEER)
    return false;
  if (pkt->cmd == RF_EVT_LINK_STATE)
  {
    memset(&pr.st, 0, sizeof(pr.st));
    memcpy(&pr.st, pkt->data, pkt->length < sizeof(pr.st) ? pkt->length : sizeof(pr.st));
    if (pr.st.state == RF_LINK_OPEN && pr.state != RF_LINK_OPEN)
    {
      pr.rx_start = pr.rx_in;
      __dmb();
      pr.gen++;
    }
    pr.state = pr.st.state;
    return true;
  }
  if (pkt->cmd == RF_CMD_LINK_DATA)
  {
    msgProcess(&pkt->data[1], pkt->length - 1);
    return true;
  }
  return false;
}


#if CLI_USE(HW_RF)
static const char *const st_str[] = {"off", "hosting", "connected", "open", "scanning", "joining"};

static const char *stStr(uint8_t st)
{
  return st < sizeof(st_str) / sizeof(st_str[0]) ? st_str[st] : "?";
}

// 게임처럼 프레임마다 메시지를 보내고 왕복 시간을 잰다. 상대도 같이 돌려도 된다
static void peerPing(uint32_t sec, uint32_t period)
{
  uint8_t  msg[7] = {PEER_MSG_PING};
  uint32_t sent = 0, fail = 0, pre, sum = 0;
  static const uint32_t due[3] = {50, 95, 99};
  uint32_t pct[3] = {0};

  if (rfPeerState() != RF_LINK_OPEN)
  {
    cliPrintf("not open\n");
    return;
  }
  memset(pr.hist, 0, sizeof(pr.hist));
  pr.pong_cnt = pr.pong_bad = pr.max_us = 0;
  pr.pong_seq = 0;

  pre = millis();
  while (millis() - pre < sec * 1000 && rfPeerState() == RF_LINK_OPEN && cliKeepLoop())
  {
    uint16_t seq = (uint16_t)sent;
    uint32_t t   = time_us_32();

    memcpy(&msg[1], &seq, 2);
    memcpy(&msg[3], &t, 4);
    if (rfPeerSend(msg, sizeof(msg))) sent++;
    else                              fail++;
    while (millis() - pre < (sent + fail) * period)
      delay(1);
  }
  delay(300);

  uint32_t n = pr.pong_cnt;
  for (uint32_t i = 0, k = 0; i < PEER_HIST_MAX && k < 3; i++)
  {
    sum += pr.hist[i];
    while (k < 3 && n > 0 && sum * 100 >= n * due[k])
      pct[k++] = i + 1;                           // 이 ms 안에
  }
  uint32_t in1 = 0;
  for (uint32_t i = 0; i < PEER_PING_MS; i++)
    in1 += pr.hist[i];
  cliPrintf("ping    : sent %u, back %u, lost %u, order err %u, send fail %u\n", (unsigned)sent, (unsigned)n, (unsigned)(sent - n),
            (unsigned)pr.pong_bad, (unsigned)fail);
  cliPrintf("rtt     : 50%% %u ms, 95%% %u ms, 99%% %u ms, max %u.%u ms\n", (unsigned)pct[0], (unsigned)pct[1], (unsigned)pct[2],
            (unsigned)(pr.max_us / 1000), (unsigned)(pr.max_us / 100 % 10));
  cliPrintf("frame   : over %d ms %u\n", PEER_PING_MS, (unsigned)(n - in1));
}

void rfPeerCli(cli_args_t *args)
{
  if (args->argc == 2 && args->isStr(1, "info"))
  {
    uint8_t         conn = RF_LINK_PEER;
    rf_link_state_t st;

    if (rfRequest(RF_CMD_LINK_GET, &conn, 1, &st, sizeof(st), NULL, PEER_REQ_MS) != OK || st.conn != RF_LINK_PEER)
    {
      cliPrintf("no answer (old module?)\n");
      return;
    }
    cliPrintf("peer    : %s (app %s), last down 0x%02X\n", stStr(st.state), stStr(rfPeerState()), st.reason);
    cliPrintf("link    : mtu %d, interval %d.%02d ms, phy tx %dM rx %dM, len tx %d rx %d, rssi %d\n", st.mtu,
              st.interval * 5 / 4, st.interval * 125 % 100, st.tx_phy, st.rx_phy, st.tx_len, st.rx_len, st.rssi);
    cliPrintf("msg     : rx %u, echo %u, module sent %u B, got %u B, lost %u B\n", (unsigned)pr.rx_msgs, (unsigned)pr.echo_cnt,
              (unsigned)st.taken, (unsigned)st.rx_bytes, (unsigned)st.rx_lost);
    return;
  }
  if (args->argc == 2 && args->isStr(1, "host"))
  {
    rf_peer_host_t h = {0};
    char           name[RF_PEER_NAME_LEN + 1];

    rfPeerName(name);
    memcpy(h.name, name, 4);
    cliPrintf("host %s : %s\n", name, rfPeerHost(&h) ? "OK" : "fail");
    return;
  }
  if (args->argc == 2 && args->isStr(1, "scan"))
  {
    cliPrintf("scan : %s\n", rfPeerScan() ? "OK" : "fail");
    return;
  }
  if (args->argc == 2 && args->isStr(1, "list"))
  {
    rf_peer_found_t f;

    uint32_t        age;

    for (int i = 0; rfPeerFound(i, &f, &age); i++)
      cliPrintf("%d : MONO42-%.6s, %d dBm, %d ms ago\n", i, f.host.name, f.rssi, (int)age);
    cliPrintf("%d found, %s\n", rfPeerFoundCount(), stStr(rfPeerState()));
    return;
  }
  if (args->argc == 3 && args->isStr(1, "join"))
  {
    cliPrintf("join : %s\n", rfPeerJoin(args->getData(2)) ? "OK" : "fail");
    return;
  }
  if (args->argc == 2 && args->isStr(1, "close"))
  {
    rfPeerClose();
    cliPrintf("close OK\n");
    return;
  }
  if (args->argc >= 2 && args->isStr(1, "ping"))
  {
    peerPing(args->argc >= 3 ? constrain(args->getData(2), 1, 3600) : 10, args->argc >= 4 ? constrain(args->getData(3), 5, 1000) : PEER_PING_MS);
    return;
  }
  cliPrintf("rf peer info|host|scan|list|join #|close : link to another MONO42\n");
  cliPrintf("rf peer ping [sec] [period ms]    : round trip, one message per game frame\n");
}
#endif
