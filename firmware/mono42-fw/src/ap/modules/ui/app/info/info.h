#ifndef INFO_H_
#define INFO_H_

#include "ap_def.h"


// 정보 화면 (31). 다른 것이 LCD 를 쓸 때 (게임 51) 끈다 — 화면은 한 곳만 그린다.
// 끌 때는 그리던 것이 끝날 때까지 기다린다.
void infoSetEnable(bool enable);
bool infoGetEnable(void);

#endif
