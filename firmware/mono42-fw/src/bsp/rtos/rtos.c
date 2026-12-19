#include "rtos.h"
#include "bsp.h"
#include "os_tick.h"
#include "hardware/structs/systick.h"
#include "hardware/sync.h"


/*
 * FreeRTOS 와 pico-sdk · 폴트 기록을 잇는다 (26).
 *
 *   - 틱: SysTick 을 1 MHz tick 생성기 (clk_ref 기준, 25 의 오버클럭과 무관) 로 돌린다.
 *         포트의 약한 vPortSetupTimerInterrupt() 를 덮는다 — 포트는 CLKSOURCE 를 외부로 골라도
 *         LOAD 를 clk_sys 로 계산하기 때문이다.
 *   - 훅: 스택 넘침 · 메모리 부족 → rtosFatal() → 폴트 기록 (23) → LED → 리셋 (xiao 와 같다).
 *   - idle: 할 일이 없는 코어는 __wfi() 로 잠든다 (55). 틱 (1 ms) · 다른 코어의 양보 요청 · 장치 인터럽트가 깨운다.
 *           재우지 않으면 쉬는 동안에도 코어가 돌아 300 MHz 대기 60 mA · 게임 65 mA (2026-12-19 실측).
 *   - CMSIS-RTOS2 래퍼가 부르는 OS_Tick_* (osKernelGetSysTimerCount).
 */


#define TICK_LOAD   (configSYSTICK_CLOCK_HZ / configTICK_RATE_HZ)




void vPortSetupTimerInterrupt(void)
{
  systick_hw->csr = 0;                                    // CLKSOURCE 0 = 외부 (tick 생성기 1 MHz)
  systick_hw->cvr = 0;
  systick_hw->rvr = TICK_LOAD - 1;
  systick_hw->csr = M33_SYST_CSR_TICKINT_BITS | M33_SYST_CSR_ENABLE_BITS;
}

bool rtosIsRunning(void)
{
  return xTaskGetSchedulerState() == taskSCHEDULER_RUNNING;
}

void vApplicationStackOverflowHook(TaskHandle_t xTask, char *pcTaskName)
{
  static char msg[32];

  (void)xTask;
  snprintf(msg, sizeof(msg), "StackOverflow:%s", pcTaskName);
  rtosFatal(msg);
}

void vApplicationIdleHook(void)
{
  __wfi();
}

void vApplicationPassiveIdleHook(void)
{
  __wfi();
}

void vApplicationMallocFailedHook(void)
{
  rtosFatal("MallocFailed");
}

// 되돌아오지 않는다. 기록 · LED · 리셋은 hw 의 fault.c 가 한다 (faultRecord 는 약한 빈 함수일 수 있다).
void rtosFatal(const char *msg)
{
  extern bool faultReset(const char *p_msg, uint32_t *p_stack) __attribute__((weak));

  if (faultReset != NULL)
  {
    faultReset(msg, NULL);
  }
  (void)save_and_disable_interrupts();
  faultRecord(msg, NULL);
  watchdog_reboot(0, 0, 0);
  while (1);
}

void rtosFatalAssert(const char *func, int line)
{
  static char msg[32];

  snprintf(msg, sizeof(msg), "assert %s:%d", func, line);
  rtosFatal(msg);
}

__attribute__((weak)) void faultRecord(const char *p_msg, uint32_t *p_stack)
{
  (void)p_msg;
  (void)p_stack;
}


//-- OS_Tick (CMSIS-RTOS2 os_tick.h) — SysTick 을 읽기만 한다. 설정은 위 vPortSetupTimerInterrupt.
//
int32_t OS_Tick_Setup(uint32_t freq, IRQHandler_t handler)
{
  (void)freq;
  (void)handler;
  return 0;
}

void OS_Tick_Enable(void)
{
}

void OS_Tick_Disable(void)
{
}

void OS_Tick_AcknowledgeIRQ(void)
{
}

int32_t OS_Tick_GetIRQn(void)
{
  return -1;
}

uint32_t OS_Tick_GetClock(void)
{
  return configSYSTICK_CLOCK_HZ;
}

uint32_t OS_Tick_GetInterval(void)
{
  return systick_hw->rvr + 1;
}

uint32_t OS_Tick_GetCount(void)
{
  return systick_hw->rvr - systick_hw->cvr;
}

uint32_t OS_Tick_GetOverflow(void)
{
  return (scb_hw->icsr & M33_ICSR_PENDSTSET_BITS) ? 1 : 0;
}
