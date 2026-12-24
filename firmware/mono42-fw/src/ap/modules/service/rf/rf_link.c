#include "service/rf/rf_link.h"
#include "service/rf/rf.h"

#define RF_LINK_REQ_MS    500
#define RF_LINK_TX_MS     3000                    // 무선이 이만큼 막히면 그 패킷을 버린다
#define RF_LINK_RX_LEN    16384                   // 2 의 거듭제곱, RF_LINK_WINDOW 보다 크게
#define RF_LINK_RX_MASK   (RF_LINK_RX_LEN - 1)

_Static_assert((RF_LINK_RX_LEN & RF_LINK_RX_MASK) == 0 && RF_LINK_RX_LEN > RF_LINK_WINDOW, "rx ring");

typedef enum
{
  LINK_CMD = 0,                                   // 평소 : cmd 채널
  LINK_NONE,                                      // 시험 : 받은 것을 세기만 한다
  LINK_SINK,                                      // 시험 자료인지 보고 RF_LINK_ACK 마다 받은 양을 알린다
  LINK_ECHO,
} link_mode_t;

typedef struct
{
  rf_link_state_t   st;                           // 모듈이 마지막으로 알린 상태
  volatile uint32_t taken;
  uint32_t          sent;                         // taken 과 같은 눈금
  uint32_t          rx_bytes;
  uint32_t          rx_bad;
  uint32_t          ack;
  volatile uint8_t  mode;
  volatile bool     is_on;                        // 켜라고 했다
  volatile bool     is_open;
  volatile uint32_t gen;
  volatile uint8_t  bars;
  volatile uint32_t rx_in;                        // rf 스레드가 넣고 cmd 스레드가 뺀다
  volatile uint32_t rx_out;
  volatile uint32_t rx_start;                     // 이번 연결의 첫 바이트 — 앞 연결에서 남은 것은 버린다
  uint32_t          rx_gen;                       // cmd 스레드가 본 gen
  uint32_t          rx_over;                      // 자리가 없어 버린 바이트 (PC 가 창을 지키지 않았다)
  uint8_t           rx_buf[RF_LINK_RX_LEN];
  uint8_t           tx[1 + RF_LINK_CHUNK];        // rfLinkWrite (보내는 쪽은 하나)
  uint8_t           ack_buf[1 + 8];               // rf 스레드
} link_t;

static link_t            lk PSRAM_BSS;
static SemaphoreHandle_t sem_credit = NULL;




bool rfLinkInit(void)
{
  memset(&lk, 0, sizeof(lk));
  sem_credit = xSemaphoreCreateBinary();
  return sem_credit != NULL;
}

void rfLinkReset(void)
{
  lk.is_open  = false;
  lk.st.state = RF_LINK_OFF;
  xSemaphoreGive(sem_credit);                     // 자리를 기다리던 쪽을 풀어 준다
}

void rfLinkReady(void)
{
  uint8_t on = lk.is_on;

  rfSend(RF_CMD_LINK_ADV, &on, 1);                // 앱만 다시 떴을 때 남은 연결도 이것으로 끊긴다
}

void rfLinkSet(bool on)
{
  lk.is_on = on;
  lk.mode  = LINK_CMD;
  if (rfIsReady())
    rfLinkReady();
}

bool rfLinkIsOn(void)     { return lk.is_on; }
bool rfLinkIsOpen(void)   { return lk.is_open && rfIsReady(); }
uint32_t rfLinkGen(void)  { return lk.gen; }

// 문턱값은 어림이다 (35 14절). 경계에서 떨리지 않게 내려갈 때는 3 dB 더 약해져야 한다
static void barsUpdate(void)
{
  static const int8_t th[4] = {-127, -80, -70, -60};
  int n = 0;

  if (lk.is_open)
  {
    for (int k = 0; k < 4 && lk.st.rssi != 0; k++)   // 0 = 아직 재지 않았다 → 한 칸
      n += lk.st.rssi >= th[k] - (k < lk.bars ? 3 : 0);
    n = n < 1 ? 1 : n;
  }
  lk.bars = (uint8_t)n;
}

int rfLinkBars(void)
{
  return lk.bars;
}

static void stateSet(void)
{
  bool is_open = lk.st.state == RF_LINK_OPEN;

  if (is_open && !lk.is_open)
  {
    lk.sent     = lk.taken = lk.st.taken;         // 앱이 보낸 것은 열려 있을 때만 있으므로 눈금을 새로 맞춘다
    lk.rx_start = lk.rx_in;
    __dmb();
    lk.gen++;
  }
  lk.is_open = is_open;
  if (!is_open)
    xSemaphoreGive(sem_credit);
  barsUpdate();
}

bool rfLinkProcess(const cmd_packet_t *pkt)
{
  if (pkt->cmd == RF_EVT_LINK_STATE)
  {
    if (pkt->length >= 24)                        // 24 = 첫 판 (rssi 없음). 뒤에 더하기만 한다
    {
      memset(&lk.st, 0, sizeof(lk.st));
      memcpy(&lk.st, pkt->data, pkt->length < sizeof(lk.st) ? pkt->length : sizeof(lk.st));
      stateSet();
    }
    return true;
  }
  if (pkt->cmd == RF_EVT_LINK_CREDIT)
  {
    uint32_t v;

    if (pkt->length < 5 || pkt->data[0] != RF_LINK_PC)
      return true;
    memcpy(&v, &pkt->data[1], sizeof(v));
    lk.taken = v;
    xSemaphoreGive(sem_credit);
    return true;
  }
  if (pkt->cmd != RF_CMD_LINK_DATA)
    return false;
  if (pkt->length < 2 || pkt->data[0] != RF_LINK_PC)
    return true;

  const uint8_t *p = &pkt->data[1];
  uint32_t       n = pkt->length - 1;

  if (lk.mode == LINK_CMD)
  {
    uint32_t in = lk.rx_in;

    if (RF_LINK_RX_LEN - (in - lk.rx_out) < n)
    {
      lk.rx_over += n;
      return true;
    }
    for (uint32_t i = 0; i < n; i++)
      lk.rx_buf[(in + i) & RF_LINK_RX_MASK] = p[i];
    __dmb();                                      // 읽는 쪽은 다른 코어일 수 있다
    lk.rx_in     = in + n;
    lk.rx_bytes += n;
    return true;
  }
  if (lk.mode == LINK_SINK)
  {
    for (uint32_t i = 0; i < n; i++)
      lk.rx_bad += p[i] != RF_LINK_PATTERN(lk.rx_bytes + i);
  }
  lk.rx_bytes += n;
  if (lk.mode == LINK_SINK && lk.rx_bytes - lk.ack >= RF_LINK_ACK)
  {
    lk.ack        = lk.rx_bytes;
    lk.ack_buf[0] = RF_LINK_PC;
    memcpy(&lk.ack_buf[1], &lk.rx_bytes, 4);
    memcpy(&lk.ack_buf[5], &lk.rx_bad, 4);
    rfSend(RF_CMD_LINK_DATA, lk.ack_buf, sizeof(lk.ack_buf));
  }
  if (lk.mode == LINK_ECHO)
    rfSend(RF_CMD_LINK_DATA, pkt->data, pkt->length);
  return true;
}

bool rfLinkWrite(const uint8_t *p_data, uint32_t length, uint32_t timeout)
{
  while (length > 0)
  {
    uint32_t n   = length < RF_LINK_CHUNK ? length : RF_LINK_CHUNK;
    uint32_t pre = millis();

    while (lk.sent + n - lk.taken > RF_LINK_WINDOW)
    {
      if (millis() - pre >= timeout || !rfIsReady() || (lk.mode == LINK_CMD && !lk.is_open))
        return false;
      xSemaphoreTake(sem_credit, pdMS_TO_TICKS(10));
    }
    lk.tx[0] = RF_LINK_PC;
    memcpy(&lk.tx[1], p_data, n);
    if (!rfSend(RF_CMD_LINK_DATA, lk.tx, 1 + n))
      return false;
    lk.sent += n;
    p_data  += n;
    length  -= n;
  }
  return true;
}


//-- cmd 채널 (cmd 스레드)
//
static bool     drvOpen(void *args)  { return true; }
static bool     drvClose(void *args) { return true; }

static uint32_t drvAvailable(void *args)
{
  if (lk.rx_gen != lk.gen)
  {
    lk.rx_gen = lk.gen;
    __dmb();
    lk.rx_out = lk.rx_start;
  }
  return lk.rx_in - lk.rx_out;
}

static bool drvFlush(void *args)
{
  lk.rx_out = lk.rx_in;
  return true;
}

static uint8_t drvRead(void *args)
{
  uint32_t out = lk.rx_out;
  uint8_t  ret;

  if (out == lk.rx_in)
    return 0;
  __dmb();
  ret = lk.rx_buf[out & RF_LINK_RX_MASK];
  __dmb();
  lk.rx_out = out + 1;
  return ret;
}

static uint32_t drvWrite(void *args, uint8_t *p_data, uint32_t length)
{
  if (lk.mode != LINK_CMD || !rfLinkIsOpen())
    return 0;
  return rfLinkWrite(p_data, length, RF_LINK_TX_MS) ? length : 0;
}

bool rfLinkDriver(cmd_driver_t *p_driver)
{
  p_driver->open      = drvOpen;
  p_driver->close     = drvClose;
  p_driver->available = drvAvailable;
  p_driver->flush     = drvFlush;
  p_driver->read      = drvRead;
  p_driver->write     = drvWrite;
  return true;
}


#if CLI_USE(HW_RF)
static const char *const st_str[] = {"off", "advertising", "connected", "open"};

static bool modeSet(uint8_t test, link_mode_t mode)
{
  if (rfRequest(RF_CMD_LINK_TEST, &test, 1, NULL, 0, NULL, RF_LINK_REQ_MS) != OK ||
      rfRequest(RF_CMD_LINK_GET, NULL, 0, &lk.st, sizeof(lk.st), NULL, RF_LINK_REQ_MS) != OK)
    return false;
  lk.sent = lk.taken = lk.st.taken;
  lk.rx_bytes = lk.rx_bad = lk.ack = 0;
  lk.mode = mode;
  return true;
}

static void linkSrc(uint32_t kb)
{
  uint8_t *buf = memMalloc(RF_LINK_CHUNK);
  uint32_t len = kb * 1024, ofs = 0, pre;
  bool     ok  = buf != NULL && modeSet(RF_LINK_TEST_OFF, LINK_NONE);

  pre = millis();
  while (ok && ofs < len && cliKeepLoop())
  {
    uint32_t n = len - ofs < RF_LINK_CHUNK ? len - ofs : RF_LINK_CHUNK;

    for (uint32_t i = 0; i < n; i++)
      buf[i] = RF_LINK_PATTERN(ofs + i);
    ok   = rfLinkWrite(buf, n, 3000);
    ofs += n;
  }
  pre = millis() - pre;
  cliPrintf("src %s : %u B, %u ms, %u.%u KB/s\n", ok ? "OK" : "fail", (unsigned)ofs, (unsigned)pre,
            (unsigned)(pre ? ofs / pre : 0), (unsigned)(pre ? ofs * 10ULL / pre % 10 : 0));
  memFree(buf);
}

void rfLinkCli(cli_args_t *args)
{
  static const struct { const char *name; uint8_t test; uint8_t mode; } modes[] = {
    {"cmd",  RF_LINK_TEST_OFF, LINK_CMD},
    {"none", RF_LINK_TEST_OFF, LINK_NONE},   {"sink", RF_LINK_TEST_OFF, LINK_SINK},   {"echo", RF_LINK_TEST_OFF, LINK_ECHO},
    {"msrc", RF_LINK_TEST_SRC, LINK_NONE},   {"msink", RF_LINK_TEST_SINK, LINK_NONE}, {"mecho", RF_LINK_TEST_ECHO, LINK_NONE}};

  if (args->argc == 2 && args->isStr(1, "info"))
  {
    if (rfRequest(RF_CMD_LINK_GET, NULL, 0, &lk.st, sizeof(lk.st), NULL, RF_LINK_REQ_MS) != OK)
    {
      cliPrintf("no answer\n");
      return;
    }
    cliPrintf("radio   : %s, mode %d, opened %u\n", lk.is_on ? "on" : "off", lk.mode, (unsigned)lk.gen);
    cliPrintf("link    : %s, mtu %d, interval %d.%02d ms, phy tx %dM rx %dM, len tx %d rx %d, rssi %d (%d bars)\n", st_str[lk.st.state & 3], lk.st.mtu,
              lk.st.interval * 5 / 4, lk.st.interval * 125 % 100, lk.st.tx_phy, lk.st.rx_phy, lk.st.tx_len, lk.st.rx_len, lk.st.rssi, lk.bars);
    cliPrintf("module  : from pc %u B (lost %u)\n", (unsigned)lk.st.rx_bytes, (unsigned)lk.st.rx_lost);
    cliPrintf("app     : rx %u B (bad %u, over %u)\n", (unsigned)lk.rx_bytes, (unsigned)lk.rx_bad, (unsigned)lk.rx_over);
    return;
  }
  if (args->argc == 2 && (args->isStr(1, "on") || args->isStr(1, "off")))
  {
    rfLinkSet(args->isStr(1, "on"));
    cliPrintf("link %s : %s\n", lk.is_on ? "on" : "off", rfIsReady() ? "OK" : "no module");
    return;
  }
  if (args->argc == 3 && args->isStr(1, "mode"))
  {
    for (uint32_t i = 0; i < sizeof(modes) / sizeof(modes[0]); i++)
    {
      if (args->isStr(2, modes[i].name))
      {
        cliPrintf("mode %s : %s\n", modes[i].name, modeSet(modes[i].test, (link_mode_t)modes[i].mode) ? "OK" : "fail");
        return;
      }
    }
  }
  if (args->argc == 3 && args->isStr(1, "src"))
  {
    linkSrc((uint32_t)args->getData(2));
    return;
  }
  cliPrintf("rf link info|on|off    : BLE to pc (no pairing, off after boot)\n");
  cliPrintf("rf link mode cmd|none|sink|echo|msrc|msink|mecho : cmd = normal, others for tools/rf_link.py\n");
  cliPrintf("rf link src KB         : send pattern to pc\n");
}
#endif
