#include "module.h"
#include "service/rf/rf.h"
#include "service/storage/storage.h"
#include "ff.h"


/*
 * rf 스레드 — 모듈과의 UART 를 혼자 받는다
 *
 *   PROBE : RF_INFO 를 200 ms 마다 5 번. 답이 없으면 → 리셋 핀을 한 번 흔들고 다시 5 번 → NONE
 *   READY : 1 초마다 PING, 3 번 놓치면 PROBE 로
 *   NONE  : 가만히 있는다. 모듈이 살아나면 RF_READY 를 보내므로 그때 다시 찾는다
 *   HOLD  : SWD 로 굽는 중 — UART 핀을 놓고 기다린다
 *
 * cmd 스레드에 얹지 않은 까닭: 그쪽은 SD 쓰기 · 플래시 확정을 하는 동안 멈춘다 → 패드 입력이 끊긴다
 */
#define RF_PROBE_MS       200
#define RF_PROBE_MAX      5
#define RF_PING_MS        1000
#define RF_PING_MISS_MAX  3
#define RF_RX_WAIT_MS     50
#define RF_TEST_WAIT_MS   4000                  // rf test : 플래시를 지우는 동안의 멈춤이 아니라 잃은 패킷만 세게
#define RF_IMAGE_MAX      (992 * 1024)          // 모듈의 app_partition — 뒤 32 KB (패드 등록) 는 건드리지 않는다

typedef enum
{
  RF_ST_PROBE = 0,
  RF_ST_READY,
  RF_ST_NONE,
  RF_ST_HOLD,
} rf_state_t;

static const char *const state_str[] = {"probe", "ready", "none", "hold (swd)"};


static bool rfModuleInit(void);
static void rfThread(void const *arg);
#if CLI_USE(HW_RF)
static void cliRf(cli_args_t *args);
#endif

MODULE_DEF(rf)
{
  .name     = "rf",
  .priority = MODULE_PRI_NORMAL,
  .init     = rfModuleInit,
};

static cmd_driver_t        drv PSRAM_BSS;           // 정적 SRAM 을 늘리면 Lua 몫이 8 KB 단위로 준다 — 인터럽트가 안 쓰는 것은 PSRAM
static cmd_t              *p_cmd      = NULL;     // PSRAM (약 2.2 KB)
static SemaphoreHandle_t   mutex_tx   = NULL;     // cmd_t 의 보내기 버퍼
static SemaphoreHandle_t   mutex_req  = NULL;     // rfRequest 는 한 번에 하나
static SemaphoreHandle_t   sem_resp   = NULL;

static volatile rf_state_t state      = RF_ST_PROBE;
static volatile bool       hold_req   = false;
static rf_info_t           info PSRAM_BSS;
static uint32_t            rx_pkts    = 0;
static uint32_t            rx_errs    = 0;
static uint32_t            ready_cnt  = 0;        // RF_READY 를 받은 횟수 = 모듈이 부팅한 횟수
static uint32_t            ready_reason = 0;
static uint32_t            stall_ms   = 0;        // rf 스레드가 가장 오래 멈춘 시간 (플래시 지우기 등)
static uint32_t            drop_cnt   = 0;        // 받다 만 패킷을 버린 횟수
static uint32_t            lost_cnt   = 0;        // PING 이 끊긴 횟수
static volatile bool       is_log     = false;    // 모듈 로그를 CDC 1 로그로도 낸다

// rfRequest 가 기다리는 응답
static volatile uint16_t   wait_cmd   = 0;
static uint16_t            wait_err;
static void               *wait_buf;
static uint32_t            wait_max;
static uint32_t            wait_len;

// 모듈 로그 끝 부분 (PSRAM)
#define RF_LOG_LEN         4096
static char                log_buf[RF_LOG_LEN] PSRAM_BSS;
static volatile uint32_t   log_in     = 0;




bool rfModuleInit(void)
{
  p_cmd     = memMalloc(sizeof(cmd_t));
  mutex_tx  = xSemaphoreCreateMutex();
  mutex_req = xSemaphoreCreateMutex();
  sem_resp  = xSemaphoreCreateBinary();
  if (p_cmd == NULL || mutex_tx == NULL || mutex_req == NULL || sem_resp == NULL)
    return false;
  memset(p_cmd, 0, sizeof(cmd_t));
  memset(log_buf, 0, sizeof(log_buf));
  memset(&drv, 0, sizeof(drv));
  memset(&info, 0, sizeof(info));
  rfUartInit(&drv, RF_UART_BAUD);
  cmdInit(p_cmd, &drv);

#if CLI_USE(HW_RF)
  cliAdd("rf", cliRf);
#endif
  return threadCreate("rf", rfThread, NULL, _HW_DEF_THREAD_RF_PRI, _HW_DEF_THREAD_RF_STACK);
}

bool rfIsReady(void)
{
  return state == RF_ST_READY;
}

uint32_t rfGetCaps(void)
{
  return state == RF_ST_READY ? info.caps : 0;
}

static bool rfSend(uint16_t cmd, const void *p_data, uint32_t length)
{
  bool ret;

  xSemaphoreTake(mutex_tx, portMAX_DELAY);
  ret = cmdSendCmd(p_cmd, cmd, (uint8_t *)p_data, length);
  xSemaphoreGive(mutex_tx);
  return ret;
}

uint16_t rfRequest(uint16_t cmd, const void *p_data, uint32_t length, void *p_resp, uint32_t resp_max, uint32_t *p_resp_len, uint32_t timeout)
{
  uint16_t ret = ERR_CMD_RX_TIMEOUT;

  if (mutex_req == NULL || state == RF_ST_HOLD)
    return ret;

  xSemaphoreTake(mutex_req, portMAX_DELAY);
  xSemaphoreTake(sem_resp, 0);
  taskENTER_CRITICAL();
  wait_buf = p_resp;
  wait_max = p_resp ? resp_max : 0;
  wait_len = 0;
  wait_cmd = cmd;
  taskEXIT_CRITICAL();

  if (rfSend(cmd, p_data, length) && xSemaphoreTake(sem_resp, pdMS_TO_TICKS(timeout)) == pdTRUE)
    ret = wait_err;

  taskENTER_CRITICAL();                           // 늦게 온 응답이 없어진 버퍼에 쓰지 않게
  wait_cmd = 0;
  wait_buf = NULL;
  wait_max = 0;
  taskEXIT_CRITICAL();
  if (p_resp_len)
    *p_resp_len = wait_len;
  xSemaphoreGive(mutex_req);
  return ret;
}

static void rfReset(void)
{
  gpioPinWrite(BLE_RST, _DEF_LOW);
  gpioPinMode(BLE_RST, _DEF_OUTPUT);
  delay(2);
  p_cmd->state = 0;                               // 받다 만 패킷은 이어지지 않는다
  gpioPinMode(BLE_RST, _DEF_INPUT);               // 외부 풀업이 올린다
}

static void logPut(const uint8_t *p, uint32_t length)
{
  for (uint32_t i = 0; i < length; i++)
    log_buf[(log_in + i) % RF_LOG_LEN] = (char)p[i];
  log_in += length;
  if (is_log)
    logPrintf("[RF] %.*s", (int)length, (const char *)p);
}

// 응답 · 이벤트 하나. INFO · PING 응답이면 true
static bool rfProcess(bool *p_info, bool *p_ping)
{
  cmd_packet_t *pkt = &p_cmd->packet;

  if (pkt->err_code == ERR_CMD_CHECKSUM || pkt->err_code == ERR_CMD_MAX_LENGTH)
  {
    rx_errs++;
    return false;
  }
  rx_pkts++;

  if (pkt->type == PKT_TYPE_LOG)
  {
    logPut(pkt->data, pkt->length);
    return true;
  }
  if (pkt->type == PKT_TYPE_EVENT && pkt->cmd == RF_EVT_READY)
  {
    ready_cnt++;
    if (pkt->length >= sizeof(rf_ready_t))
      memcpy(&ready_reason, pkt->data, sizeof(ready_reason));
    state = RF_ST_PROBE;
    return true;
  }
  if (pkt->type != PKT_TYPE_RESP)
    return true;

  if (pkt->cmd == RF_CMD_INFO && pkt->err_code == OK)
  {
    memset(&info, 0, sizeof(info));
    memcpy(&info, pkt->data, pkt->length < sizeof(info) ? pkt->length : sizeof(info));
    info.version[sizeof(info.version) - 1] = 0;
    *p_info = true;
  }
  if (pkt->cmd == RF_CMD_PING)
    *p_ping = true;

  bool is_mine = false;
  taskENTER_CRITICAL();
  if (wait_cmd != 0 && pkt->cmd == wait_cmd)
  {
    wait_err = pkt->err_code;
    wait_len = pkt->length < wait_max ? pkt->length : wait_max;
    if (wait_len > 0)
      memcpy(wait_buf, pkt->data, wait_len);
    wait_cmd = 0;
    is_mine  = true;
  }
  taskEXIT_CRITICAL();
  if (is_mine)
    xSemaphoreGive(sem_resp);
  return true;
}

// 받을 것이 있고 쉰 시간이 RF_RX_GAP_MS 안이면 cmd.c 의 100 ms 제한을 넘긴다
static bool rfReceive(void)
{
  static uint32_t last_ms = 0;

  if (p_cmd->p_driver->available(p_cmd->p_driver->args) > 0)
  {
    if (millis() - last_ms < RF_RX_GAP_MS)
      p_cmd->pre_time = millis();
    else if (p_cmd->state != 0)                    // 0 = 첫 바이트를 기다리는 중 (cmd.c)
      drop_cnt++;
    last_ms = millis();
  }
  return cmdReceivePacket(p_cmd);
}

void rfThread(void const *arg)
{
  uint32_t pre_ms   = 0;
  uint32_t tries    = 0;
  uint32_t miss     = 0;
  bool     is_reset = false;

  (void)arg;
  logPrintf("[OK] Thread Started : RF\n");
  cmdOpen(p_cmd);

  while (1)
  {
    bool got_info = false, got_ping = false;
    rf_state_t pre_state;

    if (hold_req)
    {
      if (state != RF_ST_HOLD)
      {
        xSemaphoreTake(mutex_tx, portMAX_DELAY);  // 보내는 중이면 끝난 뒤에
        cmdClose(p_cmd);
        xSemaphoreGive(mutex_tx);
        state = RF_ST_HOLD;
      }
      delay(10);
      continue;
    }
    if (state == RF_ST_HOLD)
    {
      cmdOpen(p_cmd);
      state    = RF_ST_PROBE;
      tries    = 0;
      is_reset = false;
      pre_ms   = millis();                        // 갓 켜진 모듈이 뜰 시간
    }

    uint32_t wait_ms = millis();
    rfUartWait(RF_RX_WAIT_MS);
    wait_ms  = millis() - wait_ms;
    stall_ms = wait_ms > stall_ms ? wait_ms : stall_ms;
    pre_state = state;
    while (rfReceive())
      rfProcess(&got_info, &got_ping);
    if (state == RF_ST_PROBE && pre_state != RF_ST_PROBE)
    {
      tries  = 0;
      pre_ms = millis() - RF_PROBE_MS;
    }

    switch (state)
    {
      case RF_ST_PROBE:
        if (got_info)
        {
          if (info.proto != RF_PROTO_VER)
          {
            logPrintf("[E_] rf : proto %d != %d, update module (%s)\n", info.proto, RF_PROTO_VER, info.version);
            state = RF_ST_NONE;
            break;
          }
          state    = RF_ST_READY;
          miss     = 0;
          is_reset = false;
          pre_ms   = millis();
          logPrintf("[OK] rf : chip %d, %s, caps %X\n", info.chip, info.version, (unsigned)info.caps);
          break;
        }
        if (millis() - pre_ms >= RF_PROBE_MS)
        {
          pre_ms = millis();
          if (tries < RF_PROBE_MAX)
          {
            tries++;
            rfSend(RF_CMD_INFO, NULL, 0);
          }
          else if (!is_reset)
          {
            is_reset = true;
            tries    = 0;
            rfReset();
          }
          else
          {
            logPrintf("[E_] rf : no answer\n");
            state = RF_ST_NONE;
          }
        }
        break;

      case RF_ST_READY:
        if (got_ping)
          miss = 0;
        if (millis() - pre_ms >= RF_PING_MS)
        {
          pre_ms = millis();
          if (miss >= RF_PING_MISS_MAX)
          {
            lost_cnt++;
            logPrintf("[E_] rf : lost\n");
            state    = RF_ST_PROBE;
            tries    = RF_PROBE_MAX;              // 바로 리셋부터
            is_reset = false;
            break;
          }
          miss++;
          rfSend(RF_CMD_PING, NULL, 0);
        }
        break;

      default:
        break;
    }
  }
}


#if CLI_USE(HW_RF)
static bool rfHold(bool on)
{
  uint32_t pre = millis();

  hold_req = on;
  while (on && state != RF_ST_HOLD)
  {
    if (millis() - pre > 1000)
    {
      hold_req = false;
      return false;
    }
    delay(5);
  }
  return true;
}

static uint32_t crcUpdate(uint32_t crc, const uint8_t *p, uint32_t len)
{
  crc = ~crc;
  while (len--)
  {
    crc ^= *p++;
    for (int k = 0; k < 8; k++)
      crc = (crc >> 1) ^ (0xEDB88320 & (0 - (crc & 1)));
  }
  return ~crc;
}

static void cliSwdInfo(void)
{
  swd_nrf_info_t si;

  if (!swdNrfInfo(&si))
  {
    cliPrintf("swd info fail (ack %d, dpidr %08X)\n", swdGetAck(), (unsigned)si.dpidr);
    return;
  }
  cliPrintf("dpidr     : %08X\n", (unsigned)si.dpidr);
  cliPrintf("ctrl-ap   : %08X, %s\n", (unsigned)si.ctrl_idr, si.is_locked ? "LOCKED (rf swd unlock yes : erase all)" : "open");
  if (si.is_locked)
    return;
  cliPrintf("part      : %05X %c%c%c%c, flash %d KB\n", (unsigned)si.part,
            (char)(si.variant >> 24), (char)(si.variant >> 16), (char)(si.variant >> 8), (char)si.variant, (int)si.flash_kb);
  cliPrintf("approtect : %08X, pselreset %08X\n", (unsigned)si.uicr_approtect, (unsigned)si.uicr_pselreset);
  cliPrintf("vector    : %08X %08X%s\n", (unsigned)si.vector[0], (unsigned)si.vector[1], si.vector[0] == 0xFFFFFFFF ? " (blank)" : "");
}

// SD 의 .bin (플래시 0 부터) 을 굽는다. 바뀐 페이지만. 이미지 밖은 건드리지 않아 패드 등록이 남는다
static void cliSwdFlash(const char *p_path)
{
  uint8_t *img = NULL, *rd = NULL;
  uint32_t len = 0, wr_cnt = 0, sp, t0 = millis();
  bool     ok  = false;
  FILINFO  *p_fi = memMalloc(sizeof(FILINFO));

  if (p_fi != NULL && storageIsReady() && f_stat(p_path, p_fi) == FR_OK && p_fi->fsize > 256 && p_fi->fsize <= RF_IMAGE_MAX)
  {
    img = memMalloc((uint32_t)p_fi->fsize);
    rd  = memMalloc(SWD_NRF_PAGE);
    if (img != NULL && rd != NULL)
      ok = storageLoad(p_path, img, (uint32_t)p_fi->fsize, &len);
  }
  if (ok)
  {
    memcpy(&sp, img, 4);
    ok = (sp & 0xFFF00000) == 0x20000000;         // 첫 워드가 SRAM 의 스택 자리여야 nRF 이미지다
  }
  if (!ok)
  {
    cliPrintf("flash fail : bad file %s\n", p_path);
  }
  else
  {
    cliPrintf("image %s : %d B, crc %08X\n", p_path, (int)len, (unsigned)crcUpdate(0, img, len));
    ok = swdNrfHalt();
    for (uint32_t a = 0; ok && a < len; a += SWD_NRF_PAGE)
    {
      uint32_t n = len - a < SWD_NRF_PAGE ? len - a : SWD_NRF_PAGE;

      ok = swdNrfRead(a, rd, n);
      if (!ok || memcmp(rd, &img[a], n) == 0)
        continue;
      wr_cnt++;
      ok = swdNrfErasePage(a) && swdNrfWrite(a, &img[a], n) && swdNrfRead(a, rd, n) && memcmp(rd, &img[a], n) == 0;
      if (!ok)
        cliPrintf("flash fail : 0x%05X (ack %d)\n", (unsigned)a, swdGetAck());
      cliPrintf("\r%d %%", (int)((a + n) * 100 / len));
    }
    if (ok)
    {
      swdNrfRun();
      cliPrintf("\rflash OK : %d pages of %d, %d ms\n", (int)wr_cnt, (int)((len + SWD_NRF_PAGE - 1) / SWD_NRF_PAGE), (int)(millis() - t0));
    }
  }
  memFree(p_fi);
  memFree(img);
  memFree(rd);
}

// 모듈 플래시 전체 + UICR 4 KB (0x10001000) 를 SD 파일로 — 덮어쓰기 전에 남겨 둔다
static void cliSwdDump(const char *p_path)
{
  const uint32_t fl = 1024 * 1024;
  uint8_t *buf = memMalloc(fl + SWD_NRF_PAGE);
  uint32_t t0  = millis();
  bool     ok  = buf != NULL && swdNrfHalt();

  for (uint32_t a = 0; ok && a < fl + SWD_NRF_PAGE; a += SWD_NRF_PAGE)
    ok = swdNrfRead(a < fl ? a : 0x10001000, &buf[a], SWD_NRF_PAGE);
  swdNrfRun();
  if (ok)
    ok = storageSave(p_path, buf, fl + SWD_NRF_PAGE);
  cliPrintf("dump %s : %s, crc %08X, %d ms\n", p_path, ok ? "OK" : "fail", ok ? (unsigned)crcUpdate(0, buf, fl + SWD_NRF_PAGE) : 0, (int)(millis() - t0));
  memFree(buf);
}

static void cliRfTest(uint32_t sec)
{
  uint8_t *tx = memMalloc(RF_MAX_DATA), *rx = memMalloc(RF_MAX_DATA);
  uint32_t cnt = 0, bytes = 0, bad = 0, tmo = 0, max_us = 0, sum_us = 0, pre = millis();

  while (tx && rx && millis() - pre < sec * 1000 && cliKeepLoop())
  {
    uint32_t n = 1 + (cnt * 37) % RF_MAX_DATA, got = 0, us;

    for (uint32_t i = 0; i < n; i++)
      tx[i] = (uint8_t)(cnt * 7 + i * 13);
    us = micros();
    if (rfRequest(RF_CMD_ECHO, tx, n, rx, RF_MAX_DATA, &got, RF_TEST_WAIT_MS) != OK)
    {
      tmo++;
      cliPrintf("timeout : #%u, %u B, %u ms, stall max %u ms\n", (unsigned)cnt, (unsigned)n, (unsigned)((micros() - us) / 1000), (unsigned)stall_ms);
    }
    else if (got != n || memcmp(tx, rx, n) != 0)
      bad++;
    us = micros() - us;
    max_us = us > max_us ? us : max_us;
    sum_us += us / 16;
    cnt++;
    bytes += n;
  }
  pre = millis() - pre;
  cliPrintf("echo %u, bad %u, timeout %u, %u KB/s each way, avg %u us, max %u us\n", (unsigned)cnt, (unsigned)bad, (unsigned)tmo,
            (unsigned)(pre ? bytes / pre : 0), (unsigned)(cnt ? sum_us / cnt * 16 : 0), (unsigned)max_us);
  memFree(tx);
  memFree(rx);
}

void cliRf(cli_args_t *args)
{
  if (args->argc == 1 && args->isStr(0, "info"))
  {
    rf_ping_t ping;

    cliPrintf("state   : %s\n", state_str[state]);
    cliPrintf("rx      : %u pkts, err %u, uart err %u, tx timeout %u\n", (unsigned)rx_pkts, (unsigned)rx_errs,
              (unsigned)rfUartGetErr(), (unsigned)rfUartGetTxTimeout());
    cliPrintf("module  : boot %u (reason %08X), lost %u\n", (unsigned)ready_cnt, (unsigned)ready_reason, (unsigned)lost_cnt);
    cliPrintf("stall   : max %u ms, partial drop %u\n", (unsigned)stall_ms, (unsigned)drop_cnt);
    cliPrintf("irq     : core0 %u, core1 %u (only one should count)\n", (unsigned)rfUartGetIsrCnt(0), (unsigned)rfUartGetIsrCnt(1));
    if (state == RF_ST_READY)
    {
      cliPrintf("chip    : %d, %s, proto %d, caps %X, max %d B\n", info.chip, info.version, info.proto, (unsigned)info.caps, info.max_data);
      cliPrintf("mac     : %02X:%02X:%02X:%02X:%02X:%02X\n", info.mac[0], info.mac[1], info.mac[2], info.mac[3], info.mac[4], info.mac[5]);
      if (rfRequest(RF_CMD_PING, NULL, 0, &ping, sizeof(ping), NULL, 200) == OK)
        cliPrintf("uptime  : %u ms, rx %u, err %u, lost %u B\n", (unsigned)ping.uptime_ms, (unsigned)ping.rx_pkts, (unsigned)ping.rx_errs, (unsigned)ping.rx_lost);
    }
    return;
  }
  if (args->argc >= 1 && args->isStr(0, "test"))
  {
    cliRfTest(args->argc == 2 ? (uint32_t)args->getData(1) : 5);
    return;
  }
  if (args->argc == 1 && args->isStr(0, "reset"))
  {
    rfReset();
    cliPrintf("reset pin pulsed\n");
    return;
  }
  if (args->argc == 1 && args->isStr(0, "log"))
  {
    uint32_t end = log_in, pos = end > RF_LOG_LEN ? end - RF_LOG_LEN : 0;

    for (; pos < end; pos++)
      cliPrintf("%c", log_buf[pos % RF_LOG_LEN]);
    return;
  }
  if (args->argc == 2 && args->isStr(0, "log"))
  {
    is_log = args->isStr(1, "on");
    cliPrintf("log to CDC 1 : %d\n", is_log);
    return;
  }
  if (args->argc == 1 && args->isStr(0, "raw"))
  {
    uint8_t  b[64];
    uint32_t n = rfUartGetLast(b, sizeof(b));

    for (uint32_t i = 0; i < n; i++)
      cliPrintf("%02X%s", b[i], (i & 15) == 15 ? "\n" : " ");
    cliPrintf("\ncts %d rts %d tx %d rx %d\n", gpio_get(MONO42_BLE_CTS_PIN), gpio_get(MONO42_BLE_RTS_PIN),
              gpio_get(MONO42_BLE_TXD_PIN), gpio_get(MONO42_BLE_RXD_PIN));
    return;
  }
  if (args->argc >= 3 && args->isStr(0, "swd") && args->isStr(1, "rd"))
  {
    uint32_t addr = (uint32_t)strtoul(args->getStr(2), NULL, 0), cnt = args->argc == 4 ? (uint32_t)args->getData(3) : 1, v;

    if (rfHold(true))
    {
      if (swdOpen())
      {
        for (uint32_t i = 0; i < cnt; i++)
          cliPrintf("%08X : %s%08X\n", (unsigned)(addr + i * 4), swdNrfRd32(addr + i * 4, &v) ? "" : "fail ", (unsigned)v);
        swdClose();
      }
      rfHold(false);
    }
    return;
  }
  if (args->argc >= 2 && args->isStr(0, "swd"))
  {
    bool is_flash  = args->argc == 3 && args->isStr(1, "flash");
    bool is_dump   = args->argc == 3 && args->isStr(1, "dump");
    bool is_unlock = args->argc == 3 && args->isStr(1, "unlock") && args->isStr(2, "yes");
    bool is_info   = args->argc == 2 && args->isStr(1, "info");

    if (is_flash || is_dump || is_unlock || is_info)
    {
      if (!rfHold(true))
      {
        cliPrintf("rf busy\n");
        return;
      }
      if (!swdOpen())
      {
        cliPrintf("swd : no answer (ack %d)\n", swdGetAck());
      }
      else
      {
        if (is_info)
          cliSwdInfo();
        if (is_unlock)
          cliPrintf("unlock : %s\n", swdNrfUnlock() ? "OK (all erased)" : "fail");
        if (is_dump)
          cliSwdDump(args->getStr(2));
        if (is_flash)
          cliSwdFlash(args->getStr(2));
        swdClose();
      }
      rfHold(false);
      return;
    }
  }
  cliPrintf("rf info\n");
  cliPrintf("rf test [sec]          : echo over uart\n");
  cliPrintf("rf reset               : pulse reset pin\n");
  cliPrintf("rf log [on|off]        : module log (on : also to CDC 1 log)\n");
  cliPrintf("rf raw                 : last 64 bytes received, pin levels\n");
  cliPrintf("rf swd rd addr [n]     : read words while running\n");
  cliPrintf("rf swd info            : read chip over SWD\n");
  cliPrintf("rf swd flash path.bin  : program module from SD (changed pages only)\n");
  cliPrintf("rf swd dump path.bin   : flash 1 MB + UICR 4 KB to SD\n");
  cliPrintf("rf swd unlock yes      : CTRL-AP erase all, disable APPROTECT\n");
}
#endif
