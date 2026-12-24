#include "service/rf/rf_link.h"
#include "service/rf/rf.h"

#define RF_LINK_REQ_MS    500

typedef enum
{
  LINK_NONE = 0,                                  // 받은 것을 세기만 한다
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

bool rfLinkProcess(const cmd_packet_t *pkt)
{
  if (pkt->cmd == RF_EVT_LINK_STATE)
  {
    if (pkt->length >= sizeof(lk.st))
      memcpy(&lk.st, pkt->data, sizeof(lk.st));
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
      if (millis() - pre >= timeout)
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
    {"none", RF_LINK_TEST_OFF, LINK_NONE},   {"sink", RF_LINK_TEST_OFF, LINK_SINK},   {"echo", RF_LINK_TEST_OFF, LINK_ECHO},
    {"msrc", RF_LINK_TEST_SRC, LINK_NONE},   {"msink", RF_LINK_TEST_SINK, LINK_NONE}, {"mecho", RF_LINK_TEST_ECHO, LINK_NONE}};

  if (args->argc == 2 && args->isStr(1, "info"))
  {
    if (rfRequest(RF_CMD_LINK_GET, NULL, 0, &lk.st, sizeof(lk.st), NULL, RF_LINK_REQ_MS) != OK)
    {
      cliPrintf("no answer\n");
      return;
    }
    cliPrintf("link    : %s, mtu %d, interval %d.%02d ms, phy tx %dM rx %dM, len tx %d rx %d\n", st_str[lk.st.state & 3], lk.st.mtu,
              lk.st.interval * 5 / 4, lk.st.interval * 125 % 100, lk.st.tx_phy, lk.st.rx_phy, lk.st.tx_len, lk.st.rx_len);
    cliPrintf("module  : from pc %u B (lost %u)\n", (unsigned)lk.st.rx_bytes, (unsigned)lk.st.rx_lost);
    cliPrintf("app     : rx %u B (bad %u)\n", (unsigned)lk.rx_bytes, (unsigned)lk.rx_bad);
    return;
  }
  if (args->argc == 2 && (args->isStr(1, "on") || args->isStr(1, "off")))
  {
    uint8_t on = args->isStr(1, "on");

    cliPrintf("link %s : %s\n", on ? "on" : "off", rfRequest(RF_CMD_LINK_ADV, &on, 1, NULL, 0, NULL, RF_LINK_REQ_MS) == OK ? "OK" : "fail");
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
  cliPrintf("rf link info|on|off    : BLE to pc (test only, no pairing yet)\n");
  cliPrintf("rf link mode none|sink|echo|msrc|msink|mecho\n");
  cliPrintf("rf link src KB         : send pattern to pc\n");
}
#endif
