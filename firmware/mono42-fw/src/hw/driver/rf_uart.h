#ifndef RF_UART_H_
#define RF_UART_H_

/*
 * rf_uart — 무선 모듈과의 UART0 (35). 공용 cmd.h 의 cmd_driver_t 로 꽂는다
 *
 * 받기 : 인터럽트 → 링버퍼. 가득 차면 인터럽트를 꺼 FIFO 에 남기고, FIFO 가 차면 하드웨어가 RTS 를 올려 모듈이 멈춘다
 *        → 버리는 바이트가 없다. 플래시를 지우는 동안 (인터럽트 막힘) 도 같다
 * 보내기 : 모듈이 없거나 죽어 CTS 가 풀리지 않아도 RF_UART_TX_MS 뒤에 돌아온다
 * 열기 전 · 닫은 뒤에는 네 핀이 high-Z (66 8절)
 */
#include "hw_def.h"
#include "cmd.h"


#ifdef _USE_HW_RF_UART

bool     rfUartInit(cmd_driver_t *p_driver, uint32_t baud);
void     rfUartClose(void);
bool     rfUartWait(uint32_t ms);         // 무언가 올 때까지 잔다. 한 스레드만
uint32_t rfUartGetIsrCnt(uint32_t core);
uint32_t rfUartGetErr(void);              // 틀 · 넘침 오류
uint32_t rfUartGetTxTimeout(void);
uint32_t rfUartGetLast(uint8_t *p_buf, uint32_t max);   // 마지막으로 받은 바이트들 (진단)

#endif

#endif
