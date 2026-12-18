#ifndef BSP_H_
#define BSP_H_

#include "def.h"


#ifdef __cplusplus
 extern "C" {
#endif

#include "pico/stdlib.h"
#include "hardware/sync.h"
// pico/bootrom.h 는 쓰는 곳 (reset.c) 에서만 — SDK 의 boot_info_t 가 공용 boot_cmd.h 와 이름이 겹친다 (43)
#include "hardware/clocks.h"
#include "hardware/gpio.h"
#include "hardware/watchdog.h"
#include "rtos/rtos.h"


bool bspInit(void);

void delay(uint32_t time_ms);
uint32_t millis(void);
uint32_t micros(void);

void logPrintf(const char *fmt, ...);


#ifdef __cplusplus
 }
#endif

#endif /* BSP_H_ */
