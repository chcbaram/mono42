#ifndef PEER_H_
#define PEER_H_

#include "ap_def.h"
#include "rf_cmd.h"

struct bt_conn;

/*
 * peer — 다른 MONO42 와 잇는 통로 (68, docs/68-device-link.md)
 *
 * 방을 만든 쪽이 광고하고 (peripheral), 들어가는 쪽이 찾아 붙는다 (central). 한 번에 한 대.
 * 모듈은 메시지를 나르기만 한다. 순서와 재전송은 BLE 연결이 보장한다.
 */
bool peerCommand(uint16_t cmd, const uint8_t *p_data, uint32_t length);   // LINK_SCAN · OPEN · CLOSE · HOST. 기다리지 않는다
void peerWrite(const uint8_t *p_data, uint32_t length);                   // 메시지 하나
void peerGetState(rf_link_state_t *p_state);
bool peerIsConn(struct bt_conn *conn);                                    // pc · pad 의 콜백이 자기 연결인지 가를 때

#endif
