#ifndef RF_LINK_H_
#define RF_LINK_H_

#include "ap_def.h"
#include "rf_cmd.h"
#include "cmd.h"


/*
 * rf_link — 무선 모듈을 지나 PC 로 가는 바이트 통로 (LINK 0x12xx, docs/35-ble.md 3절)
 *
 * 평소에는 cmd 모듈의 두 번째 채널이다 (rfLinkDriver) — studio 패킷이 USB CDC 1 과 똑같이 오간다 (67).
 * 부팅 뒤에는 꺼져 있다. rfLinkSet(true) 를 불러야 PC 가 찾을 수 있다. 등록 · 암호화는 없다 (35 4절 보안).
 *
 * ★ PC 는 답을 받지 않은 채로 RF_LINK_WINDOW (12 KB) 보다 많이 보내면 안 된다. 앱이 멈춰 있으면 (플래시 지우기 1 ~ 2 초) 넘친다
 */
bool rfLinkInit(void);
void rfLinkReset(void);                           // 모듈이 다시 떴다 (rf 스레드)
void rfLinkReady(void);                           // 모듈이 준비됐다 — 켜고 끈 상태를 다시 알린다 (rf 스레드)
void rfLinkSet(bool on);                          // 무선 켜기 · 끄기
bool rfLinkIsOn(void);
bool rfLinkIsOpen(void);                          // PC 가 붙어 자료를 주고받을 수 있다
int  rfLinkBars(void);                            // 신호 세기 1 ~ 4 칸, 붙지 않았으면 0
uint32_t rfLinkGen(void);                         // 새로 붙을 때마다 +1
bool rfLinkDriver(cmd_driver_t *p_driver);        // cmd 채널
bool rfLinkProcess(const cmd_packet_t *pkt);      // rf 스레드가 부른다. LINK 이벤트였으면 true
bool rfLinkWrite(const uint8_t *p_data, uint32_t length, uint32_t timeout);     // 모듈 버퍼에 자리가 나기를 기다리며 다 보낸다

#if CLI_USE(HW_RF)
void rfLinkCli(cli_args_t *args);                 // rf link ...
#endif

#endif
