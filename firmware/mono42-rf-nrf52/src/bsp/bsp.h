#ifndef BSP_H_
#define BSP_H_

#ifdef __cplusplus
extern "C" {
#endif

#include "def.h"
#include <zephyr/kernel.h>

#ifndef assert
#define assert(expr)  __ASSERT_NO_MSG(expr)
#endif

bool     bspInit(void);
void     delay(uint32_t time_ms);
uint32_t millis(void);
uint32_t micros(void);
void     logPrintf(const char *fmt, ...);


#ifdef __cplusplus
}
#endif

#endif
