#ifndef LINK_H_
#define LINK_H_

#include "ap_def.h"

/*
 * link — 앱 (RP2350) 과의 02 FD 패킷 (rf-proto/rf_cmd.h, docs/35-ble.md)
 * 받기 · 명령 처리는 link 스레드만. 보내기는 어느 스레드에서도 된다 (인터럽트에서는 안 된다)
 */
bool linkSendEvent(uint16_t cmd, const void *p_data, uint32_t length);
void linkGetMac(uint8_t mac[6]);                 // 쓰는 순서 (XX:XX:… 의 앞부터). LINK INFO 의 mac 과 같다

#endif
