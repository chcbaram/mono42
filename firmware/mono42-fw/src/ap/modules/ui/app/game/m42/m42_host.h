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
  const char       *author;                   // cart.json "author" — 앞 네 칸이 game_info_t 와 같다
  const m42_file_t *files;                    // files[0] = main.lua, {NULL} 로 끝
} m42_cart_t;


extern mpool_t       m42_pool;
extern alarm_pool_t *m42_alarm;
extern uint32_t      m42_sram_kb;             // 받아 둔 SRAM 몫
extern volatile bool m42_is_abort;

int     m42CartFind(const char *id);
const m42_cart_t *m42CartGet(int i);
void    m42UseCart(int i);                    // require 가 이 카트의 파일을 읽는다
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
