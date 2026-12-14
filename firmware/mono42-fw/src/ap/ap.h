#ifndef AP_H_
#define AP_H_

#include "ap_def.h"


void apInit(void);
void apMain(void);

// 계속 돌아야 하는 것 (usb · log). bsp 의 delay() 도 부른다.
// xiao 의 공용 cli.h 에는 없는 함수라 여기서 선언한다 (공용 헤더는 고치지 않는다).
void cliLoopIdle(void);

#endif
