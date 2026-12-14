#ifndef RTOS_H_
#define RTOS_H_


#ifdef __cplusplus
extern "C" {
#endif


#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "semphr.h"
#include "cmsis_os2.h"


void rtosFatal(const char *msg);          // 기록 → LED 2 초 → 리셋 (23)
void rtosFatalAssert(const char *func, int line);
void faultRecord(const char *p_msg, uint32_t *p_stack);   // hw 의 fault.c 가 준다 (bsp 에는 약한 빈 함수)
bool rtosIsRunning(void);                 // 스케줄러가 돌고 있나


#ifdef __cplusplus
}
#endif


#endif
