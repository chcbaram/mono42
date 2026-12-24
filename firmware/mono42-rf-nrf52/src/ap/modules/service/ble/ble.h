#ifndef BLE_H_
#define BLE_H_

#include "ap_def.h"
#include <zephyr/bluetooth/conn.h>

// BLE 스택을 켠다 (한 번만). pad · pc 가 처음 쓸 때 부른다. 켜기만 하고 전파는 내지 않는다
bool bleEnable(void);
bool bleIsEnabled(void);
bool bleGetRssi(struct bt_conn *conn, int8_t *p_rssi);    // 컨트롤러에 묻고 기다린다 (BT 콜백에서 부르지 말 것)

#endif
