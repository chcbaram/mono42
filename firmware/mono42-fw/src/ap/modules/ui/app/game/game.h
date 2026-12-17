#ifndef GAME_H_
#define GAME_H_

#ifdef __cplusplus
extern "C" {
#endif

#include "ap_def.h"


/*
 * game — 런처가 보는 게임 목록 · 실행 (52)
 *
 * 지금은 펌웨어에 박은 Lua 게임 (ui/app/game/m42/m42_game.c 의 표). 53 에서 SD /games/<id>/cart.json 이 더해진다.
 * 실행은 게임 스레드 (코어 1) 가 하고, 그동안 화면은 게임 스레드가 쓴다. 게임 중 SELECT+START = 일시정지 메뉴.
 *
 * 표지 = 게임을 화면 없이 몇 프레임 돌려 찍은 화면을 반으로 줄인 것 (200 x 150, 1비트, 1 = 검정).
 * 게임 스레드가 놀 때 하나씩 만든다. 아직이면 NULL. 부팅마다 다시 만든다 (SD 에 두는 것은 53).
 */

#define GAME_COVER_W        200
#define GAME_COVER_H        150
#define GAME_COVER_STRIDE   (GAME_COVER_W / 8)

typedef struct
{
  const char *id;
  const char *title;
  const char *version;
} game_info_t;


int                gameCount(void);
const game_info_t *gameGetInfo(int i);
int                gameFind(const char *id);                 // 없으면 -1
bool               gameRun(int i);                           // 요청만 하고 돌아온다. 바쁘면 false
bool               gameIsRunning(void);                      // 요청부터 끝날 때까지
void               gameStop(void);                           // 끝날 때까지 기다린다 (최대 3 초)
const uint8_t     *gameGetCover(int i);                      // NULL = 아직 · 실패
void               gameCoverRequest(int i);                  // -1 = 모두


#ifdef __cplusplus
}
#endif

#endif
