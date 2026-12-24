#ifndef QUICK_H_
#define QUICK_H_

#include "ap_def.h"
#include "ui/gfx/gfx.h"


/*
 * quick — 화면 맨 위를 쓸어내리면 나오는 설정 창 (docs/52-launcher.md)
 *
 *   볼륨 (끌기 · 스피커를 눌러 음소거) · 무선 켜기
 *   터치: 맨 위에서 아래로 쓸면 손가락을 따라 내려온다. 위로 쓸거나 창 밖을 누르면 닫힌다
 *   버튼: ▲▼ 고르기, ◀▶ 바꾸기, A 음소거 · 켜기, B 닫기 (런처의 START → 설정)
 *
 * 화면을 갖지 않는다 — 부르는 쪽 (지금은 런처) 이 자기 화면 위에 quickDraw() 로 덧그린다. main 스레드에서만 부른다.
 */
void quickOpen(void);                             // 버튼으로 연다 (첫 줄을 고른 채)
void quickReset(void);                            // 바로 닫는다 (화면을 넘겨줄 때)
bool quickIsOpen(void);                           // 조금이라도 보이거나 끌고 있다 — 버튼은 이 창이 갖는다
bool quickUpdate(bool can_open);                  // 매 바퀴. 터치를 읽고 움직인다. 다시 그려야 하면 true
bool quickKeys(uint32_t key);                     // 막 눌린 버튼 (1 << BTN_*). 다시 그려야 하면 true
void quickDraw(uint8_t *fb);                      // 상태줄 아래 (y 20) 에
void quickSave(void);                             // 볼륨은 조용해진 뒤 한 번만 저장한다. 게임 중에도 매 바퀴

int  quickRadioBars(void);                        // 상단 바 안테나: -1 = 그리지 않는다 (없음 · 꺼짐), 0 = 켬, 1 ~ 4 = 신호 세기

#endif
