#include "module.h"


#ifdef _USE_HW_USB
#include "usb/usb.h"
#include "cdc.h"


/*
 * usb — TinyUSB 스택을 돌리는 스레드 (mono42 26)
 *
 * TinyUSB 는 SDK 기본 OPT_OS_PICO 라 tud_task() 가 블로킹하지 않는다. 그래서
 * usbWaitEvent() 로 잠들어 있다가 USB 이벤트 (tud_event_hook_cb) 가 오면 깨어 돈다.
 * 1200 bps 터치를 늦게 처리하려고 이벤트가 없어도 10 ms 마다 깬다 (usb.c).
 * USB · CDC 는 hwInit 이 켠다. 이 모듈은 스레드만. (xiao 원본과 다른 곳은 스레드 몸통뿐)
 */


static bool usbModuleInit(void);
static void usbThread(void const *arg);

MODULE_DEF(usb)
{
  .name     = "usb",
  .priority = MODULE_PRI_HIGH,
  .init     = usbModuleInit,
};

bool usbModuleInit(void)
{
  return threadCreate("usb", usbThread, NULL, _HW_DEF_THREAD_USB_PRI, _HW_DEF_THREAD_USB_STACK);
}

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

#endif
