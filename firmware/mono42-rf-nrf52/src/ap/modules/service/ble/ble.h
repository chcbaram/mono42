#ifndef BLE_H_
#define BLE_H_

#include "ap_def.h"

// BLE 스택을 켠다 (한 번만). pad · pc 가 처음 쓸 때 부른다. 켜기만 하고 전파는 내지 않는다
bool bleEnable(void);
bool bleIsEnabled(void);

#endif
