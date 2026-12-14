#include "bsp.h"
#include "hw_def.h"


/*
 * bsp — 시간 · 1ms 틱 · delay
 *
 * delay() 는 스케줄러가 돌면 osDelay (다른 태스크가 돈다), 아니면 바쁜 대기 (26).
 *   RTOS 이전 (20 ~ 25) 에는 기다리는 동안 cliLoopIdle() 로 USB 를 돌렸다 — 이제 USB 는 자기 태스크가 돈다.
 *
 * 1ms 틱 : SDK repeating timer 로 swtimerISR() 를 부른다 (인터럽트 문맥 — swtimer 콜백은 짧게).
 *          FreeRTOS 틱과 따로다. 버튼 스캔 (22) 이 쓴다.
 */


#ifdef _USE_HW_SWTIMER
extern void swtimerISR(void);

static repeating_timer_t tick_timer;

static bool bspTickCallback(repeating_timer_t *rt)
{
  (void)rt;
  swtimerISR();
  return true;
}
#endif




bool bspInit(void)
{
#ifdef _USE_HW_SWTIMER
  // 음수 = 콜백 시작 간격으로 1ms (끝난 뒤부터가 아니다)
  add_repeating_timer_ms(-1, bspTickCallback, NULL, &tick_timer);
#endif

  return true;
}

void delay(uint32_t time_ms)
{
#ifdef _USE_HW_RTOS
  if (rtosIsRunning())
  {
    osDelay(time_ms);
    return;
  }
#endif
  busy_wait_ms(time_ms);
}

uint32_t millis(void)
{
  return to_ms_since_boot(get_absolute_time());
}

uint32_t micros(void)
{
  return to_us_since_boot(get_absolute_time());
}
