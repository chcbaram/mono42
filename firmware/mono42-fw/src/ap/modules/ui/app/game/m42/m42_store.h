#ifndef M42_STORE_H_
#define M42_STORE_H_

#ifdef __cplusplus
extern "C" {
#endif

#include "ap_def.h"
#include "ui/app/game/game.h"


/*
 * m42_store — SD 밖의 게임 자리 (64): 플래시 게임 영역 · RAM (PSRAM) 실행 묶음
 *
 *   경로     PC (61 파일 명령) 는 SD 와 같은 흐름으로 쓴다. 뿌리만 다르다:
 *              /flash/games/<폴더>/<파일>   플래시 게임 영역에 설치 (목록 · 런처에 나온다)
 *              /ram/games/<폴더>/<파일>     PSRAM 에 두고 바로 실행 (목록에 없다, GAME_RUN where=RAM)
 *            PUT 한 파일은 바로 쓰지 않고 PSRAM 에 모은다 (stage). 게임 뿌리의 cart.json PUT_END 가 「확정」:
 *            앞 판 (같은 폴더) 의 파일 + 모은 것 − 지운 것 을 한 묶음으로 만든다. 그래서 바뀐 파일만 보내도 된다.
 *            폴더째 RM 은 바로 지운다. 파일 하나 RM 은 다음 확정에서 빠진다.
 *   플래시   0x820000 ~ 0xF80000 을 64 KB 블록으로. 게임 하나 = 이어진 블록 덩어리
 *            [머리 · 파일 표 (4 KB 단위)][파일들 (4 B 정렬, 끝에 0 하나)]. 빈 자리에 새로 쓰고 머리를 마지막에 쓴 뒤
 *            앞 판의 머리를 지운다 — 도중에 꺼져도 앞 판이나 새 판 하나가 남는다 (둘 다 남으면 seq 가 큰 것).
 *            실행은 내장 게임처럼 XIP 플래시를 바로 읽는다 (복사 없음).
 *   RAM      확정한 묶음을 PSRAM 에 그대로 둔다 — 다음 RAM 확정 · 재부팅까지. 저장 (save.m42) 도 RAM 에만.
 */


#define STORE_FLASH_OFS       HW_FLASH_GAME_BEGIN
#define STORE_FLASH_SIZE      HW_FLASH_GAME_SIZE
#define STORE_BLOCK           (64 * 1024)                  // 지우기 · 자리 단위
#define STORE_BLOCKS          (STORE_FLASH_SIZE / STORE_BLOCK)
#define STORE_FILES_MAX       128                          // 한 게임의 파일 수
#define STORE_NAME_MAX        56                           // 게임 폴더 안 경로 ("data/a.lua")
#define STORE_DIR_MAX         48
#define STORE_FLASH_GAMES     32
#define STORE_STAGE_MAX       (4 * 1024 * 1024)            // 한 번에 모으는 새 파일 합 (PSRAM)
#define STORE_RAM_MAX         (3 * 1024 * 1024)            // RAM 묶음 (남은 PSRAM 은 Lua 힙 2 MB · GB 롬이 쓴다)
#define STORE_HEAD_BASE       96                           // 머리 크기 (파일 표 앞)
#define STORE_ENTRY_SIZE      68                           // 파일 표 한 칸

typedef struct
{
  const char    *name;
  const uint8_t *data;                                     // 끝에 0 이 하나 더 있다
  uint32_t       size;
  uint32_t       crc;                                      // zlib crc32 (61 CRC 와 같다)
} store_file_view_t;

typedef struct
{
  uint32_t flash_total, flash_free, flash_max;            // 바이트. max = 가장 큰 이어진 빈 자리 (새 판이 들어갈 수 있는 크기)
  uint16_t flash_games;
  uint32_t stage_max;
  uint32_t ram_max, ram_used;
  bool     ram_loaded;
  char     ram_dir[STORE_DIR_MAX];
  uint32_t last_ms;                                        // 마지막 확정 · 지우기 시간
  uint32_t erase_ms, write_ms;
} store_info_t;

bool        storeInit(void);
void        storeLock(void);                               // 아래 읽기 · 바꾸기는 잠금 안에서 (게임 스레드 · cmd 스레드)
void        storeUnlock(void);

// 경로 → 어디 (GAME_FLASH · GAME_RAM) · 게임 폴더 · 안쪽 경로. "/flash" · "/flash/games" 는 dir 이 "" (목록 자리), rel 은
// "/flash" 면 "-" (뿌리), "/flash/games" 면 ""
bool        storePath(const char *path, game_where_t *p_where, char *dir, size_t dn, char *rel, size_t rn);   // /flash · /ram 이 아니면 false

// 읽기 (잠금 안). game = 0 .. count-1
int         storeCount(game_where_t where);
const char *storeDir(game_where_t where, int game);
int         storeFind(game_where_t where, const char *dir);
int         storeFileCount(game_where_t where, int game);
bool        storeFile(game_where_t where, int game, int k, store_file_view_t *p);
bool        storeFileFind(game_where_t where, int game, const char *name, store_file_view_t *p);
uint32_t    storeGameSize(game_where_t where, int game);  // 파일 합

// 바꾸기 (cmd 스레드). 오류는 ERR_FILE_* (cmd_file.h)
uint16_t    storeStagePut(game_where_t where, const char *dir, const char *rel, uint8_t *buf, uint32_t size, uint32_t crc,
                          bool *p_commit, uint32_t *p_ms);   // buf 는 넘겨받는다 (끝에 0 하나 더 들어갈 자리)
uint16_t    storeStageRm(game_where_t where, const char *dir, const char *rel);
uint16_t    storeRemove(game_where_t where, const char *dir);
void        storeStageUpdate(void);                        // 오래 조용하면 모은 것을 버린다
void        storeGc(void);                                 // 버린 RAM 파일을 비운다 — 게임 목록을 다시 만든 뒤 (게임 스레드)

// RAM 실행 게임의 저장 (RAM 에만)
const char *storeRamSave(size_t *p_len);
bool        storeRamSaveSet(const char *data, size_t len);

void        storeGetInfo(store_info_t *p);
uint32_t    storeNeed(int files, const uint32_t *sizes);   // 플래시 덩어리 크기 (64 KB 단위) — studio 와 같은 식

#ifdef __cplusplus
}
#endif

#endif
