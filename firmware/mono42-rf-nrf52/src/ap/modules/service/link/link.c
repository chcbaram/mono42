#include "service/link/link.h"
#include "service/pad/pad.h"
#include "service/pc/pc.h"
#include "service/peer/peer.h"
#include "uart_link.h"
#include "rf_cmd.h"
#include <zephyr/drivers/hwinfo.h>
#include <zephyr/sys/reboot.h>
#include <zephyr/sys/ring_buffer.h>
#include <hal/nrf_ficr.h>
#include <hal/nrf_power.h>

BUILD_ASSERT(HW_CMD_MAX_DATA_LENGTH == RF_MAX_DATA);
BUILD_ASSERT(sizeof(rf_info_t) == 32);
BUILD_ASSERT(sizeof(_DEF_FIRMWATRE_VERSION) <= 16);


static bool     linkModuleInit(void);
static void     linkThread(void *a, void *b, void *c);
static void     cliLink(cli_args_t *args);

MODULE_DEF(link)
{
  .name     = "link",
  .priority = MODULE_PRI_NORMAL,
  .init     = linkModuleInit,
};

static K_THREAD_STACK_DEFINE(link_stack, _HW_DEF_THREAD_LINK_STACK);
static struct k_thread link_thread;
static K_MUTEX_DEFINE(mutex_send);              // cmd.tx_buffer 하나를 여러 스레드가 쓴다

RING_BUF_DECLARE(log_ring, 2048);
static struct k_spinlock log_lock;

static cmd_t        cmd;
static cmd_driver_t drv;
static uint32_t     rx_pkts   = 0;
static uint32_t     rx_errs   = 0;
static uint32_t     reset_reason;
static bool         is_heard  = false;          // 앱의 패킷을 한 번이라도 받았다 — 그 전에는 로그를 보내지 않고 모은다




static bool     drvOpen(void *args)      { return uartOpen(HW_UART_CH_LINK, RF_UART_BAUD); }
static bool     drvClose(void *args)     { return true; }
static uint32_t drvAvailable(void *args) { return uartAvailable(HW_UART_CH_LINK); }
static bool     drvFlush(void *args)     { return uartFlush(HW_UART_CH_LINK); }
static uint8_t  drvRead(void *args)      { return uartRead(HW_UART_CH_LINK); }
static uint32_t drvWrite(void *args, uint8_t *p_data, uint32_t length)
{
  return uartWrite(HW_UART_CH_LINK, p_data, length);
}

bool linkModuleInit(void)
{
  reset_reason = nrf_power_resetreas_get(NRF_POWER);
  nrf_power_resetreas_clear(NRF_POWER, reset_reason);     // 지우지 않으면 쌓인다

  drv.open      = drvOpen;
  drv.close     = drvClose;
  drv.available = drvAvailable;
  drv.flush     = drvFlush;
  drv.read      = drvRead;
  drv.write     = drvWrite;
  cmdInit(&cmd, &drv);
  cmdOpen(&cmd);

  k_thread_create(&link_thread, link_stack, K_THREAD_STACK_SIZEOF(link_stack), linkThread,
                  NULL, NULL, NULL, _HW_DEF_THREAD_LINK_PRI, 0, K_NO_WAIT);
  k_thread_name_set(&link_thread, "link");
  cliAdd("link", cliLink);
  return cmd.is_open;
}

static bool linkSend(CmdType_t type, uint16_t id, uint16_t err, const void *p_data, uint32_t length)
{
  bool ret;

  k_mutex_lock(&mutex_send, K_FOREVER);
  ret = cmdSend(&cmd, type, id, err, (uint8_t *)p_data, length);
  k_mutex_unlock(&mutex_send);
  return ret;
}

bool linkSendEvent(uint16_t id, const void *p_data, uint32_t length)
{
  return linkSend(PKT_TYPE_EVENT, id, OK, p_data, length);
}

// log.c 가 부른다 (어느 스레드에서도). 여기서 보내지 않고 모아 link 스레드가 보낸다
void logHook(const char *p_str, uint32_t length)
{
  k_spinlock_key_t key = k_spin_lock(&log_lock);

  ring_buf_put(&log_ring, (const uint8_t *)p_str, length);  // 넘치면 뒤를 버린다
  k_spin_unlock(&log_lock, key);
}

static void logFlush(void)
{
  static uint8_t buf[RF_MAX_DATA];

  while (is_heard)
  {
    k_spinlock_key_t key = k_spin_lock(&log_lock);
    uint32_t         len = ring_buf_get(&log_ring, buf, sizeof(buf));

    k_spin_unlock(&log_lock, key);
    if (len == 0 || !linkSend(PKT_TYPE_LOG, 0, OK, buf, len))
      break;
  }
}

void linkGetMac(uint8_t mac[6])
{
  uint32_t a0 = NRF_FICR->DEVICEADDR[0];
  uint32_t a1 = NRF_FICR->DEVICEADDR[1] | 0xC000;           // 고정 임의 주소 규칙 (위 두 비트 1) — BLE 가 쓰는 주소와 같다

  mac[0] = a1 >> 8;
  mac[1] = a1;
  mac[2] = a0 >> 24;
  mac[3] = a0 >> 16;
  mac[4] = a0 >> 8;
  mac[5] = a0;
}

static void infoMake(rf_info_t *p)
{
  memset(p, 0, sizeof(*p));
  p->proto    = RF_PROTO_VER;
  p->chip     = RF_CHIP_NRF52840;
  p->caps     = RF_CAP_STUDIO | RF_CAP_PEER;                              // 패드 코드는 있으나 실제 패드로 시험하지 않았다 (35-3 보류). 시험한 뒤 RF_CAP_PAD
  p->max_data = RF_MAX_DATA;
  linkGetMac(p->mac);
  strncpy(p->version, _DEF_FIRMWATRE_VERSION, sizeof(p->version) - 1);
}

static void linkProcess(void)
{
  cmd_packet_t *pkt = &cmd.packet;

  rx_pkts++;
  if (pkt->err_code != OK && pkt->type == PKT_TYPE_CMD)
  {
    rx_errs++;
    linkSend(PKT_TYPE_RESP, pkt->cmd, pkt->err_code, NULL, 0);
    return;
  }
  if (pkt->type != PKT_TYPE_CMD)
    return;
  is_heard = true;

  switch (pkt->cmd)
  {
    case RF_CMD_INFO:
    {
      rf_info_t info;
      infoMake(&info);
      linkSend(PKT_TYPE_RESP, pkt->cmd, OK, &info, sizeof(info));
      break;
    }

    case RF_CMD_PING:
    {
      rf_ping_t ping = {millis(), rx_pkts, rx_errs, uartLinkGetLost()};
      linkSend(PKT_TYPE_RESP, pkt->cmd, OK, &ping, sizeof(ping));
      break;
    }

    case RF_CMD_ECHO:
      linkSend(PKT_TYPE_RESP, pkt->cmd, OK, pkt->data, pkt->length);
      break;

    case RF_CMD_RESET:
      linkSend(PKT_TYPE_RESP, pkt->cmd, OK, NULL, 0);
      delay(5);
      sys_reboot(SYS_REBOOT_COLD);
      break;

    case RF_CMD_RADIO:
    case RF_CMD_PAD_SCAN:
    case RF_CMD_PAD_DISC:
    case RF_CMD_PAD_CLEAR:
      linkSend(PKT_TYPE_RESP, pkt->cmd, padCommand(pkt->cmd, pkt->data, pkt->length) ? OK : ERR_CMD_NO_CMD, NULL, 0);
      break;

    case RF_CMD_PAD_GET:
    {
      rf_pad_state_t st;
      padGetState(&st);
      linkSend(PKT_TYPE_RESP, pkt->cmd, OK, &st, sizeof(st));
      break;
    }

    case RF_CMD_LINK_DATA:                      // 응답하지 않는다. 치운 양은 LINK_CREDIT 로
      if (pkt->length > 0 && pkt->data[0] == RF_LINK_PEER)
        peerWrite(&pkt->data[1], pkt->length - 1);
      else
        pcWrite(pkt->data, pkt->length);
      break;

    case RF_CMD_LINK_ADV:
    case RF_CMD_LINK_TEST:
      linkSend(PKT_TYPE_RESP, pkt->cmd, pcCommand(pkt->cmd, pkt->data, pkt->length) ? OK : ERR_CMD_NO_CMD, NULL, 0);
      break;

    case RF_CMD_LINK_SCAN:
    case RF_CMD_LINK_OPEN:
    case RF_CMD_LINK_CLOSE:
    case RF_CMD_LINK_HOST:
      linkSend(PKT_TYPE_RESP, pkt->cmd, peerCommand(pkt->cmd, pkt->data, pkt->length) ? OK : ERR_CMD_NO_CMD, NULL, 0);
      break;

    case RF_CMD_LINK_GET:
    {
      rf_link_state_t st;
      if (pkt->length > 0 && pkt->data[0] == RF_LINK_PEER)
        peerGetState(&st);
      else
        pcGetState(&st);
      linkSend(PKT_TYPE_RESP, pkt->cmd, OK, &st, sizeof(st));
      break;
    }

    default:
      linkSend(PKT_TYPE_RESP, pkt->cmd, ERR_CMD_NO_CMD, NULL, 0);
      break;
  }
}

// 받을 것이 있고 쉰 시간이 RF_RX_GAP_MS 안이면 cmd.c 의 100 ms 제한을 넘긴다
static bool linkReceive(void)
{
  static uint32_t last_ms = 0;

  if (cmd.p_driver->available(cmd.p_driver->args) > 0)
  {
    if (millis() - last_ms < RF_RX_GAP_MS)
      cmd.pre_time = millis();
    last_ms = millis();
  }
  return cmdReceivePacket(&cmd);
}

void linkThread(void *a, void *b, void *c)
{
  rf_ready_t ready = {reset_reason};

  moduleIsReady();
  logPrintf("[OK] Thread Started : LINK, reset 0x%08X\n", reset_reason);
  linkSendEvent(RF_EVT_READY, &ready, sizeof(ready));

  while (1)
  {
    uartLinkWait(20);
    while (linkReceive())
      linkProcess();
    logFlush();
  }
}

void cliLink(cli_args_t *args)
{
  if (args->argc == 1 && args->isStr(0, "info"))
  {
    rf_info_t info;

    infoMake(&info);
    cliPrintf("version : %s, proto %d\n", info.version, info.proto);
    cliPrintf("mac     : %02X:%02X:%02X:%02X:%02X:%02X\n", info.mac[0], info.mac[1], info.mac[2], info.mac[3], info.mac[4], info.mac[5]);
    cliPrintf("rx      : %u (err %u, lost %u B)\n", (unsigned)rx_pkts, (unsigned)rx_errs, (unsigned)uartLinkGetLost());
    cliPrintf("heard   : %d\n", is_heard);
    return;
  }
  cliPrintf("link info\n");
}
