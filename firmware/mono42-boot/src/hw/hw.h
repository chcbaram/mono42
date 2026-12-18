#ifndef HW_H_
#define HW_H_

#ifdef __cplusplus
extern "C" {
#endif

#include "hw_def.h"

#include "reset.h"
#include "led.h"
#include "uart.h"
#include "cdc.h"
#include "usb.h"
#include "cli.h"
#include "log.h"
#include "swtimer.h"
#include "button.h"
#include "flash.h"
#include "lcd/st7305.h"
#include "qbuffer.h"
#include "cmd.h"


bool hwInit(void);


#ifdef __cplusplus
}
#endif

#endif
