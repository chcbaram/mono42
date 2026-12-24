#include "uart.h"


#ifdef _USE_HW_UART
#include "qbuffer.h"
#include "cli.h"
#include "uart_link.h"
#include <zephyr/drivers/uart.h>
#include <zephyr/drivers/clock_control.h>
#include <zephyr/drivers/clock_control/nrf_clock_control.h>

/*
 * uart — 두 채널
 *
 *   HW_UART_CH_CLI  (uart1, H2 헤더)  115200, 바이트 인터럽트. CLI · 로그
 *   HW_UART_CH_LINK (uart0, RP2350)   1 Mbps RTS/CTS, DMA (async API) 두 버퍼를 번갈아 받아 링버퍼로 옮긴다
 *
 * 1 Mbps 를 바이트 인터럽트로 받으면 초당 10 만 번이라 BLE 와 같이 돌 수 없다 → DMA.
 * ★ 32 MHz 크리스털 (HFXO) 을 켠 채로 둔다. 켜지 않으면 UART 가 내부 RC (오차 몇 %) 로 돌아 1 Mbps 가 깨질 수 있다.
 * 보내기는 끝날 때까지 기다리되 시간 제한이 있다. 앱이 멈춰 CTS 를 올린 채여도 여기가 멈추지 않는다.
 */

#define CLI_RX_LEN        256
#define LINK_RX_LEN       16384         // ★ RF_LINK_WINDOW (12 KB) + 머리보다 커야 한다. DMA 가 늘 비우므로 RTS 로는 막히지 않는다 → 작으면 넘쳐 잃는다
#define LINK_DMA_LEN      256
#define LINK_RX_IDLE_US   100           // 이만큼 조용하면 받은 데까지 넘긴다
#define LINK_TX_MS        2500          // 앱이 플래시를 64 KB 단위로 지우는 동안 (수백 ms) CTS 가 막힌다. 짧으면 보내던 패킷이 깨진다

typedef struct
{
  bool      is_open;
  uint32_t  baud;
  uint32_t  rx_cnt;
  uint32_t  tx_cnt;
  qbuffer_t q;
} uart_tbl_t;

static const struct device *const dev_cli  = DEVICE_DT_GET(DT_NODELABEL(uart1));
static const struct device *const dev_link = DEVICE_DT_GET(DT_NODELABEL(uart0));

static bool       is_init = false;
static uart_tbl_t uart_tbl[UART_MAX_CH];
static uint8_t    cli_rx[CLI_RX_LEN];
static uint8_t    link_rx[LINK_RX_LEN];
static uint8_t    link_dma[2][LINK_DMA_LEN];
static uint8_t    link_tx[HW_CMD_MAX_DATA_LENGTH + 16];     // DMA 는 RAM 만 읽는다
static uint8_t    link_dma_idx = 0;
static uint32_t   link_lost    = 0;
static uint32_t   link_restart = 0;

static K_SEM_DEFINE(sem_link_rx, 0, 1);
static K_SEM_DEFINE(sem_link_tx, 0, 1);
static K_MUTEX_DEFINE(mutex_link_tx);

#if CLI_USE(HW_UART)
static void cliUart(cli_args_t *args);
#endif




static void cliIsr(const struct device *dev, void *arg)
{
  uint8_t buf[16];
  int     len;

  while (uart_irq_update(dev) && uart_irq_is_pending(dev))
  {
    if (!uart_irq_rx_ready(dev))
      break;
    len = uart_fifo_read(dev, buf, sizeof(buf));
    if (len > 0)
      qbufferWrite(&uart_tbl[HW_UART_CH_CLI].q, buf, len);
  }
}

static bool hfxoStart(void)
{
  static struct onoff_client cli;
  struct onoff_manager *mgr = z_nrf_clock_control_get_onoff(CLOCK_CONTROL_NRF_SUBSYS_HF);
  int res;

  sys_notify_init_spinwait(&cli.notify);
  if (onoff_request(mgr, &cli) < 0)
    return false;
  for (int i = 0; i < 100; i++)                 // 보통 1 ms 안
  {
    if (sys_notify_fetch_result(&cli.notify, &res) == 0)
      return res >= 0;
    k_usleep(100);
  }
  return false;
}

static void linkRxStart(void)
{
  link_dma_idx = 0;
  uart_rx_enable(dev_link, link_dma[0], LINK_DMA_LEN, LINK_RX_IDLE_US);
}

static void linkEvt(const struct device *dev, struct uart_event *evt, void *arg)
{
  switch (evt->type)
  {
    case UART_RX_RDY:
      if (!qbufferWrite(&uart_tbl[HW_UART_CH_LINK].q, &evt->data.rx.buf[evt->data.rx.offset], evt->data.rx.len))
        link_lost += evt->data.rx.len;
      k_sem_give(&sem_link_rx);
      break;

    case UART_RX_BUF_REQUEST:
      link_dma_idx ^= 1;
      uart_rx_buf_rsp(dev, link_dma[link_dma_idx], LINK_DMA_LEN);
      break;

    case UART_RX_DISABLED:                  // 선 오류 (앱 리셋 때 등) 로 멈춘다 → 다시
      link_restart++;
      linkRxStart();
      break;

    case UART_TX_DONE:
    case UART_TX_ABORTED:
      k_sem_give(&sem_link_tx);
      break;

    default:
      break;
  }
}

bool uartInit(void)
{
  qbufferCreate(&uart_tbl[HW_UART_CH_CLI].q, cli_rx, CLI_RX_LEN);
  qbufferCreate(&uart_tbl[HW_UART_CH_LINK].q, link_rx, LINK_RX_LEN);
  uart_tbl[HW_UART_CH_CLI].baud  = 115200;
  uart_tbl[HW_UART_CH_LINK].baud = DT_PROP(DT_NODELABEL(uart0), current_speed);
  is_init = true;

#if CLI_USE(HW_UART)
  cliAdd("uart", cliUart);
#endif
  return true;
}

bool uartIsInit(void)
{
  return is_init;
}

// 속도는 보드 정의 (dts) 에서 정한다. baud 는 보지 않는다
bool uartOpen(uint8_t ch, uint32_t baud)
{
  if (ch >= UART_MAX_CH) return false;
  if (uart_tbl[ch].is_open) return true;

  if (ch == HW_UART_CH_CLI)
  {
    if (!device_is_ready(dev_cli)) return false;
    uart_irq_callback_user_data_set(dev_cli, cliIsr, NULL);
    uart_irq_rx_enable(dev_cli);
  }
  else
  {
    if (!device_is_ready(dev_link)) return false;
    if (!hfxoStart())
      logPrintf("[E_] uart : hfxo\r\n");
    uart_callback_set(dev_link, linkEvt, NULL);
    linkRxStart();
  }
  uart_tbl[ch].is_open = true;
  return true;
}

uint32_t uartAvailable(uint8_t ch)
{
  if (ch >= UART_MAX_CH) return 0;
  return qbufferAvailable(&uart_tbl[ch].q);
}

bool uartFlush(uint8_t ch)
{
  if (ch >= UART_MAX_CH) return false;
  qbufferFlush(&uart_tbl[ch].q);
  return true;
}

uint8_t uartRead(uint8_t ch)
{
  uint8_t ret = 0;

  if (ch >= UART_MAX_CH) return 0;
  qbufferRead(&uart_tbl[ch].q, &ret, 1);
  uart_tbl[ch].rx_cnt++;
  return ret;
}

static uint32_t linkWrite(const uint8_t *p_data, uint32_t length)
{
  uint32_t ret = 0;

  if (length > sizeof(link_tx)) return 0;

  k_mutex_lock(&mutex_link_tx, K_FOREVER);
  memcpy(link_tx, p_data, length);
  k_sem_reset(&sem_link_tx);
  if (uart_tx(dev_link, link_tx, length, SYS_FOREVER_US) == 0)
  {
    if (k_sem_take(&sem_link_tx, K_MSEC(LINK_TX_MS)) == 0)
    {
      ret = length;
    }
    else
    {
      uart_tx_abort(dev_link);
      k_sem_take(&sem_link_tx, K_MSEC(LINK_TX_MS));
    }
  }
  k_mutex_unlock(&mutex_link_tx);
  return ret;
}

uint32_t uartWrite(uint8_t ch, uint8_t *p_data, uint32_t length)
{
  uint32_t ret = 0;

  if (ch >= UART_MAX_CH || !uart_tbl[ch].is_open) return 0;

  if (ch == HW_UART_CH_CLI)
  {
    for (ret = 0; ret < length; ret++)
      uart_poll_out(dev_cli, p_data[ret]);
  }
  else
  {
    ret = linkWrite(p_data, length);
  }
  uart_tbl[ch].tx_cnt += ret;
  return ret;
}

uint32_t uartPrintf(uint8_t ch, const char *fmt, ...)
{
  char    buf[128];
  va_list args;
  int     len;

  va_start(args, fmt);
  len = vsnprintf(buf, sizeof(buf), fmt, args);
  va_end(args);
  if (len >= (int)sizeof(buf))
    len = sizeof(buf) - 1;
  return len > 0 ? uartWrite(ch, (uint8_t *)buf, len) : 0;
}

uint32_t uartGetBaud(uint8_t ch)
{
  return ch < UART_MAX_CH ? uart_tbl[ch].baud : 0;
}

uint32_t uartGetRxCnt(uint8_t ch)
{
  return ch < UART_MAX_CH ? uart_tbl[ch].rx_cnt : 0;
}

uint32_t uartGetTxCnt(uint8_t ch)
{
  return ch < UART_MAX_CH ? uart_tbl[ch].tx_cnt : 0;
}

bool uartLinkWait(uint32_t ms)
{
  return k_sem_take(&sem_link_rx, K_MSEC(ms)) == 0;
}

uint32_t uartLinkGetLost(void)
{
  return link_lost;
}


#if CLI_USE(HW_UART)
void cliUart(cli_args_t *args)
{
  if (args->argc == 1 && args->isStr(0, "info"))
  {
    for (int i = 0; i < UART_MAX_CH; i++)
      cliPrintf("%s : %d bps, rx %u, tx %u\n", i == HW_UART_CH_CLI ? "cli " : "link",
                (int)uart_tbl[i].baud, (unsigned)uart_tbl[i].rx_cnt, (unsigned)uart_tbl[i].tx_cnt);
    cliPrintf("link lost %u, rx restart %u\n", (unsigned)link_lost, (unsigned)link_restart);
    return;
  }
  cliPrintf("uart info\n");
}
#endif

#endif
