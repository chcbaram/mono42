#include "common/cmd/driver/drv_uart.h"


#ifdef _USE_HW_CMD


/*
 * cmd 전송 계층 — uart 채널 (43)
 *
 * HW_CMD_UART_CH 는 uart 가상 채널로 꽂힌 CDC 1 이다 (cdcInit 이 uartSetDriver 를 부른다).
 * 한 채널을 다른 곳(CDC 1 은 log)도 쓸 수 있으니 패킷을 쓰는 동안 uartLock(ch) 을 잡는다.
 * FRDM-IMXRT1186 drv_uart.c 를 가져왔다 (보율 바꾸기 · RX 필터는 뺐다).
 */


typedef struct
{
  uint8_t  ch;
  uint32_t baud;
} drv_uart_args_t;


static bool     drvUartOpen(void *args);
static bool     drvUartClose(void *args);
static uint32_t drvUartAvailable(void *args);
static bool     drvUartFlush(void *args);
static uint8_t  drvUartRead(void *args);
static uint32_t drvUartWrite(void *args, uint8_t *p_data, uint32_t length);




bool drvUartInit(cmd_driver_t *p_driver, uint8_t ch, uint32_t baud)
{
  drv_uart_args_t *p_args = (drv_uart_args_t *)p_driver->args;


  p_args->ch   = ch;
  p_args->baud = baud;

  p_driver->open      = drvUartOpen;
  p_driver->close     = drvUartClose;
  p_driver->available = drvUartAvailable;
  p_driver->flush     = drvUartFlush;
  p_driver->read      = drvUartRead;
  p_driver->write     = drvUartWrite;
  return true;
}

bool drvUartOpen(void *args)
{
  drv_uart_args_t *p_args = (drv_uart_args_t *)args;

  // log 가 같은 채널을 이미 열었다. 다시 열어도 CDC 채널은 그대로다
  return uartOpen(p_args->ch, p_args->baud);
}

bool drvUartClose(void *args)
{
  (void)args;
  return true;      // log 가 같이 쓰므로 닫지 않는다
}

uint32_t drvUartAvailable(void *args)
{
  drv_uart_args_t *p_args = (drv_uart_args_t *)args;

  return uartAvailable(p_args->ch);
}

bool drvUartFlush(void *args)
{
  drv_uart_args_t *p_args = (drv_uart_args_t *)args;

  return uartFlush(p_args->ch);
}

uint8_t drvUartRead(void *args)
{
  drv_uart_args_t *p_args = (drv_uart_args_t *)args;

  return uartRead(p_args->ch);
}

uint32_t drvUartWrite(void *args, uint8_t *p_data, uint32_t length)
{
  drv_uart_args_t *p_args = (drv_uart_args_t *)args;
  uint32_t  ret;

  uartLock(p_args->ch);
  ret = uartWrite(p_args->ch, p_data, length);
  uartUnLock(p_args->ch);
  return ret;
}

#endif
