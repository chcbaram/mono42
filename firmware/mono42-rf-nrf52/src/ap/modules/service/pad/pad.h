#ifndef PAD_H_
#define PAD_H_

#include "ap_def.h"
#include "rf_cmd.h"

/*
 * pad — Xbox BLE 패드 (central, docs/35-ble.md)
 *
 * 부팅 뒤에는 꺼져 있다. 앱이 RF_CMD_RADIO 로 켜야 BLE 스택을 시작한다.
 * 일은 모두 pad 스레드가 한다. 아래 함수는 부탁만 하고 바로 돌아온다 (link 스레드에서 부른다).
 */
bool padCommand(uint16_t cmd, const uint8_t *p_data, uint32_t length);
void padGetState(rf_pad_state_t *p_state);

#endif
