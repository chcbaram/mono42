#ifndef CMSIS_DEVICE_H_
#define CMSIS_DEVICE_H_

/*
 * CMSIS-RTOS2 래퍼 (lib/cmsis_rtos2) 의 CMSIS_device_header (26).
 *
 * 래퍼는 장치 헤더가 `SysTick` 을 정의하면 SysTick_Handler 를 자기가 만든다. RP2350 FreeRTOS 포트가
 * 이미 SysTick_Handler (= isr_systick) 를 갖고 있어 겹친다. 그래서 pico-sdk 의 RP2350.h 대신
 * 컴파일러 · 코어 함수 (__get_IPSR · __get_BASEPRI 등) 만 주는 이 헤더를 쓴다.
 */

#include "cmsis_compiler.h"

#endif
