/*
 * ap.c 는 진입점만 갖는다 (qmk-link 관례).
 *
 *   apInit()   모듈을 우선순위 순으로 init (스레드 등록) 하고 threadBegin() 으로 한꺼번에 만든다
 *   apMain()   main 스레드 — LED 와 moduleUpdate()
 *
 * 기능은 ap/modules/<묶음>/<이름>.c 에서 MODULE_DEF 로 스스로 등록한다 (xiao 와 같다, 26).
 *   common/usb  usb 스레드   AboveNormal
 *   common/cli  cli 스레드   Normal
 *   common/log  log 스레드   BelowNormal
 */
#include "ap.h"
#include "modules/module.h"




void apInit(void)
{
  moduleInit();
  threadBegin();

  // 여기까지가 부팅이다. 이후 로그는 boot 버퍼에 쌓지 않는다 (CLI `log boot` 로 본다).
  logBoot(false);
}

void apMain(void)
{
  uint32_t pre_time = millis();

  while (1)
  {
    // USB 로 붙어 있을 때만 LED 를 쓴다: 버튼이 눌려 있으면 켜 두고, 아니면 0.5 초 깜빡임.
    // 배터리로 돌 때는 끈다 (34).
    if (!usbIsConnect())
    {
      ledOff(_DEF_LED1);
    }
    else if (buttonGetData() != 0)
    {
      ledOn(_DEF_LED1);
    }
    else if (millis() - pre_time >= 500)
    {
      pre_time = millis();
      ledToggle(_DEF_LED1);
    }
    moduleUpdate();
    delay(10);
  }
}
