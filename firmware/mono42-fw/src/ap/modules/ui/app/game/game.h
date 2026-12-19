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
 * GB 롬 (56) 은 SD 게임 뒤에 이름순으로 붙는다 (where = GAME_SD, kind = GAME_KIND_GB). 실행은 같은 게임 스레드가 Lua 대신 에뮬레이터로.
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
  GAME_FLASH,                                                // 플래시 게임 영역에 설치한 것 (64, m42_store)
  GAME_RAM,                                                  // PSRAM 에 올린 임시 실행 (64) — 목록에 없다
  GAME_WHERE_ANY = 0xFF,                                     // 찾기 · 실행에서 「어디든」 (목록 순서: 내장 → 플래시 → SD)
} game_where_t;

typedef enum
{
  GAME_KIND_LUA = 0,                                         // m42 카트 (cart.json)
  GAME_KIND_GB,                                              // 게임보이 · 컬러 롬 (SD /roms/gb/*.gb|gbc, 56)
} game_kind_t;

typedef struct
{
  const char  *id;
  const char  *title;
  const char  *version;                                      // GB 는 "GB" · "GBC" (확장자)
  const char  *author;                                       // cart.json "author" (없으면 "")
  game_where_t where;
  game_kind_t  kind;
} game_info_t;


int                gameCount(void);                          // 내장 + 플래시 + SD (RAM 은 빼고)
int                gameCountWhere(game_where_t where);
uint32_t           gameListGen(void);                        // 목록이 바뀔 때마다 +1
void               gameListLock(void);
void               gameListUnlock(void);
void               gameRescan(void);                         // SD 를 다시 읽어 달라고 (게임 스레드가 놀 때)
const game_info_t *gameGetInfo(int i);
int                gameFind(const char *id);                 // 없으면 -1 (목록 순서로 처음 것)
int                gameFindWhere(const char *id, game_where_t where);   // where 의 것만. GAME_RAM = RAM 묶음 (목록 밖 번호)
bool               gameRun(int i);                           // 요청만 하고 돌아온다. 바쁘면 false
bool               gameRunningAt(game_where_t where, const char *dir);  // 도는 게임이 where 의 그 폴더인가 (64)
int                gameRunningIndex(void);                               // 도는 게임의 목록 번호 (-1 = 없음, RAM 묶음 = 목록 밖 번호)
bool               gameRescanBusy(void);                                 // 목록 다시 읽기가 남았거나 도는 중 (64)
bool               gameIsRunning(void);                      // 요청부터 끝날 때까지
bool               gameIsBenchRunning(void);                 // m42 bench 가 도는 중 — 런처는 게임 중처럼 쉰다 (55)
void               gameStop(void);                           // 끝날 때까지 기다린다 (최대 3 초)
// 장치 프로토콜 (60) 이 PC 에 알리는 것
typedef struct
{
  const char *runtime_rev;                                   // 런타임 리비전 (studio 커밋)
  uint16_t    api;                                           // M42_API_VERSION
  uint16_t    screen_w, screen_h;
  uint8_t     fps;
  uint16_t    heap_kb;                                       // Lua 힙 한도
  uint16_t    sram_kb;                                       // 그 가운데 SRAM 몫
} game_runtime_t;

typedef enum
{
  GAME_END_EXIT = 0,                                         // 일시정지 메뉴 「나가기」
  GAME_END_ERROR,                                            // Lua 오류 화면에서 나감
  GAME_END_STOP,                                             // gameStop (CLI · studio)
} game_end_t;

typedef struct
{
  bool       is_running;
  char       id[32];                                         // 도는 · 마지막 게임
  uint32_t   start_cnt;                                      // 시작 · 끝 횟수 — 놓친 변화를 센다
  uint32_t   end_cnt;
  game_end_t end_reason;
  char       err[160];                                       // 마지막 Lua 오류 (없으면 "")
} game_status_t;

// 기기 게임 관리 (61) — 목록 한 칸을 자세히 (SD 폴더 크기를 세서 수 ms 걸릴 수 있다)
typedef struct
{
  game_where_t where;
  char         id[64];
  char         title[64];
  char         version[16];
  game_kind_t  kind;
  char         dir[64];                                      // SD /games/<dir> (내장은 ""). GB 는 롬 전체 경로 (/roms/gb/x.gb)
  uint32_t     size;                                         // 게임 파일 합 (점 파일 · save.m42 빼고). GB 는 롬 크기
  int32_t      save_size;                                    // 저장 길이, 없으면 -1 (내장은 lfs 머리를 뺀 것). GB 는 .sav (카트 RAM)
} game_item_t;

#define GAME_SAVE_MAX       (32 * 1024)                      // M42_SAVE_MAX (16 KB) · GB 카트 RAM (32 KB) 가운데 큰 것

bool    gameItem(int i, game_item_t *p);
int32_t gameSaveGet(const char *id, uint8_t *buf, uint32_t max);   // 길이, 없으면 -1, 실패 -2
bool    gameSavePut(const char *id, const uint8_t *data, uint32_t len);
bool    gameSaveDel(const char *id);                                 // 없으면 true
bool    gameSaveDelItem(const game_item_t *it);                      // 그 칸의 저장만 (같은 id 가 여러 곳이어도, 64)

// 게임 명령 (62) — 도는 게임의 통계 · 로그
typedef enum
{
  GAME_STATE_IDLE = 0,
  GAME_STATE_RUN,
  GAME_STATE_PAUSE,                                          // 일시정지 메뉴
  GAME_STATE_ERROR,                                          // Lua 오류 화면
} game_state_t;

typedef struct
{
  game_state_t state;
  char         id[32];
  uint32_t     frames;
  uint32_t     run_ms;
  uint32_t     avg_us;                                       // m42_vm_frame (update + draw) 평균
  uint32_t     max_us;
  uint32_t     late;                                         // 40 ms 넘은 프레임 (TE 하나를 놓쳤다)
  uint32_t     heap_kb, sram_kb, psram_kb;                   // Lua 힙 (SRAM 몫 · PSRAM 넘친 것)
  uint32_t     snd_under;                                    // 소리가 모자란 프레임
} game_stat_t;

void     gameGetStat(game_stat_t *p_st);
// 터치 · 기울기 넣기 (62): ms > 0 이면 그동안만, 0 이면 풀 때까지. Release 로 실제 값으로 돌아간다
void     gameInjectTouch(bool down, int x, int y, uint32_t ms);
void     gameInjectTilt(int x_mg, int y_mg, int z_mg, uint32_t ms);
void     gameInjectRelease(bool touch, bool tilt);
uint32_t gameLogRead(char *buf, uint32_t max);               // 게임의 print · log · 오류 줄 ('\n' 끝, 줄 단위). 없으면 0
uint32_t gameLogDropped(void);                               // 고리가 차서 버린 줄 수

const game_runtime_t *gameGetRuntime(void);
void               gameGetStatus(game_status_t *p_st);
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
