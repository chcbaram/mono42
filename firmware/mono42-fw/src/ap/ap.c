/*
 * ap.c 는 진입점만 갖는다 (qmk-link 관례).
 *
 *   apInit()      올릴 것을 올린다
 *   apMain()      메인 루프
 *   cliLoopIdle() 계속 돌아야 하는 것들 — bsp 의 delay() 와 cliKeepLoop() 사이에서도 돈다
 *
 * 실제 일은 ap/modules/ 아래에 둔다.
 */
#include "ap.h"




void apInit(void)
{
  cliOpen(HW_UART_CH_CLI, 115200);
}

void apMain(void)
{
  uint32_t pre_time = millis();

  while (1)
  {
    cliLoopIdle();

    // 버튼이 하나라도 눌려 있으면 LED 를 켜 둔다 (USB 없이도 입력이 보인다). 아니면 0.5 초 깜빡임.
    // ★ USB 전원 전제다. 배터리로 돌 때 (VBUS_DET Low) 는 끈다 — 34 단계 (docs/README 로드맵).
    if (buttonGetData() != 0)
    {
      ledOn(_DEF_LED1);
    }
    else if (millis() - pre_time >= 500)
    {
      pre_time = millis();
      ledToggle(_DEF_LED1);
    }

    cliMain();
  }
}


// ★ 계속 돌아야 하는 것은 전부 여기에 둔다.
//
//   오래 도는 CLI 명령 안에서는 apMain() 의 루프가 진행되지 않는다. delay() 가 이걸 부르므로
//   여기에 있는 것만 그 사이에도 돈다 (qmk-link 에서 목록을 두 벌 두다가 한쪽에만 넣는 실수가 났다).
void cliLoopIdle(void)
{
#ifdef _USE_HW_USB
  usbUpdate();
#endif

#ifdef _USE_HW_LOG
  logUpdate();      // 쌓인 로그를 CDC 1 로 LOG 패킷
#endif
}
