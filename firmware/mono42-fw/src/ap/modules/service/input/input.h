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
 *
 * 컨트롤러 모드 (studio, 2026-12-19): inputReadDevice() 로 기기의 실제 버튼 · 터치 · 기울기를 읽어 PC 로 보낸다.
 *   GRAB 이 켜 있으면 실제 입력을 런처 · 게임에 넣지 않는다 — inputGet() 은 넣은 버튼 (key · hold · KEY) 만,
 *   게임은 터치 뗌 · 기울기 수평 (넣은 TOUCH · TILT 는 그대로). CLI `input [grab on|off]`
 */

typedef struct
{
  uint8_t  buttons;                             // 실제 버튼 (BTN_* 비트)
  bool     touch_down;
  int16_t  touch_x, touch_y;                    // 화면 좌표 (뗐으면 마지막 자리)
  bool     tilt_ok;
  int16_t  tilt[3];                             // mg, 런타임 축 (보드 헤더 MONO42_TILT_*) — 게임이 받는 것과 같다
} input_dev_t;

uint32_t inputGet(void);
void     inputKey(uint32_t mask, uint32_t ms);
void     inputHold(uint32_t mask);
uint32_t inputGetHold(void);
const char *inputName(uint8_t btn);             // "up" … "select"
bool     inputReadDevice(input_dev_t *p);       // 실제 입력 (I2C 를 읽는다, 수백 us). 어느 스레드에서도
void     inputSetGrab(bool grab);
bool     inputIsGrab(void);


#ifdef __cplusplus
}
#endif

#endif
