#ifndef HW_H_
#define HW_H_

#ifdef __cplusplus
 extern "C" {
#endif

#include "hw_def.h"

#include "osal/thread.h"
#include "reset.h"
#include "fault.h"
#include "led.h"
#include "uart.h"
#include "cdc.h"
#include "usb.h"
#include "cli.h"
#include "cli_gui.h"
#include "log.h"
#include "swtimer.h"
#include "button.h"
#include "flash.h"
#include "factory.h"
#include "fs.h"
#include "nvs.h"
#include "clock.h"
#include "psram.h"
#include "mem.h"
#include "mpool.h"
#include "lcd/st7305.h"
#include "gpio.h"
#include "i2c.h"
#include "touch.h"
#include "rtc.h"
#include "battery.h"
#include "imu.h"
#include "pwm.h"
#include "i2s.h"
#include "sd.h"
#include "fatfs.h"
#include "qbuffer.h"
#include "cmd.h"
#include "swd.h"
#include "rf_uart.h"


bool hwInit(void);


#ifdef __cplusplus
}
#endif

#endif /* HW_H_ */
