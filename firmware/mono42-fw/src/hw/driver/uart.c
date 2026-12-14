#include "uart.h"
#include "cli.h"


#ifdef _USE_HW_UART


/*
 * uart 채널 — 지금은 모두 가상 채널이다 (드라이버를 꽂아 쓴다)
 *
 *   HW_UART_CH_CLI  → CDC 0 (cdc.c 가 꽂는다)
 *   HW_UART_CH_DATA → CDC 1
 *
 * cli · log 는 uart 함수만 부르므로 채널 뒤가 USB 인지 실제 UART 인지 모른다 (NUCLEO 와 같은 구조).
 * D6 · D7(USART1)에 실제 UART 를 둘 때 여기에 하드웨어 채널을 더한다.
 *
 * CLI : uart info · uart test ch (NUCLEO-C5A3ZG 와 같다). test 는 RTOS 가 있을 때만 —
 *       부트로더는 한 루프라 test 가 도는 동안 USB 를 돌릴 수 없다.
 *       CLI 채널과 cmd 채널(HW_CMD_UART_CH)은 test 하지 않는다.
 *
 * uartLock(ch) : 한 채널에 여러 곳이 패킷을 쓸 때(CDC 1 의 log · cmd, 43) 패킷 단위로 잡는다.
 *                RTOS 가 없으면(부트로더) 한 루프에서만 쓰므로 비어 있다.
 */
typedef struct
{
  bool           is_open;
  uint32_t       baud;
  uint32_t       rx_cnt;
  uint32_t       tx_cnt;
  uart_driver_t *p_driver;
} uart_tbl_t;

#if CLI_USE(HW_UART)
static void cliCmd(cli_args_t *args);
#endif

static bool is_init = false;
static uart_tbl_t uart_tbl[UART_MAX_CH];
#ifdef _USE_HW_RTOS
static SemaphoreHandle_t mutex_tx[UART_MAX_CH];
#endif

static const char *uart_name[UART_MAX_CH] =
{
  "USB CDC 0 (CLI) ",
#if UART_MAX_CH >= 2
  "USB CDC 1 (DATA)",
#endif
};




bool uartInit(void)
{
  for (int i = 0; i < UART_MAX_CH; i++)
  {
    uart_tbl[i].is_open  = false;
    uart_tbl[i].baud     = 115200;
    uart_tbl[i].rx_cnt   = 0;
    uart_tbl[i].tx_cnt   = 0;
    uart_tbl[i].p_driver = NULL;
#ifdef _USE_HW_RTOS
    mutex_tx[i] = xSemaphoreCreateMutex();
#endif
  }
  is_init = true;

#if CLI_USE(HW_UART)
  cliAdd("uart", cliCmd);
#endif
  return true;
}

bool uartDeInit(void)
{
  return true;
}

bool uartIsInit(void)
{
  return is_init;
}

bool uartOpen(uint8_t ch, uint32_t baud)
{
  if (ch >= UART_MAX_CH) return false;

  uart_tbl[ch].baud = baud;
  if (uart_tbl[ch].p_driver != NULL)
  {
    uart_tbl[ch].is_open = uart_tbl[ch].p_driver->open(baud);
  }
  else
  {
    uart_tbl[ch].is_open = false;
  }
  return uart_tbl[ch].is_open;
}

bool uartClose(uint8_t ch)
{
  if (ch >= UART_MAX_CH) return false;

  if (uart_tbl[ch].p_driver != NULL)
  {
    uart_tbl[ch].p_driver->close();
  }
  uart_tbl[ch].is_open = false;
  return true;
}

bool uartSetDriver(uint8_t ch, uart_driver_t *p_driver)
{
  if (ch >= UART_MAX_CH) return false;

  uart_tbl[ch].p_driver = p_driver;
  return true;
}

uint32_t uartAvailable(uint8_t ch)
{
  if (ch >= UART_MAX_CH || uart_tbl[ch].p_driver == NULL) return 0;
  return uart_tbl[ch].p_driver->available();
}

bool uartFlush(uint8_t ch)
{
  if (ch >= UART_MAX_CH || uart_tbl[ch].p_driver == NULL) return false;
  return uart_tbl[ch].p_driver->flush();
}

uint8_t uartRead(uint8_t ch)
{
  if (ch >= UART_MAX_CH || uart_tbl[ch].p_driver == NULL) return 0;

  uart_tbl[ch].rx_cnt++;
  return uart_tbl[ch].p_driver->read();
}

uint32_t uartWrite(uint8_t ch, uint8_t *p_data, uint32_t length)
{
  uint32_t ret;

  if (ch >= UART_MAX_CH || uart_tbl[ch].p_driver == NULL) return 0;

  ret = uart_tbl[ch].p_driver->write(p_data, length);
  uart_tbl[ch].tx_cnt += ret;
  return ret;
}

void uartLock(uint8_t ch)
{
#ifdef _USE_HW_RTOS
  if (ch < UART_MAX_CH) xSemaphoreTake(mutex_tx[ch], portMAX_DELAY);
#else
  (void)ch;
#endif
}

void uartUnLock(uint8_t ch)
{
#ifdef _USE_HW_RTOS
  if (ch < UART_MAX_CH) xSemaphoreGive(mutex_tx[ch]);
#else
  (void)ch;
#endif
}

uint32_t uartPrintf(uint8_t ch, const char *fmt, ...)
{
  char buf[256];
  va_list args;
  int len;

  va_start(args, fmt);
  len = vsnprintf(buf, sizeof(buf), fmt, args);
  va_end(args);

  if (len < 0) return 0;
  if (len > (int)sizeof(buf) - 1) len = sizeof(buf) - 1;

  return uartWrite(ch, (uint8_t *)buf, len);
}

uint32_t uartGetBaud(uint8_t ch)
{
  if (ch >= UART_MAX_CH) return 0;
  return uart_tbl[ch].baud;
}

uint32_t uartGetRxCnt(uint8_t ch)
{
  if (ch >= UART_MAX_CH) return 0;
  return uart_tbl[ch].rx_cnt;
}

uint32_t uartGetTxCnt(uint8_t ch)
{
  if (ch >= UART_MAX_CH) return 0;
  return uart_tbl[ch].tx_cnt;
}



#if CLI_USE(HW_UART)
void cliCmd(cli_args_t *args)
{
  bool ret = false;


  if (args->argc == 1 && args->isStr(0, "info"))
  {
    for (int i = 0; i < UART_MAX_CH; i++)
    {
      cliPrintf("_DEF_UART%d : %s, %d bps, %s, rx %d, tx %d\n",
                i + 1, uart_name[i], (int)uartGetBaud(i),
                uart_tbl[i].is_open ? "open " : "close",
                (int)uartGetRxCnt(i), (int)uartGetTxCnt(i));
    }
    ret = true;
  }

#ifdef _USE_HW_RTOS
  if (args->argc == 2 && args->isStr(0, "test"))
  {
    uint8_t uart_ch;

    uart_ch = constrain(args->getData(1), 1, UART_MAX_CH) - 1;

#ifdef _USE_HW_CMD
    // cmd 채널(CDC 1)은 LOG · cmd 패킷이 다닌다. test 가 바이트를 가로채고 끼워 넣으면 패킷이 깨진다
    if (uart_ch == HW_CMD_UART_CH)
    {
      cliPrintf("This is cmd port (log/cmd packets)\n");
    }
    else
#endif
    if (uart_ch != cliGetPort())
    {
      uint8_t rx_data;

      while (1)
      {
        if (uartAvailable(uart_ch) > 0)
        {
          rx_data = uartRead(uart_ch);
          cliPrintf("<- _DEF_UART%d RX : 0x%X\n", uart_ch + 1, rx_data);
        }

        if (cliAvailable() > 0)
        {
          rx_data = cliRead();
          if (rx_data == 'q')
          {
            break;
          }
          else
          {
            uartWrite(uart_ch, &rx_data, 1);
            cliPrintf("-> _DEF_UART%d TX : 0x%X\n", uart_ch + 1, rx_data);
          }
        }
        delay(1);
      }
    }
    else
    {
      cliPrintf("This is cliPort\n");
    }
    ret = true;
  }
#endif

  if (ret == false)
  {
    cliPrintf("uart info\n");
#ifdef _USE_HW_RTOS
    cliPrintf("uart test ch[1~%d]\n", UART_MAX_CH);
#endif
  }
}
#endif

#endif
