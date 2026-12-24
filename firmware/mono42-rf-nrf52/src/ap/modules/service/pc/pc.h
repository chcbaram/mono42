#ifndef PC_H_
#define PC_H_

#include "ap_def.h"
#include "rf_cmd.h"

/*
 * pc — PC (studio) 가 붙는 BLE 통로 (peripheral). 바이트를 그대로 나르기만 한다
 *
 *   PC → 특성 RX (write without response) → LINK_DATA EVENT → 앱
 *   앱 → LINK_DATA CMD → 특성 TX (notify) → PC
 */
bool pcCommand(uint16_t cmd, const uint8_t *p_data, uint32_t length);     // LINK_ADV · LINK_TEST
void pcWrite(const uint8_t *p_data, uint32_t length);                     // 앱이 보낸 LINK_DATA ([연결 번호][자료])
void pcGetState(rf_link_state_t *p_state);

#endif
