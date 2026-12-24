#ifndef RF_PEER_H_
#define RF_PEER_H_

#include "ap_def.h"
#include "rf_cmd.h"
#include "cmd.h"


/*
 * rf_peer — 다른 MONO42 와 잇는 통로 (68, docs/68-device-link.md)
 *
 * 한 대가 방을 만들고 (host), 다른 한 대가 찾아서 (scan) 붙는다 (join). 한 번에 한 대.
 * rfPeerSend 한 번이 메시지 하나다. 순서대로, 빠짐없이 간다 — 끊기지 않는 한.
 * 스레드는 따로 없다. 받기는 rf 스레드가 rfPeerProcess 로 준다.
 *
 * ★ 기기 간을 쓰는 동안 studio 의 BLE 는 꺼진다. rfPeerClose() 가 전 상태로 되돌린다.
 */
#define RF_PEER_FOUND_MAX   8

bool    rfPeerHost(const rf_peer_host_t *p_host);
bool    rfPeerScan(void);
bool    rfPeerJoin(int idx);                      // rfPeerFound 의 번호
void    rfPeerClose(void);
uint8_t rfPeerState(void);                        // rf_link_st_t
int     rfPeerFoundCount(void);
bool    rfPeerFound(int idx, rf_peer_found_t *p_found);
bool    rfPeerSend(const void *p_data, uint32_t length);          // RF_PEER_CHUNK 까지. 열려 있지 않으면 false

void    rfPeerInit(void);
void    rfPeerReset(void);                        // 모듈이 다시 떴다 (rf 스레드)
bool    rfPeerProcess(const cmd_packet_t *pkt);   // rf 스레드. 기기 간 이벤트였으면 true

#if CLI_USE(HW_RF)
void    rfPeerCli(cli_args_t *args);              // rf peer ...
#endif

#endif
