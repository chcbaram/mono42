#include "bsp.h"
#include "hw_def.h"


/*
 * bsp — 클럭 · 시간 · 1ms 틱
 *
 * RTOS 가 없다 (docs/00-context.md 열린 질문). 그래서 qmk-link 처럼
 * delay() 가 기다리는 동안 cliLoopIdle() 을 돌린다. CLI 명령 안에서 delay() 를 써도
 * USB 처리가 멈추지 않는다. 대신 delay() 를 부르는 쪽은 그 사이 USB · 로그 처리가
 * 끼어들 수 있음을 전제해야 한다.
 *
 * 1ms 틱 : SDK repeating timer 로 swtimerISR() 를 부른다 (xiao 는 FreeRTOS 틱 훅).
 *          콜백은 인터럽트 문맥이다 — swtimer 콜백은 짧게.
 */


extern void cliLoopIdle(void);    // ap.c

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
  // 클럭은 SDK 기본값 (150MHz) 그대로. 올리는 것은 55단계에서 본다.

#ifdef _USE_HW_SWTIMER
  // 음수 = 콜백 시작 간격으로 1ms (끝난 뒤부터가 아니다)
  add_repeating_timer_ms(-1, bspTickCallback, NULL, &tick_timer);
#endif

  return true;
}

void delay(uint32_t time_ms)
{
  uint32_t pre_time;

  pre_time = millis();

  // 기다리는 동안 cliLoopIdle() 을 돌린다 (위 주석).
  while (millis() - pre_time < time_ms)
  {
    cliLoopIdle();
  }
}

uint32_t millis(void)
{
  return to_ms_since_boot(get_absolute_time());
}

uint32_t micros(void)
{
  return to_us_since_boot(get_absolute_time());
}
