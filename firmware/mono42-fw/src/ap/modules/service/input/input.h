#ifndef INPUT_H_
#define INPUT_H_

#ifdef __cplusplus
extern "C" {
#endif

#include "ap_def.h"


/*
 * input — 런처 · 게임이 보는 버튼 (52)
 *
 *   inputGet() = 실제 버튼 | CLI 로 넣은 버튼. 비트는 BTN_* (= 런타임 m42_btn_set 순서)
 *   CLI `key a+right [ms]` (ms 동안 누름, 기본 100) · `hold left|none` (풀 때까지)
 * PC 에서 (Claude 도) 런처와 게임을 직접 조작한다. 51 의 `m42 key` · `m42 hold` 를 여기로 옮겼다.
 */

uint32_t inputGet(void);
void     inputKey(uint32_t mask, uint32_t ms);
void     inputHold(uint32_t mask);
uint32_t inputGetHold(void);
const char *inputName(uint8_t btn);             // "up" … "select"


#ifdef __cplusplus
}
#endif

#endif
