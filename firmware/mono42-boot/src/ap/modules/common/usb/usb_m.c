#include "module.h"


#ifdef _USE_HW_USB
#include "usb/usb.h"


/*
 * usb — TinyUSB 스택 (부트로더: update 로 돈다, 41). 1200 bps 터치도 usbUpdate() 가 처리한다
 */


static void usbModuleUpdate(void const *arg);

MODULE_DEF(usb)
{
  .name     = "usb",
  .priority = MODULE_PRI_HIGH,
  .update   = usbModuleUpdate,
};

void usbModuleUpdate(void const *arg)
{
  (void)arg;
  usbUpdate();
}

#endif
