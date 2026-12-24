#ifndef RF_LINK_H_
#define RF_LINK_H_

#include "ap_def.h"
#include "rf_cmd.h"
#include "cmd.h"


/*
 * rf_link — 무선 모듈을 지나 PC 로 가는 바이트 통로 (LINK 0x12xx, docs/35-ble.md 3절)
 *
 * 지금은 속도 시험만 한다 (CLI rf link). studio 패킷을 얹는 것은 67.
 */
bool rfLinkInit(void);
bool rfLinkProcess(const cmd_packet_t *pkt);      // rf 스레드가 부른다. LINK 이벤트였으면 true
bool rfLinkWrite(const uint8_t *p_data, uint32_t length, uint32_t timeout);     // 모듈 버퍼에 자리가 나기를 기다리며 다 보낸다

#if CLI_USE(HW_RF)
void rfLinkCli(cli_args_t *args);                 // rf link ...
#endif

#endif
