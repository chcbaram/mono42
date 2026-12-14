/*
 * ap.c 는 진입점만 갖는다 (qmk-link 관례).
 *
 *   apInit()   스레드를 등록하고 threadBegin() 으로 한꺼번에 만든다 (xiao 와 같다)
 *   apMain()   main 스레드 — 지금은 LED 만
 *
 * 스레드 (26):
 *   usb  AboveNormal  USB 이벤트가 오면 깨어 tud_task()
 *   cli  Normal       CDC 0 CLI
 *   log  BelowNormal  쌓인 로그를 CDC 1 로 LOG 패킷
 *
 * xiao 는 이 스레드들이 ap/modules/common/{usb,cli,log} 의 MODULE_DEF 로 자기 등록한다.
 * 모듈 자동 등록은 공용 구조라 들일지 따로 확인받는다 (docs/26-freertos.md). 그때까지 여기에 둔다.
 */
#include "ap.h"


static void usbThread(void const *arg);
static void cliThread(void const *arg);
static void logThread(void const *arg);




void apInit(void)
{
  cliOpen(HW_UART_CH_CLI, 115200);

  threadCreate("usb", usbThread, NULL, _HW_DEF_THREAD_USB_PRI, _HW_DEF_THREAD_USB_STACK);
  threadCreate("cli", cliThread, NULL, _HW_DEF_THREAD_CLI_PRI, _HW_DEF_THREAD_CLI_STACK);
  threadCreate("log", logThread, NULL, _HW_DEF_THREAD_LOG_PRI, _HW_DEF_THREAD_LOG_STACK);
  threadBegin();
}

void apMain(void)
{
  uint32_t pre_time = millis();

  while (1)
  {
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
    delay(10);
  }
}


// USB — TinyUSB 이벤트가 오면 깨어 tud_task(). 1200 bps 터치를 보려고 10 ms 마다는 깬다 (usb.c).
void usbThread(void const *arg)
{
  (void)arg;

  logPrintf("[OK] Thread Started : USB\n");
  while (1)
  {
    usbWaitEvent(10);
    usbUpdate();
  }
}

// CLI — 포트가 새로 열리면 프롬프트를 다시 보인다 (xiao 와 같다)
void cliThread(void const *arg)
{
  uint32_t open_cnt = cdcGetOpenCount(HW_CDC_CH_CLI);

  (void)arg;

  logPrintf("[OK] Thread Started : CLI\n");
  while (1)
  {
    if (cdcGetOpenCount(HW_CDC_CH_CLI) != open_cnt)
    {
      open_cnt = cdcGetOpenCount(HW_CDC_CH_CLI);
      delay(50);
      cliBegin();
    }
    cliMain();
    delay(1);
  }
}

// LOG — logPrintf() 가 깨운다. 포트가 나중에 열려도 쌓인 것을 보내도록 100 ms 마다는 깬다 (xiao 와 같다)
void logThread(void const *arg)
{
  (void)arg;

  logPrintf("[OK] Thread Started : LOG\n");
  while (1)
  {
    logWait(100);
    logUpdate();
  }
}
