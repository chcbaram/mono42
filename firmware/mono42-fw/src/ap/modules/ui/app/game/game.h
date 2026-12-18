#ifndef GAME_H_
#define GAME_H_

#ifdef __cplusplus
extern "C" {
#endif

#include "ap_def.h"


/*
 * game — 런처가 보는 게임 목록 · 실행 (52)
 *
 * 펌웨어에 박은 Lua 게임 (studio cart.json 의 builtin, m42_games.inc) 뒤에 SD 카드의 게임 (/games/<폴더>/cart.json, 53) 이
 * 폴더 이름순으로 붙는다. SD 를 꽂고 빼면 게임 스레드가 다시 읽는다 (gameRescan) — 그때 gameListGen() 이 바뀐다.
 * 목록을 여러 번 읽는 동안 (그리기 등) 은 gameListLock() 으로 감싼다 (다시 읽기가 목록을 바꾸는 것을 막는다).
 * 실행은 게임 스레드 (코어 1) 가 하고, 그동안 화면은 게임 스레드가 쓴다. 게임 중 SELECT+START = 일시정지 메뉴.
 *
 * 표지 = 게임을 화면 없이 몇 프레임 돌려 찍은 화면을 반으로 줄인 것 (200 x 150, 1비트, 1 = 검정).
 * 게임 스레드가 놀 때 하나씩 만든다. 아직이면 NULL. 카트에 cover.pbm 이 있으면 그것, SD 게임은 찍은 것을 .cover.pbm 으로 남긴다.
 */

#define GAME_COVER_W        200
#define GAME_COVER_H        150
#define GAME_COVER_STRIDE   (GAME_COVER_W / 8)

typedef enum
{
  GAME_BUILTIN = 0,                                          // 펌웨어에 박은 것
  GAME_SD,                                                   // SD /games/<폴더>/
} game_where_t;

typedef struct
{
  const char  *id;
  const char  *title;
  const char  *version;
  const char  *author;                                       // cart.json "author" (없으면 "")
  game_where_t where;
} game_info_t;


int                gameCount(void);                          // 내장 + SD
int                gameCountWhere(game_where_t where);
uint32_t           gameListGen(void);                        // 목록이 바뀔 때마다 +1
void               gameListLock(void);
void               gameListUnlock(void);
void               gameRescan(void);                         // SD 를 다시 읽어 달라고 (게임 스레드가 놀 때)
const game_info_t *gameGetInfo(int i);
int                gameFind(const char *id);                 // 없으면 -1
bool               gameRun(int i);                           // 요청만 하고 돌아온다. 바쁘면 false
bool               gameIsRunning(void);                      // 요청부터 끝날 때까지
void               gameStop(void);                           // 끝날 때까지 기다린다 (최대 3 초)
const uint8_t     *gameGetCover(int i);                      // NULL = 아직 · 실패
void               gameCoverRequest(int i);                  // -1 = 모두

// 런타임 신디사이저로 음을 미리 만든다 (55, 부팅음 등). 런타임은 게임 스레드에서만 부를 수 있어 요청하고 기다린다.
// 게임 · 측정 중이면 false. 다 되면 p->is_done = true (out 은 모노, n 표본, 런타임 표본율)
typedef struct
{
  uint16_t at_ms;
  uint16_t len_ms;
  uint8_t  part;                                             // 0 ~ 7
  uint8_t  key;                                              // MIDI 음 번호
  uint8_t  vel;                                              // 1 ~ 127
} game_note_t;

typedef struct
{
  const char        *inst[8];                                // 파트마다 악기 이름 (m42_snd_inst_find), NULL = 그대로
  const game_note_t *notes;                                  // at_ms 순
  int                note_cnt;
  int16_t           *out;
  uint32_t           n;
  volatile bool      is_done;
} game_synth_t;

bool               gameSynthRequest(game_synth_t *p);


#ifdef __cplusplus
}
#endif

#endif
