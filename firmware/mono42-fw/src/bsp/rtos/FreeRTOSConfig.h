#ifndef FREERTOS_CONFIG_H
#define FREERTOS_CONFIG_H

/*
 * FreeRTOS V11.3.3 SMP — RP2350 (ARM, 보안 모드만, 코어 2) (26)
 *
 * 바탕: pico-examples `freertos/FreeRTOSConfig_examples_common.h` (RP2350) + xiao `bsp/rtos/FreeRTOSConfig.h`
 * (훅 · 스택 검사 · configASSERT → rtosFatal).
 *
 * ★ 틱은 clk_sys 가 아니라 1 MHz tick 생성기로 돈다 (configSYSTICK_CLOCK_HZ, rtos.c 의
 *   vPortSetupTimerInterrupt). 오버클럭 (25) 으로 clk_sys 가 바뀌어도 1 ms 가 그대로다.
 */

#include <stdint.h>


// CMSIS-RTOS2 래퍼 (lib/cmsis_rtos2) 가 include 할 장치 헤더 — SysTick 을 정의하지 않는 판 (cmsis_device.h)
#define CMSIS_device_header                     "cmsis_device.h"


//-- 스케줄러
//
#define configUSE_PREEMPTION                    1
#define configUSE_TICKLESS_IDLE                 0
#define configTICK_RATE_HZ                      ((TickType_t)1000)
#define configSYSTICK_CLOCK_HZ                  1000000           // tick 생성기 (clk_ref 12 MHz / 12)
// configCPU_CLOCK_HZ 는 이름과 달리 clk_sys 가 아니다. 쓰는 곳이 둘뿐이다:
//   cmsis_os2.c osKernelGetSysTimerFreq() — osKernelGetSysTimerCount() (SysTick 계수) 의 단위
//   port.c tickless 보정 — configUSE_TICKLESS_IDLE 0 이라 쓰이지 않는다
// 그래서 SysTick 이 세는 속도와 같게 둔다. clk_sys 는 clock_get_hz(clk_sys) 로 본다.
#define configCPU_CLOCK_HZ                      configSYSTICK_CLOCK_HZ
#define configMAX_PRIORITIES                    56                // CMSIS-RTOS2 osPriority 는 56 단계
#define configMINIMAL_STACK_SIZE                ((configSTACK_DEPTH_TYPE)256)     // 워드
#define configMAX_TASK_NAME_LEN                 16
#define configUSE_16_BIT_TICKS                  0
#define configIDLE_SHOULD_YIELD                 1
#define configUSE_TIME_SLICING                  1
#define configSTACK_DEPTH_TYPE                  uint32_t
#define configMESSAGE_BUFFER_LENGTH_TYPE        size_t
#define configENABLE_BACKWARD_COMPATIBILITY     1
#define configNUM_THREAD_LOCAL_STORAGE_POINTERS 5

//-- SMP (코어 2)
//
#define configNUMBER_OF_CORES                   2
#define configNUM_CORES                         configNUMBER_OF_CORES
#define configTICK_CORE                         0
#define configRUN_MULTIPLE_PRIORITIES           1
#define configUSE_CORE_AFFINITY                 1                 // Lua 태스크를 한 코어에 묶는다 (55)
#define configUSE_PASSIVE_IDLE_HOOK             1                 // SMP 의 두 번째 idle 도 같이

//-- 동기화
//
#define configUSE_MUTEXES                       1
#define configUSE_RECURSIVE_MUTEXES             1
#define configUSE_COUNTING_SEMAPHORES           1
#define configUSE_TASK_NOTIFICATIONS            1
#define configUSE_QUEUE_SETS                    1
#define configQUEUE_REGISTRY_SIZE               8

//-- 메모리
//
#define configSUPPORT_STATIC_ALLOCATION         0
#define configSUPPORT_DYNAMIC_ALLOCATION        1
#define configTOTAL_HEAP_SIZE                   (44*1024)          // heap_4. 스레드 스택 · 큐. 64 KB 일 때 26 KB 남아 줄였다 — 남은 SRAM 은 Lua 힙 몫으로 (55)
#define configAPPLICATION_ALLOCATED_HEAP        0

//-- 훅 · 검사 (xiao 와 같다)
//
#define configUSE_IDLE_HOOK                     1                 // 쉴 때 코어 재우기 — rtos.c 의 __wfi() (55, 전류)
#define configUSE_TICK_HOOK                     0
#define configCHECK_FOR_STACK_OVERFLOW          2
#define configUSE_MALLOC_FAILED_HOOK            1
#define configUSE_DAEMON_TASK_STARTUP_HOOK      0
#define configUSE_APPLICATION_TASK_TAG          0
#define configUSE_NEWLIB_REENTRANT              0

//-- 추적 · 통계 (`thread info` · `thread task`)
//
#define configGENERATE_RUN_TIME_STATS           0
#define configUSE_TRACE_FACILITY                1
#define configUSE_STATS_FORMATTING_FUNCTIONS    1

//-- 타이머
//
#define configUSE_CO_ROUTINES                   0
#define configMAX_CO_ROUTINE_PRIORITIES         1
#define configUSE_TIMERS                        1
#define configTIMER_TASK_PRIORITY               (configMAX_PRIORITIES - 1)
#define configTIMER_QUEUE_LENGTH                10
#define configTIMER_TASK_STACK_DEPTH            256                // 워드 (1 KB). 4 KB 일 때 최대 144 B 썼다 (61)

//-- pico-sdk 와 함께 (pico 의 mutex · sem · sleep 이 FreeRTOS 를 안다)
//
#define configSUPPORT_PICO_SYNC_INTEROP         1
#define configSUPPORT_PICO_TIME_INTEROP         1

//-- RP2350 (ARM)
//
#define configENABLE_MPU                        0
#define configENABLE_TRUSTZONE                  0
#define configRUN_FREERTOS_SECURE_ONLY          1
#define configENABLE_FPU                        1
#define configMAX_SYSCALL_INTERRUPT_PRIORITY    16                 // FromISR 를 부르는 IRQ 는 이보다 낮은 긴급도 (숫자가 크거나 같게). SDK 기본 0x80

//-- API
//
#define INCLUDE_vTaskPrioritySet                1
#define INCLUDE_uxTaskPriorityGet               1
#define INCLUDE_vTaskDelete                     1
#define INCLUDE_vTaskSuspend                    1
#define INCLUDE_xTaskDelayUntil                 1
#define INCLUDE_vTaskDelay                      1
#define INCLUDE_xTaskGetSchedulerState          1
#define INCLUDE_xTaskGetCurrentTaskHandle       1
#define INCLUDE_uxTaskGetStackHighWaterMark     1
#define INCLUDE_xTaskGetIdleTaskHandle          1
#define INCLUDE_eTaskGetState                   1
#define INCLUDE_xTimerPendFunctionCall          1
#define INCLUDE_xTaskAbortDelay                 1
#define INCLUDE_xTaskGetHandle                  1
#define INCLUDE_xTaskResumeFromISR              1
#define INCLUDE_xQueueGetMutexHolder            1
#define INCLUDE_xSemaphoreGetMutexHolder        1

//-- 치명 오류 (bsp/rtos/rtos.c) — 기록 · LED · 리셋 (23)
//
void rtosFatalAssert(const char *func, int line);
#define configASSERT(x)                         if ((x) == 0) { rtosFatalAssert(__FUNCTION__, __LINE__); }


#endif /* FREERTOS_CONFIG_H */
