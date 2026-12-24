#include "rf_uart.h"


#ifdef _USE_HW_RF_UART
#include "hardware/uart.h"
#include "hardware/irq.h"

#define RF_UART           uart0
#define RF_UART_IRQ       UART0_IRQ
#define RF_UART_TX_MS     20
#define RF_UART_TX_STEP_MS 2            // 한 번에 이보다 많이 흐른 시간은 멈춰 있던 것으로 본다
#define RF_RX_MASK        (HW_RF_UART_RX_LEN - 1)

_Static_assert((HW_RF_UART_RX_LEN & RF_RX_MASK) == 0, "power of 2");


static uint8_t           rx_buf[HW_RF_UART_RX_LEN];     // 인터럽트가 쓴다 → SRAM
static volatile uint32_t rx_in      = 0;
static volatile uint32_t rx_out     = 0;
static volatile uint32_t err_cnt    = 0;
static volatile uint32_t isr_cnt[2] = {0, 0};        // 코어마다. 한쪽만 늘어야 한다
static uint32_t          tx_timeout = 0;
static bool              is_open    = false;
static SemaphoreHandle_t sem_rx     = NULL;
static SemaphoreHandle_t sem_tx     = NULL;
static const uint8_t *volatile tx_ptr  = NULL;       // 인터럽트가 FIFO 를 채운다. PSRAM 이어도 된다 (플래시를 지우는 동안은 인터럽트도 멈춘다)
static volatile uint32_t       tx_left = 0;




static void rfUartIsr(void)
{
  BaseType_t woken = pdFALSE;
  uint32_t   mis   = uart_get_hw(RF_UART)->mis;

  isr_cnt[get_core_num()]++;

  if (mis & UART_UARTMIS_TXMIS_BITS)
  {
    while (tx_left > 0 && uart_is_writable(RF_UART))
    {
      uart_get_hw(RF_UART)->dr = *tx_ptr++;
      tx_left--;
    }
    if (tx_left == 0)
    {
      hw_clear_bits(&uart_get_hw(RF_UART)->imsc, UART_UARTIMSC_TXIM_BITS);
      xSemaphoreGiveFromISR(sem_tx, &woken);
    }
  }

  while (uart_is_readable(RF_UART))
  {
    uint32_t dr;

    if (rx_in - rx_out >= HW_RF_UART_RX_LEN)
    {
      hw_clear_bits(&uart_get_hw(RF_UART)->imsc, UART_UARTIMSC_RXIM_BITS | UART_UARTIMSC_RTIM_BITS);
      break;
    }
    dr = uart_get_hw(RF_UART)->dr;
    if (dr & (UART_UARTDR_OE_BITS | UART_UARTDR_FE_BITS | UART_UARTDR_BE_BITS))
      err_cnt++;
    rx_buf[rx_in & RF_RX_MASK] = (uint8_t)dr;
    rx_in++;
  }
  if (mis & (UART_UARTMIS_RXMIS_BITS | UART_UARTMIS_RTMIS_BITS))
    xSemaphoreGiveFromISR(sem_rx, &woken);
  portYIELD_FROM_ISR(woken);
}

static bool rfOpen(void *args)
{
  uint32_t baud = args ? *(uint32_t *)args : 1000000;

  if (is_open)
    return true;
  if (sem_rx == NULL && (sem_rx = xSemaphoreCreateBinary()) == NULL)
    return false;
  if (sem_tx == NULL && (sem_tx = xSemaphoreCreateBinary()) == NULL)
    return false;

  rx_in = rx_out = 0;
  uart_init(RF_UART, baud);
  uart_set_hw_flow(RF_UART, true, true);
  // 모듈이 비어 있으면 선이 떠 있다. RX 는 쉬는 상태 (High), CTS 는 「받을 수 없음」 (High) 으로 읽히게 한다
  gpio_pull_up(MONO42_BLE_RXD_PIN);
  gpio_pull_up(MONO42_BLE_CTS_PIN);
  gpio_set_function(MONO42_BLE_TXD_PIN, GPIO_FUNC_UART);
  gpio_set_function(MONO42_BLE_RXD_PIN, GPIO_FUNC_UART);
  gpio_set_function(MONO42_BLE_CTS_PIN, GPIO_FUNC_UART);
  gpio_set_function(MONO42_BLE_RTS_PIN, GPIO_FUNC_UART);

  // ★ 인터럽트 켜기 (NVIC) 는 코어마다 따로다. 스레드가 코어를 옮긴 뒤 닫고 열면 두 코어에 다 켜져
  //   같은 바이트를 나눠 가져간다 (수신이 깨진다). 처음 한 번만 켜고, 닫을 때는 UART 를 리셋해 요청을 없앤다
  static bool is_irq = false;
  if (!is_irq)
  {
    irq_set_exclusive_handler(RF_UART_IRQ, rfUartIsr);
    irq_set_enabled(RF_UART_IRQ, true);
    is_irq = true;
  }
  uart_set_irqs_enabled(RF_UART, true, false);
  // 보내기 : 4 바이트 남으면 채운다. 받기 : 16 바이트마다 (RTS 도 이 문턱에서 막힌다 — SDK 기본 4 바이트면 선이 자주 선다)
  hw_write_masked(&uart_get_hw(RF_UART)->ifls, (0 << UART_UARTIFLS_TXIFLSEL_LSB) | (2 << UART_UARTIFLS_RXIFLSEL_LSB),
                  UART_UARTIFLS_TXIFLSEL_BITS | UART_UARTIFLS_RXIFLSEL_BITS);
  is_open = true;
  return true;
}

void rfUartClose(void)
{
  static const uint8_t pins[] = {MONO42_BLE_TXD_PIN, MONO42_BLE_RXD_PIN, MONO42_BLE_CTS_PIN, MONO42_BLE_RTS_PIN};

  if (is_open)
  {
    uart_set_irqs_enabled(RF_UART, false, false);
    uart_deinit(RF_UART);
    is_open = false;
  }
  for (uint32_t i = 0; i < sizeof(pins); i++)
  {
    gpio_init(pins[i]);
    gpio_disable_pulls(pins[i]);
  }
}

static bool rfClose(void *args)
{
  rfUartClose();
  return true;
}

static uint32_t rfAvailable(void *args)
{
  return rx_in - rx_out;
}

static bool rfFlush(void *args)
{
  rx_out = rx_in;
  return true;
}

static uint8_t rfRead(void *args)
{
  uint8_t ret;

  if (rx_in == rx_out)
    return 0;
  ret = rx_buf[rx_out & RF_RX_MASK];
  rx_out++;
  if (rx_in - rx_out == HW_RF_UART_RX_LEN / 2)          // 가득 차 꺼 두었던 받기를 다시 켠다
    hw_set_bits(&uart_get_hw(RF_UART)->imsc, UART_UARTIMSC_RXIM_BITS | UART_UARTIMSC_RTIM_BITS);
  return ret;
}

// 다 FIFO 에 넣을 때까지 기다린다 (자면서). 한 번에 한 스레드만 부른다 (rf.c 의 mutex_tx)
static uint32_t rfWrite(void *args, uint8_t *p_data, uint32_t length)
{
  uint32_t pre  = millis();
  uint32_t wait = 0;                                    // 이 코드가 실제로 돌며 기다린 시간
  uint32_t i    = 0;

  if (!is_open)
    return 0;
  while (i < length && uart_is_writable(RF_UART))
    uart_get_hw(RF_UART)->dr = p_data[i++];
  if (i == length)
    return length;

  // 여기 오면 FIFO 가 찼다 → 4 바이트까지 비는 순간 인터럽트가 난다
  xSemaphoreTake(sem_tx, 0);
  tx_ptr  = &p_data[i];
  tx_left = length - i;
  __dmb();
  hw_set_bits(&uart_get_hw(RF_UART)->imsc, UART_UARTIMSC_TXIM_BITS);

  while (xSemaphoreTake(sem_tx, pdMS_TO_TICKS(RF_UART_TX_STEP_MS)) != pdTRUE)
  {
    // 플래시를 지우는 동안은 두 코어가 멈춘다 (수백 ms). 그 시간을 세면 멀쩡한 모듈에 보내던 패킷을 버린다
    uint32_t now = millis();

    wait += now - pre < RF_UART_TX_STEP_MS ? now - pre : RF_UART_TX_STEP_MS;
    pre   = now;
    if (wait >= RF_UART_TX_MS + length / 50)
    {
      uint32_t left;

      taskENTER_CRITICAL();                             // 두 코어의 인터럽트 중 하나가 채우는 중일 수 있다 → 끄고 읽는다
      hw_clear_bits(&uart_get_hw(RF_UART)->imsc, UART_UARTIMSC_TXIM_BITS);
      left    = tx_left;
      tx_left = 0;
      taskEXIT_CRITICAL();
      if (left == 0)
        break;                                          // 막 끝났다
      // FIFO 에 남은 조각을 버린다 — 나중에 모듈이 살아났을 때 쓰레기가 나가지 않게
      uart_set_fifo_enabled(RF_UART, false);
      uart_set_fifo_enabled(RF_UART, true);
      tx_timeout++;
      return length - left;
    }
  }
  return length;
}

bool rfUartInit(cmd_driver_t *p_driver, uint32_t baud)
{
  p_driver->args[0]   = baud;
  p_driver->open      = rfOpen;
  p_driver->close     = rfClose;
  p_driver->available = rfAvailable;
  p_driver->flush     = rfFlush;
  p_driver->read      = rfRead;
  p_driver->write     = rfWrite;
  return true;
}

bool rfUartWait(uint32_t ms)
{
  if (sem_rx == NULL)
  {
    delay(ms);
    return false;
  }
  return xSemaphoreTake(sem_rx, pdMS_TO_TICKS(ms)) == pdTRUE;
}

uint32_t rfUartGetIsrCnt(uint32_t core)
{
  return isr_cnt[core & 1];
}

uint32_t rfUartGetErr(void)
{
  return err_cnt;
}

uint32_t rfUartGetLast(uint8_t *p_buf, uint32_t max)
{
  uint32_t end = rx_in;
  uint32_t len = end < max ? end : max;

  if (len > HW_RF_UART_RX_LEN)
    len = HW_RF_UART_RX_LEN;
  for (uint32_t i = 0; i < len; i++)
    p_buf[i] = rx_buf[(end - len + i) & RF_RX_MASK];
  return len;
}

uint32_t rfUartGetTxTimeout(void)
{
  return tx_timeout;
}

#endif
