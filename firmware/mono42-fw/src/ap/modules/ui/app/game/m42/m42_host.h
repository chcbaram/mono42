#ifndef M42_HOST_H_
#define M42_HOST_H_

/*
 * m42_host — 게임 스레드 (m42_game.c) 와 측정 (m42_bench.c) 이 같이 쓰는 것. 이 폴더 안에서만 쓴다.
 * 런타임은 전역 상태 하나라 m42_* 는 모두 게임 스레드에서만 부른다 (예외 m42_vm_interrupt — 알람).
 */
#include "ap_def.h"
#include "m42.h"
#include "mpool.h"
#include "pico/time.h"
#include "ui/app/game/game.h"


#define M42_CORE          1                   // 게임은 코어 1. 화면 · SD · 소리 · USB 는 코어 0 (55)
#define M42_LIMIT_MS      1000                // 한 프레임
#define M42_LOAD_LIMIT_MS 10000               // 불러오기 (init 까지). CUBE 는 1 초를 넘는다
#define M42_SRAM_KB_MAX   320                 // 부팅 때 malloc 여유에서 M42_SRAM_MARGIN_KB 를 남기고 이만큼까지 받아 계속 쓴다 (55)
#define M42_SRAM_MARGIN_KB 8                  // 나중의 malloc (newlib · 드라이버) 몫. 계산보다 약 16 KB 더 남는다 (55 실측)
#define M42_PSRAM_KB_DEF  2048                // 런타임 힙 한도 1 MB + TLSF 머리 · 여유 (CUBE 최대 약 608 KB)

typedef struct
{
  const char *name;                           // require 이름 ("main.lua" 는 진입점)
  const char *src;
  const char *end;
} m42_file_t;

typedef struct
{
  const char       *id;
  const char       *title;
  const char       *version;
  const char       *author;                   // cart.json "author"
  const m42_file_t *files;                    // files[0] = entry, {NULL} 로 끝
} m42_cart_t;

// 목록 한 칸 (m42_cart.c, 53). 내장은 builtin 의 글자를, SD 는 자기 안의 s_* 를 info 가 가리킨다
#define M42_CART_MAX      96                  // 내장 + 플래시 + SD
#define M42_ENT_RAM       M42_CART_MAX        // RAM 실행 게임의 번호 (목록 밖, 64)
#define M42_ENT_STR       64

typedef struct
{
  game_info_t       info;
  const m42_cart_t *builtin;                  // NULL = SD. 플래시 · RAM 은 아래 s_cart (파일 표로 바로 읽는다, 64)
  char              dir[M42_ENT_STR];         // SD /games/<dir>/ (내장은 id — 저장 자리)
  char              entry[M42_ENT_STR];       // 진입 파일 (cart.json "entry", 없으면 main.lua)
  char              cover[M42_ENT_STR];       // 카트 표지 (cart.json "cover", 내장은 cover.pbm)
  char              s_id[M42_ENT_STR];
  char              s_title[M42_ENT_STR];
  char              s_version[16];
  char              s_author[48];
  m42_cart_t        s_cart;                   // 플래시 · RAM: 표를 옮기면 (memcpy) entFixPtr 가 포인터를 다시 맞춘다
  m42_file_t       *s_files;                  // 플래시 · RAM: 파일 표 (PSRAM, 목록을 다시 만들 때 바꾼다)
} m42_ent_t;


extern mpool_t       m42_pool;
extern alarm_pool_t *m42_alarm;
extern uint32_t      m42_sram_kb;             // 받아 둔 SRAM 몫
extern volatile bool m42_is_abort;

// m42_game.c — 내장 카트 표 (m42_games.inc)
int     m42CartCount(void);
int     m42CartFind(const char *id);          // 내장에서만
const m42_cart_t *m42CartGet(int i);
void    m42UseCart(int i);                    // 측정: 내장 i 를 연다 (저장은 쓰지 않는다)

// m42_cart.c — 목록 (내장 + SD) · 열린 카트의 파일 (53). 목록 순서 = 내장 먼저라 내장 i 는 목록 i 와 같다
bool    m42EntInit(void);
void    m42EntLock(void);
void    m42EntUnlock(void);
int     m42EntCount(void);
int     m42EntBuiltinCount(void);
uint32_t m42EntGen(void);
const m42_ent_t *m42EntGet(int i);
int     m42EntFind(const char *id);
int     m42EntFindWhere(const char *id, game_where_t where);   // GAME_WHERE_ANY = m42EntFind, GAME_RAM = M42_ENT_RAM (64)
int     m42EntScan(void (*on_swap)(void));   // SD /games 를 다시 읽는다 (on_swap 은 목록을 바꾸는 잠금 안에서). SD 게임 수
void    m42EntScanInfo(uint32_t *p_ms, int *p_skip);
void    m42EntOpen(int i, bool can_save);     // reader · writer · stream 이 이 카트를 본다
void    m42EntClose(void);                    // 읽어 둔 파일을 비운다 (m42_vm_close 뒤에)
int     m42EntCurrent(void);
const char *m42EntRead(const char *path, size_t *len);
int     m42EntWrite(const char *path, const char *data, size_t len);
void    m42EntSaveFlush(bool force);         // 내장 게임 저장을 lfs 에 (force = 일시정지 · 끝)
void    m42EntSaveInfo(uint32_t *p_cnt, uint32_t *p_us, bool *p_dirty);
int     m42EntStream(const char *path, uint32_t offset, void *buf, uint32_t len);
bool    m42CoverFromPbm(uint8_t *dst, const char *src, const char *end);
bool    m42EntCoverLoad(int i, uint8_t *dst, int *how);   // how 1 = 카트 표지, 2 = 찍어 둔 것
bool    m42EntCoverSave(int i, const uint8_t *cover);

// 기기 게임 관리 (61) — cmd 스레드
bool    m42EntItem(int i, game_item_t *p);
int32_t m42EntSaveGet(const char *id, uint8_t *buf, uint32_t max);
bool    m42EntSavePut(const char *id, const uint8_t *data, uint32_t len);
bool    m42EntSaveDel(const char *id);
bool    m42EntSaveDelItem(const game_item_t *it);
bool    m42PoolOpen(uint32_t sram_kb, uint32_t psram_kb);
void    m42PoolClose(void);
int     m42Load(const char *src, size_t len, const char *name);   // 알람 걸고 m42_vm_load
int     m42Frame(uint32_t *p_us);                                 // 알람 걸고 m42_vm_frame

// m42_prof.c (55)
extern volatile bool m42_prof_in_frame;
void    m42ProfPoll(void);                    // 게임 스레드가 프레임마다
bool    m42ProfCli(cli_args_t *args);
void    m42ProfHelp(void);

// m42_bench.c
void    m42BenchRun(void);                    // 게임 스레드가 부른다 (m42 bench 요청)
bool    m42BenchCli(cli_args_t *args);        // m42 bench · frames · gc — 처리했으면 true
void    m42BenchHelp(void);
bool    m42HostRequestBench(void);            // m42_game.c: bench 요청, 끝날 때까지 기다린다
bool    m42HostIsBusy(void);

#endif
