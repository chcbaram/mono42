#ifndef LAUNCHER_H_
#define LAUNCHER_H_

#ifdef __cplusplus
extern "C" {
#endif

#include "ap_def.h"


/*
 * launcher — 첫 화면 (52). 게임 고르기 (카드 · 목록 보기) · START 메뉴 (설정 · 정보)
 *
 * 화면은 한 곳만 쓴다. 게임 스레드는 게임을 돌리는 동안 launcherSetEnable(false) 로 런처를 멈춘다.
 * false 는 그리던 것이 끝날 때까지 기다린 뒤 돌아온다.
 */

void launcherSetEnable(bool enable);
bool launcherGetEnable(void);
void launcherDrawStatus(uint8_t *fb, const char *title);   // 상단 바 (제목 · 날짜 · 시각 · 배터리) 를 fb 에 — 게임의 설정 창이 쓴다


#ifdef __cplusplus
}
#endif

#endif
