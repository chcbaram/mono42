#ifndef USB_H_
#define USB_H_

#ifdef __cplusplus
extern "C" {
#endif

#include "hw_def.h"

#ifdef _USE_HW_USB
#include "tusb.h"


#define USB_VID   HW_USB_VID
#define USB_PID   HW_USB_PID


bool     usbInit(void);
void     usbUpdate(void);       // tud_task() — usb 스레드만 부른다
bool     usbWaitEvent(uint32_t timeout_ms);   // USB 이벤트가 올 때까지 (usb 스레드)
bool     usbIsConnect(void);    // 호스트에 붙어 열거됐다
void     usbRequestUf2(void);   // 다음 usbUpdate() 에서 BOOTSEL 로 (콜백 안에서 부를 때)
size_t   usbGetSerial(uint16_t desc_str1[], size_t max_chars);

#endif

#ifdef __cplusplus
}
#endif

#endif
