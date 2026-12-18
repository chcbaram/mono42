#include "bsp.h"
#include "hw_def.h"


extern void cliLoopIdle(void);    // common/hw/src/cli.c (weak) · ap.c


/*
 * bsp — 시간 · 1ms 틱 · delay
 *
 * 부트로더 (41): RTOS 가 없다. delay() 는 기다리는 동안 cliLoopIdle() (ap.c → moduleUpdate) 을 돌린다 (43).
 *   그래야 기다리는 동안에도 USB (tud_task) · cmd · 화면이 멈추지 않는다 (qmk-link 와 같다).
 *   delay() 를 부르는 쪽은 그 사이 다른 모듈의 update() 가 돈다는 것을 전제해야 한다.
 *
 * 1ms 틱 : SDK repeating timer 로 swtimerISR() 를 부른다 (인터럽트 문맥 — swtimer 콜백은 짧게).
 *          버튼 스캔 (22) 이 쓴다.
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
  uint32_t pre_time = millis();

  while (millis() - pre_time < time_ms)
  {
#ifdef _USE_HW_CLI
    cliLoopIdle();
#endif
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
