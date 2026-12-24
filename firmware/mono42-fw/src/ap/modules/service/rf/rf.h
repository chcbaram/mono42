#ifndef RF_H_
#define RF_H_

#ifdef __cplusplus
extern "C" {
#endif

#include "ap_def.h"
#include "rf_cmd.h"


/*
 * rf — 무선 모듈 (nRF52840) 을 찾고 살피는 서비스 (35, docs/35-ble.md)
 *
 * 규약은 firmware/rf-proto/rf_cmd.h (모듈 펌웨어와 같은 파일). 받기는 rf 스레드만 한다.
 * 모듈이 없거나 비어 있어도 기기는 평소처럼 돈다.
 */
bool     rfIsReady(void);                       // RF_INFO 에 답했고 규약 판이 맞다
uint32_t rfGetCaps(void);                       // RF_CAP_*, 준비 안 됐으면 0

uint8_t  rfGetInfo(rf_info_t *p_info);           // 0 찾는 중 · 1 준비됨 (*p_info 가 맞다) · 2 답 없음 · 3 SWD 쓰는 중
bool     rfHold(bool on);                       // UART 핀을 놓게 한다 — rf_flash 의 rfSwdLock() 만 부른다

bool     rfSend(uint16_t cmd, const void *p_data, uint32_t length);     // 응답을 기다리지 않는다. 어느 스레드에서도

// 요청을 보내고 응답을 기다린다 (rf 스레드에서 부르지 말 것). p_resp 는 NULL 이어도 된다.
// 돌려주는 값: OK · 모듈의 오류 · ERR_CMD_RX_TIMEOUT
uint16_t rfRequest(uint16_t cmd, const void *p_data, uint32_t length, void *p_resp, uint32_t resp_max, uint32_t *p_resp_len, uint32_t timeout);


#ifdef __cplusplus
}
#endif

#endif
