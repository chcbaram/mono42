#include "cdc.h"
#include "reset.h"


#ifdef _USE_HW_CDC
#include "tusb.h"
#include "uart.h"
#include "usb.h"


static bool is_init = false;
static volatile uint32_t cdc_baud[CDC_MAX_CH];
static volatile uint32_t cdc_open_cnt[CDC_MAX_CH];

static uart_driver_t cdc_uart_driver[CDC_MAX_CH];

// 받기 캐시 (43). tud_cdc_n_read() 는 부를 때마다 OUT 엔드포인트를 다시 걸지 보느라 잠금을 잡는다.
// 1 바이트씩 읽으면 바이트당 ~5 µs — 4 KB 패킷을 받는 데 21 ms 가 들었다. 64 B 씩 몰아 읽어 둔다.
// 채널마다 읽는 쪽은 하나다 (CDC 0 = cli, CDC 1 = cmd). 여럿이 같은 채널을 읽지 않는다.
#define CDC_RX_CACHE_SIZE   64

typedef struct
{
  uint8_t  buf[CDC_RX_CACHE_SIZE];
  uint16_t head;
  uint16_t tail;
} cdc_rx_cache_t;

static cdc_rx_cache_t rx_cache[CDC_MAX_CH];


//-- uart 가상 채널로 꽂기 (cli · log 는 uart 함수만 쓴다)
//
#define CDC_UART_FUNCS(n)                                                    \
  static bool     cdc##n##Open(uint32_t baud) { (void)baud; return true; }  \
  static bool     cdc##n##Close(void)         { return true; }              \
  static uint32_t cdc##n##Available(void)     { return cdcAvailable(n); }   \
  static bool     cdc##n##Flush(void)                                        \
  {                                                                          \
    uint8_t dummy[32];                                                       \
    while (cdcAvailable(n) > 0) cdcReadBuf(n, dummy, sizeof(dummy));         \
    return true;                                                             \
  }                                                                          \
  static uint8_t  cdc##n##Read(void)          { return cdcRead(n); }        \
  static uint32_t cdc##n##Write(uint8_t *p_data, uint32_t length)            \
  {                                                                          \
    return cdcWrite(n, p_data, length);                                      \
  }

CDC_UART_FUNCS(0)
CDC_UART_FUNCS(1)




bool cdcInit(void)
{
  cdc_uart_driver[0] = (uart_driver_t){cdc0Open, cdc0Close, cdc0Available, cdc0Flush, cdc0Read, cdc0Write};
  cdc_uart_driver[1] = (uart_driver_t){cdc1Open, cdc1Close, cdc1Available, cdc1Flush, cdc1Read, cdc1Write};

  uartSetDriver(HW_UART_CH_CLI,  &cdc_uart_driver[HW_CDC_CH_CLI]);
  uartSetDriver(HW_UART_CH_DATA, &cdc_uart_driver[HW_CDC_CH_DATA]);

  is_init = true;
  return true;
}

bool cdcIsInit(void)
{
  return is_init;
}

bool cdcIsConnect(uint8_t ch)
{
  if (ch >= CDC_MAX_CH) return false;
  return tud_cdc_n_connected(ch);
}

uint32_t cdcAvailable(uint8_t ch)
{
  if (ch >= CDC_MAX_CH) return 0;
  // 캐시에 남아 있으면 그것만 알린다 (바이트마다 부르므로 TinyUSB 잠금을 건너뛴다). 비면 FIFO 를 본다
  if (rx_cache[ch].tail > rx_cache[ch].head)
    return rx_cache[ch].tail - rx_cache[ch].head;
  return tud_cdc_n_available(ch);
}

uint8_t cdcRead(uint8_t ch)
{
  cdc_rx_cache_t *p = &rx_cache[ch];


  if (ch >= CDC_MAX_CH) return 0;
  if (p->head >= p->tail)
  {
    p->head = 0;
    p->tail = (uint16_t)tud_cdc_n_read(ch, p->buf, CDC_RX_CACHE_SIZE);
    if (p->tail == 0)
      return 0;
  }
  return p->buf[p->head++];
}

uint32_t cdcReadBuf(uint8_t ch, uint8_t *p_data, uint32_t length)
{
  cdc_rx_cache_t *p = &rx_cache[ch];
  uint32_t        n = 0;


  if (ch >= CDC_MAX_CH) return 0;

  // 캐시에 남은 것부터 (순서를 지킨다)
  while (n < length && p->head < p->tail)
    p_data[n++] = p->buf[p->head++];
  if (n < length)
    n += tud_cdc_n_read(ch, &p_data[n], length - n);
  return n;
}

/*
 * TX FIFO 에 넣기만 하고, 꽉 차서 더 못 넣을 때만 flush 하고 양보한다 (NUCLEO 와 같다).
 * tud_task() 는 usb 스레드가 돌린다 (26). FIFO 가 차면 delay(1) 로 기다린다.
 * 포트가 닫혀 있으면 버린다 (0 을 돌려준다).
 */
uint32_t cdcWrite(uint8_t ch, uint8_t *p_data, uint32_t length)
{
  uint32_t pre_time;
  uint32_t sent_len = 0;
  uint32_t w;


  if (ch >= CDC_MAX_CH) return 0;
  if (cdcIsConnect(ch) != true) return 0;

  pre_time = millis();
  while (sent_len < length)
  {
    w = tud_cdc_n_write(ch, &p_data[sent_len], length - sent_len);
    sent_len += w;
    if (w == 0)
    {
      tud_cdc_n_write_flush(ch);
#ifdef _USE_HW_RTOS
      delay(1);
#else
      // 부트로더 (41): usb 스레드가 없다. 기다리는 동안 직접 돌려야 보낸 것이 빠진다
      // (안 돌리면 100 ms 뒤 남은 것을 버린다 — 화면 캡처가 중간에 끊겼다)
      tud_task();
#endif
    }
    if (cdcIsConnect(ch) != true)
      break;
    if (millis() - pre_time >= 100)
      break;
  }
  tud_cdc_n_write_flush(ch);

  return sent_len;
}

uint32_t cdcGetBaud(uint8_t ch)
{
  if (ch >= CDC_MAX_CH) return 0;
  return cdc_baud[ch];
}

uint32_t cdcTxFree(uint8_t ch)
{
  if (ch >= CDC_MAX_CH) return 0;
  if (cdcIsConnect(ch) != true) return 0;

  return tud_cdc_n_write_available(ch);
}

uint32_t cdcGetOpenCount(uint8_t ch)
{
  if (ch >= CDC_MAX_CH) return 0;
  return cdc_open_cnt[ch];
}

// 호스트가 통신속도를 정할 때 (SET_LINE_CODING)
void tud_cdc_line_coding_cb(uint8_t itf, cdc_line_coding_t const *p_line_coding)
{
  if (itf < CDC_MAX_CH)
  {
    cdc_baud[itf] = p_line_coding->bit_rate;
  }
}

// DTR · RTS 가 바뀔 때. DTR 이 켜지면 = 포트가 열렸다
// 1200 bps 터치: 1200 bps 로 열었다가 닫으면(DTR 내림) BOOTSEL (RP2350 드라이브) 로 간다 (Arduino 와 같은 약속)
// mono42: 이 콜백은 tud_task() 안에서 돈다. 응답이 나간 뒤 리셋하도록 표시만 하고
//         usbUpdate() 가 tud_task() 를 마친 뒤 리셋한다.
void tud_cdc_line_state_cb(uint8_t itf, bool dtr, bool rts)
{
  (void)rts;
  if (itf >= CDC_MAX_CH)
    return;

  if (dtr)
  {
    cdc_open_cnt[itf]++;
  }
#ifdef _USE_HW_RESET
  else if (cdc_baud[itf] == 1200)
  {
    logPrintf("[  ] cdc %d : 1200 bps touch -> uf2\n", itf);
    usbRequestUf2();
  }
#endif
}

#endif
