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
 * 화면을 갖지 않는다 — 화면을 가진 쪽이 자기 버퍼 위에 quickDraw() 로 덧그린다. 런처 (main 스레드) 와 게임 (게임 스레드) 이
 * launcherSetEnable() 로 화면을 주고받을 때 이 창도 같이 넘어간다 — 한 번에 한 스레드만 부른다.
 */
#define QUICK_PULL_NONE   0                       // 쓸어내려도 열지 않는다
#define QUICK_PULL_UI     6                       // 이만큼 (점) 내려오면 창이 따라온다
#define QUICK_PULL_GAME   24                      // 게임 중: 게임에 쓰는 터치와 헷갈리지 않게 더 길게

void quickOpen(void);                             // 버튼으로 연다 (첫 줄을 고른 채)
void quickReset(void);                            // 바로 닫는다 (화면을 넘겨줄 때)
bool quickIsOpen(void);                           // 조금이라도 보이거나 끌고 있다 — 버튼은 이 창이 갖는다
bool quickUpdate(int pull_min);                   // 매 바퀴 (QUICK_PULL_*). 터치를 읽고 움직인다. 다시 그려야 하면 true
bool quickKeys(uint32_t key);                     // 막 눌린 버튼 (1 << BTN_*). 다시 그려야 하면 true
void quickDraw(uint8_t *fb);                      // 상태줄 아래 (y 20) 에
void quickSaveNow(void);                          // 바뀐 볼륨을 바로. 게임이 창을 닫을 때 — 게임 소리가 다시 나면 조용한 때가 없다
void quickSave(void);                             // 볼륨은 조용해진 뒤 한 번만 저장한다. 게임 중에도 매 바퀴

int  quickRadioBars(void);                        // 상단 바 안테나: -1 = 그리지 않는다 (없음 · 꺼짐), 0 = 켬, 1 ~ 4 = 신호 세기

#endif
