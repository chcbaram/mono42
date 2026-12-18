/*
 * ap.c 는 진입점만 갖는다 (앱과 같은 관례).
 *
 *   apInit()   모듈을 우선순위 순으로 init
 *   apMain()   한 루프 — LED 와 moduleUpdate()
 *
 * 부트로더는 RTOS 가 없어 모듈이 스레드 대신 update 로 돈다 (xiao 41 과 같다).
 *   common/usb  tud_task
 *   common/log  CDC 1 로그
 *   common/cli  CDC 0 CLI
 *   boot        화면 · 버튼 (41). 앱 검사 · 점프는 42
 */
#include "ap.h"
#include "modules/module.h"




void apInit(void)
{
  moduleInit();

  // 여기까지가 부팅이다. 이후 로그는 boot 버퍼에 쌓지 않는다 (CLI `log boot` 로 본다).
  logBoot(false);
}

// bsp 의 delay() 와 cliKeepLoop() 이 부른다. 계속 돌아야 하는 것은 모두 모듈 update() 에 있다
// → moduleUpdate() 하나. 재진입은 moduleUpdate() 가 모듈마다 막는다 (43)
void cliLoopIdle(void)
{
  moduleUpdate();
}

void apMain(void)
{
  uint32_t pre_time = millis();

  while (1)
  {
    // 부트로더에 머무는 동안 LED 를 빠르게 (200 ms) 깜빡인다 — 앱 (500 ms) 과 구분한다
    if (millis() - pre_time >= 200)
    {
      pre_time = millis();
      ledToggle(_DEF_LED1);
    }
    moduleUpdate();
  }
}
