#ifndef UART_LINK_H_
#define UART_LINK_H_

// 공용 uart.h 에 없는 것 — 앱 (RP2350) 과의 채널 HW_UART_CH_LINK 전용
#include <stdint.h>
#include <stdbool.h>

bool     uartLinkWait(uint32_t ms);       // 무언가 올 때까지 잔다. 시간이 다 되면 false
uint32_t uartLinkGetLost(void);           // 받을 자리가 없어 버린 바이트

#endif
