#include "module.h"
#include "m42_host.h"
#include "m42_store.h"
#include "m42_link.h"
#include "ui/app/game/game.h"
#include "ui/app/game/gb/gb_game.h"
#include "mem.h"
#include "service/input/input.h"
#include "ui/quick/quick.h"
#include "ui/room/room.h"
#include "ui/gfx/gfx.h"
#include "ui/app/info/info.h"
#include "ui/launcher/launcher.h"
#include "service/vibrator/vibrator.h"
#include "service/asset/asset.h"
#include "service/storage/storage.h"
#include "hardware/clocks.h"
#include "pico/critical_section.h"
#include <malloc.h>
#include <stdio.h>
#include <unistd.h>
#include <string.h>


/*
 * m42_game — 게임 스레드 (코어 1): Lua 게임 실행 · 일시정지 메뉴 · 표지 · 측정 (50 · 51 · 52)
 *
 *   gameRun(i)        런처 · CLI `m42 run id` → 실제 버튼 (input) 으로 돌리고 LCD 에 낸다
 *                     LCD TE (26.7 Hz) 에 맞춰 한 프레임씩. 게임 중 화면은 이 스레드만 쓴다
 *   SELECT+START      일시정지 메뉴 (계속하기 · 다시 시작 · 나가기). 게임 프레임 위에 덮어 그린다
 *                     GB 는 「상태 저장 · 상태 불러오기」 가 더 있다 (롬 옆 <이름>.st1, 칸 하나, V261220R1)
 *   표지              놀 때 게임을 화면 없이 COVER_FRAMES 돌려 찍고 반으로 줄인다 (game.h)
 *   m42 bench         m42_bench.c 가 이 스레드에서 잰다
 *
 * 런타임은 전역 상태 하나라 m42_* 는 모두 이 스레드에서만 부른다. 예외는 m42_vm_interrupt 하나:
 * 한 프레임이 M42_LIMIT_MS 를 넘으면 코어 1 의 알람이 부른다 (알람은 프레임 직전에 켜고 직후에 끈다).
 * Lua 힙은 일마다 새 mpool (SRAM 몫 → PSRAM 몫) 을 만들고 끝나면 통째로 돌려준다.
 */


#define PAUSE_ITEM_CNT    4                   // 계속하기 · 설정 · 다시 시작 · 나가기
#define GB_PAUSE_CNT      6                   // 계속하기 · 상태 저장 · 상태 불러오기 · 설정 · 다시 시작 · 나가기
#define GBST_WAIT_MS      5000                // CLI m42 gbst 가 게임 스레드를 기다리는 시간
#define COVER_FRAMES      30                  // 표지를 찍는 프레임 (약 1.1 초 — 제목 화면이 자리 잡는다)
#define LOG_RING_SIZE     4096                // 게임 로그 고리 (62, PSRAM)
#define SND_TARGET_MS_DEF 80                  // 쌓아 둘 소리. 늦은 프레임 (CUBE 최대 56 ms) + TE 기다림을 덮는다
#define SND_CHUNK         64                  // 한 번에 만드는 표본 (16 kHz 에서 4 ms)
#define CLOCK_SYNC_MS     60000               // 이만큼마다 RTC 시각을 다시 넣는다
#define GB_COVER_FRAMES   240                 // GB 표지를 찍는 프레임 (4 초 — 로고가 지나간다)
#define GB_CATCHUP_MAX    4                   // GB 가 늦으면 한 번에 이만큼까지만 따라잡고 나머지는 버린다
#define LAG_MAX           3                   // 입력을 늦추는 시험 (68-0) — 프레임
#define LAG_SKIP_FRAMES   47                  // 화면 박자가 2.2 % 다른 두 보드 (68-0 실측) 에서 빠른 쪽이 한 프레임 쉬는 간격
#define NET_DELAY_DEF     1                   // 2인용에서 버튼을 늦추는 프레임 — 왕복 99 % 23 ms (68-1)
#define GB_SND_TARGET_MS  60                  // GB 소리를 이만큼 쌓아 둔다 (화면 한 장 = TE 37 ms 를 덮는다)

static const char *const font_names[] = {"galmuri9", "galmuri11", "galmuri11b", "neodgm"};

// 펌웨어에 박은 게임 — studio cart.json 의 "builtin": true (tools/builtin-games.py → tools/mkgames.py, 빌드 때 만든다).
// extern 선언 · 게임마다 파일 표 (files[0] = entry) · carts[]. SD 의 카트는 m42_cart.c 가 이 뒤에 붙인다 (53)
#include "m42_games.inc"
#define CART_CNT  (int)(sizeof(carts) / sizeof(carts[0]))

typedef enum
{
  REQ_NONE = 0,
  REQ_PLAY,
  REQ_BENCH,
} req_t;

typedef enum
{
  COVER_NONE = 0,
  COVER_WANT,
  COVER_OK,
  COVER_FAIL,
} cover_state_t;

typedef struct
{
  int      cart;
  bool     is_error;
  bool     is_paused;
  bool     is_quick;                          // 설정 창이 열려 있다 (그동안 게임도 멈춘다)
  uint32_t start_ms;
  uint32_t end_ms;                            // 끝난 때 (0 = 도는 중)
  uint32_t frames;
  uint64_t sum_us;
  uint32_t max_us;
  uint32_t late;                              // 앞 화면에서 40 ms 넘게 걸린 프레임 (TE 하나를 놓쳤다). GB 는 버린 프레임
  bool     is_gb;                             // GB 롬 (56)
  uint32_t shown;                             // GB: 화면에 보낸 프레임
  char     err[160];
} play_t;


static bool m42GameModuleInit(void);
static void m42Thread(void const *arg);
#if CLI_USE(HW_MPOOL)
static void cliCmd(cli_args_t *args);
#endif

MODULE_DEF(m42_game)
{
  .name     = "m42_game",
  .priority = MODULE_PRI_NORMAL,
  .init     = m42GameModuleInit,
};

mpool_t                 m42_pool;
alarm_pool_t           *m42_alarm   = NULL;
uint32_t                m42_sram_kb = 0;
static uint32_t         boot_free   = 0;                    // Lua 몫을 받기 직전의 malloc 여유 (B). 몫은 8 KB 단위라 조금만 모자라도 한 칸 준다
volatile bool           m42_is_abort = false;

static osSemaphoreId_t  h_req       = NULL;
static volatile req_t   req         = REQ_NONE;
static volatile bool    is_busy     = false;    // 요청부터 끝날 때까지
static void            *p_sram_buf  = NULL;     // Lua 힙 SRAM 몫 (관리 구조 포함)
static volatile bool    rescan_req  = true;     // SD 를 다시 읽는다 (처음 한 번 + gameRescan)
static volatile bool    rescan_run  = false;    // 다시 읽는 중 (gameRescanBusy, 64)
static char             req_id[M42_ENT_STR];    // 실행할 게임 — 번호는 다시 읽기로 바뀔 수 있어 id · 어디로
static game_where_t     req_where = GAME_WHERE_ANY;
static game_status_t    status;                 // 장치 프로토콜 (60) 이 읽는다. 게임 스레드가 바꾸고 cmd 스레드가 읽어
static critical_section_t status_cs;            // 짧게 잠근다 (두 코어 사이)

// 게임 로그 (62): 게임 스레드가 m42_log_pop 으로 꺼낸 줄을 넣고, cmd 스레드가 꺼내 GAME_LOG 이벤트로
static char             log_ring[LOG_RING_SIZE] PSRAM_BSS;
static uint32_t         log_head = 0, log_tail = 0;   // status_cs 안에서
static uint32_t         log_drop = 0;

// 터치 · 기울기 넣기 (62): cmd · cli 스레드가 쓰고 게임 스레드 (hostInput) 가 읽는다 — status_cs 안에서
typedef struct
{
  bool     on;
  bool     forever;                             // ms 0: 풀 때까지
  uint32_t until_ms;
  int      v[3];                                // 터치 down · x · y / 기울기 x · y · z mg
} inject_t;

static inject_t inj_touch;
static inject_t inj_tilt;
_Static_assert(GAME_SAVE_MAX >= M42_SAVE_MAX, "GAME_SAVE_MAX");
static volatile bool    is_stop_req = false;    // gameStop 으로 끝났다
static play_t           play        = {.cart = -1};
static uint32_t         stack_free  = 0;
static uint8_t         *p_pause_fb  = NULL;     // 일시정지 화면 (PSRAM)
static int              pause_drawn = -1;       // 일시정지 메뉴에 그려 둔 줄 (-1 = 다시 그린다)
static volatile uint8_t lag_frames  = 0;        // 버튼을 이만큼 늦게 게임에 준다 (68-0, 끄면 0). 재부팅하면 0
static volatile bool    lag_skip    = false;    // 주기적으로 한 프레임 쉰다 — 두 화면 박자 차이 흉내
static volatile bool    lag_key     = false;    // SELECT 를 눌렀다 떼면 0 · 1 · 2 · 3 · 1 + 쉼 · 2 + 쉼 을 돌려 고른다 + 화면에 표시
static volatile bool    room_req    = false;    // 방 화면을 연다 — 게임의 net.start · CLI (68)
static room_start_t     room_start PSRAM_BSS;   // 그때 넘길 것
static uint8_t          net_delay   = NET_DELAY_DEF;
static bool             reload_req  = false;    // 게임을 처음부터 다시 불러온다 (2인용이 시작 · 끝)
static volatile bool    room_key    = false;    // 시험: 게임 중 SELECT 를 눌렀다 떼면 방 화면
static uint32_t         files_hash  = 0;        // 도는 게임이 읽은 파일들 (이름 + 내용) — 두 기기가 같은 게임인지
static bool             files_done  = false;    // 불러오기가 끝났다. 뒤에 읽는 것은 기기마다 다를 수 있어 넣지 않는다
static volatile int     gbst_req    = 0;        // CLI m42 gbst → 게임 스레드: 1 저장 · 2 불러오기 · 3 정보 (끝나면 0)
static char             gbst_msg[96];           // 그 결과 (영문)

// 표지 표는 PSRAM (정적 SRAM 을 늘리면 Lua 몫이 8 KB 단위로 준다)
static volatile uint8_t cover_state[M42_CART_MAX] PSRAM_BSS;
static uint8_t         *p_cover[M42_CART_MAX] PSRAM_BSS;  // PSRAM, GAME_COVER_STRIDE x GAME_COVER_H. 목록이 바뀌어도 다시 쓴다
static uint32_t         cover_ms[M42_CART_MAX] PSRAM_BSS; // 만드는 데 걸린 시간
static uint8_t          cover_how[M42_CART_MAX] PSRAM_BSS;// 0 찍음 · 1 카트 표지 · 2 SD 에 찍어 둔 것




bool m42GameModuleInit(void)
{
  critical_section_init(&status_cs);
  h_req = osSemaphoreNew(1, 0, NULL);
  if (h_req == NULL || !storeInit() || !m42EntInit())
    return false;

#if CLI_USE(HW_MPOOL)
  cliAdd("m42", cliCmd);
#endif
  return threadCreate("m42", m42Thread, NULL, _HW_DEF_THREAD_M42_PRI, _HW_DEF_THREAD_M42_STACK);
}

// ── 런타임이 부르는 것 (m42_config.h) ──

void *m42PoolRealloc(void *ptr, size_t size)
{
  return mpoolRealloc(&m42_pool, ptr, size);
}

void m42PoolFree(void *ptr)
{
  mpoolFree(&m42_pool, ptr);
}

// require · save.m42 읽기 / save.m42 쓰기 / 음성 파일: 열린 카트에서 (m42_cart.c, 53)
static const char *reader(void *ctx, const char *path, size_t *len)
{
  (void)ctx;
  const char *p = m42EntRead(path, len);

  if (p != NULL && !files_done && strcmp(path, "save.m42") != 0)
    files_hash += roomHash(roomHash(0, path, strlen(path)), p, *len);     // 더하기라 읽는 차례와 상관없다
  return p;
}

static int writer(void *ctx, const char *path, const char *data, size_t len)
{
  int e;

  (void)ctx;
  e = m42EntWrite(path, data, len);
  if (e)
    logPrintf("[E_] m42 save %s (sd %s)\n", path, storageIsReady() ? "ready" : "none");
  return e;
}

static int stream(void *ctx, const char *path, uint32_t offset, void *buf, uint32_t len)
{
  (void)ctx;
  return m42EntStream(path, offset, buf, len);
}

static int64_t onLimit(alarm_id_t id, void *ud)
{
  (void)id; (void)ud;
  m42_vm_interrupt();
  return 0;
}

// ── m42_host.h ──

int m42CartCount(void)
{
  return CART_CNT;
}

int m42CartFind(const char *id)
{
  for (int i = 0; i < CART_CNT; i++)
  {
    if (strcmp(carts[i].id, id) == 0)
      return i;
  }
  return -1;
}

const m42_cart_t *m42CartGet(int i)
{
  return (i >= 0 && i < CART_CNT) ? &carts[i] : NULL;
}

void m42UseCart(int i)
{
  m42EntOpen(i, false);
}

bool m42PoolOpen(uint32_t sram_kb, uint32_t psram_kb)
{
  return mpoolCreateWith(&m42_pool, p_sram_buf, sram_kb * 1024, psram_kb * 1024);
}

void m42PoolClose(void)
{
  mpoolDestroy(&m42_pool);
}

// 런타임 로그 줄을 고리에 (넘치면 그 줄을 버린다 — 앞 줄을 지우지 않는다)
static void logDrain(void)
{
  char line[M42_LOG_LINE_MAX + 1];
  int  n;

  while ((n = m42_log_pop(line, sizeof(line) - 1)) >= 0)
  {
    line[n++] = '\n';
    critical_section_enter_blocking(&status_cs);
    if (LOG_RING_SIZE - 1 - (log_head - log_tail) >= (uint32_t)n)
    {
      for (int k = 0; k < n; k++)
        log_ring[(log_head + k) % LOG_RING_SIZE] = line[k];
      log_head += (uint32_t)n;
    }
    else
    {
      log_drop++;
    }
    critical_section_exit(&status_cs);
  }
}

uint32_t gameLogRead(char *buf, uint32_t max)
{
  uint32_t n = 0, last_nl = 0;

  critical_section_enter_blocking(&status_cs);
  while (n < max && log_tail + n != log_head)
  {
    buf[n] = log_ring[(log_tail + n) % LOG_RING_SIZE];
    if (buf[n++] == '\n')
      last_nl = n;
  }
  if (last_nl == 0 && n == max)                     // 한 줄이 max 보다 길다 (생기지 않는다: 줄 192 B)
    last_nl = n;
  log_tail += last_nl;
  critical_section_exit(&status_cs);
  return last_nl;
}

uint32_t gameLogDropped(void)
{
  return log_drop;
}

int m42Load(const char *src, size_t len, const char *name)
{
  alarm_id_t al = alarm_pool_add_alarm_in_ms(m42_alarm, M42_LOAD_LIMIT_MS, onLimit, NULL, true);
  int        e  = m42_vm_load(src, len, name);

  alarm_pool_cancel_alarm(m42_alarm, al);
  return e;
}

int m42Frame(uint32_t *p_us)
{
  m42ProfPoll();

  uint32_t   t0 = micros();
  alarm_id_t al = alarm_pool_add_alarm_in_ms(m42_alarm, M42_LIMIT_MS, onLimit, NULL, true);
  m42_prof_in_frame = true;
  int        e  = m42_vm_frame();
  m42_prof_in_frame = false;

  if (p_us != NULL)
    *p_us = micros() - t0;
  alarm_pool_cancel_alarm(m42_alarm, al);

  logDrain();
  return e;
}

bool m42HostIsBusy(void)
{
  return is_busy;
}

static bool request(req_t r)
{
  if (is_busy)
    return false;
  is_busy      = true;
  m42_is_abort = false;
  req          = r;
  osSemaphoreRelease(h_req);
  return true;
}

bool m42HostRequestBench(void)
{
  return request(REQ_BENCH);
}

// ── game.h ──

int gameCount(void)
{
  return m42EntCount();
}

int gameCountWhere(game_where_t where)
{
  int n = 0;

  for (int i = 0; i < m42EntCount(); i++)
    n += m42EntGet(i)->info.where == where;
  return n;
}

uint32_t gameListGen(void)
{
  return m42EntGen();
}

void gameListLock(void)
{
  m42EntLock();
}

void gameListUnlock(void)
{
  m42EntUnlock();
}

void gameRescan(void)
{
  rescan_req = true;
  osSemaphoreRelease(h_req);
}

// 다시 읽기가 남았거나 도는 중 — 설치 확정 바로 뒤의 RUN 이 옛 목록을 보지 않게 기다리는 데 쓴다 (64)
bool gameRescanBusy(void)
{
  return rescan_req || rescan_run;
}

const game_info_t *gameGetInfo(int i)
{
  const m42_ent_t *e = m42EntGet(i);
  return e != NULL ? &e->info : NULL;
}

int gameFind(const char *id)
{
  return m42EntFind(id);
}

int gameFindWhere(const char *id, game_where_t where)
{
  return m42EntFindWhere(id, where);
}

bool gameRunningAt(game_where_t where, const char *dir)
{
  const m42_ent_t *e;
  bool             ret;

  if (!is_busy || req != REQ_PLAY)
    return false;
  m42EntLock();
  e   = m42EntGet(m42EntFindWhere(req_id, req_where));
  ret = e != NULL && e->info.where == where && strcmp(e->dir, dir) == 0;
  m42EntUnlock();
  return ret;
}

// 같은 id 가 여러 곳 (내장 · 플래시 · SD) 에 있을 수 있어 id 만으로는 어느 것이 도는지 모른다 (64)
int gameRunningIndex(void)
{
  int i;

  if (!is_busy || req != REQ_PLAY)
    return -1;
  m42EntLock();
  i = m42EntFindWhere(req_id, req_where);
  m42EntUnlock();
  return i;
}

static game_synth_t *volatile synth_req = NULL;

bool gameSynthRequest(game_synth_t *p)
{
  if (is_busy || synth_req != NULL)
    return false;
  p->is_done = false;
  synth_req  = p;
  osSemaphoreRelease(h_req);
  return true;
}

// 게임 스레드에서. 64 표본마다 그 사이에 시작 · 끝나는 음을 넣고 섞는다
static void synthRender(game_synth_t *p)
{
  uint32_t rate = M42_SND_RATE;
  int      on_i = 0;
  bool     off_done[64] = {false};

  m42_snd_reset();
  for (int k = 0; k < 8; k++)
  {
    int inst = p->inst[k] ? m42_snd_inst_find(p->inst[k]) : -1;
    if (inst >= 0)
      m42_snd_program(k, inst);
  }
  for (uint32_t pos = 0; pos < p->n; pos += 64)
  {
    uint32_t ms = (uint32_t)((uint64_t)pos * 1000 / rate);

    while (on_i < p->note_cnt && p->notes[on_i].at_ms <= ms)
    {
      m42_snd_note_on(p->notes[on_i].part, p->notes[on_i].key, p->notes[on_i].vel);
      on_i++;
    }
    for (int k = 0; k < on_i && k < 64; k++)
    {
      const game_note_t *nt = &p->notes[k];
      if (!off_done[k] && nt->at_ms + nt->len_ms <= ms)
      {
        m42_snd_note_off(nt->part, nt->key);
        off_done[k] = true;
      }
    }
    m42_snd_mix(&p->out[pos], (int)(p->n - pos < 64 ? p->n - pos : 64));
  }
  m42_snd_reset();
}

bool gameRun(int i)
{
  const m42_ent_t *e;

  m42EntLock();
  e = m42EntGet(i);
  if (e == NULL || is_busy)
  {
    m42EntUnlock();
    return false;
  }
  snprintf(req_id, sizeof(req_id), "%s", e->info.id);
  req_where = e->info.where;                       // 같은 id 가 내장 · 플래시 · SD 에 겹쳐도 고른 그것 (64)
  m42EntUnlock();
  return request(REQ_PLAY);
}

bool gameIsRunning(void)
{
  return is_busy && req == REQ_PLAY;
}

bool gameIsBenchRunning(void)
{
  return is_busy && req == REQ_BENCH;
}

void gameStop(void)
{
  uint32_t t0 = millis();

  is_stop_req  = true;
  m42_is_abort = true;
  while (is_busy && millis() - t0 < 3000)
    delay(10);
}

bool gameItem(int i, game_item_t *p)
{
  return m42EntItem(i, p);
}

int32_t gameSaveGet(const char *id, uint8_t *buf, uint32_t max)
{
  return m42EntSaveGet(id, buf, max);
}

bool gameSavePut(const char *id, const uint8_t *data, uint32_t len)
{
  return m42EntSavePut(id, data, len);
}

bool gameSaveDel(const char *id)
{
  return m42EntSaveDel(id);
}

bool gameSaveDelItem(const game_item_t *it)
{
  return m42EntSaveDelItem(it);
}

const game_runtime_t *gameGetRuntime(void)
{
  static game_runtime_t rt;

  rt.runtime_rev = M42_RUNTIME_REV;
  rt.api         = M42_API_VERSION;
  rt.screen_w    = M42_SCREEN_W;
  rt.screen_h    = M42_SCREEN_H;
  rt.fps         = M42_FPS_DEFAULT;
  rt.heap_kb     = M42_HEAP_LIMIT_DEFAULT / 1024;
  rt.sram_kb     = (uint16_t)m42_sram_kb;
  return &rt;
}

void gameGetStatus(game_status_t *p_st)
{
  critical_section_enter_blocking(&status_cs);
  *p_st = status;
  critical_section_exit(&status_cs);
}

static void statusStart(const char *id)
{
  critical_section_enter_blocking(&status_cs);
  status.is_running = true;
  snprintf(status.id, sizeof(status.id), "%s", id);
  status.err[0] = 0;
  status.start_cnt++;
  critical_section_exit(&status_cs);
}

static void statusEnd(game_end_t reason, const char *err)
{
  critical_section_enter_blocking(&status_cs);
  status.is_running = false;
  status.end_reason = reason;
  snprintf(status.err, sizeof(status.err), "%s", err);
  status.end_cnt++;
  critical_section_exit(&status_cs);
}

const uint8_t *gameGetCover(int i)
{
  if (i < 0 || i >= m42EntCount() || cover_state[i] != COVER_OK)
    return NULL;
  return p_cover[i];
}

void gameCoverRequest(int i)
{
  for (int k = 0; k < m42EntCount(); k++)
  {
    if ((i < 0 || i == k) && cover_state[k] != COVER_OK)
      cover_state[k] = COVER_WANT;
  }
  osSemaphoreRelease(h_req);                    // 놀고 있으면 깨운다 (req 는 NONE)
}


// ── 실행 ──

static void hostOpen(void);

static void playShowError(void)
{
  m42_text_opt_t opt = {.c = 1, .scale = 1, .outline = -1, .wrap = 384};

  m42_clip(0, 0, M42_SCREEN_W, M42_SCREEN_H);
  m42_cls(0);
  m42_text_ex(8, 8, "Lua error", &opt);
  m42_text_ex(8, 32, play.err, &opt);
  m42_text_ex(8, 276, "SELECT+START: menu", &opt);
}

// 카트 i 를 열고 진입 파일을 불러온다 (init 까지). 0 = 성공
static int cartLoad(int i, bool can_save)
{
  const m42_ent_t *e = m42EntGet(i);
  const char      *src;
  size_t           len = 0;

  m42EntOpen(i, can_save);
  if (e == NULL)
    return -1;
  if ((src = m42EntRead(e->entry, &len)) == NULL)
  {
    snprintf(play.err, sizeof(play.err), "no %s (sd %s)", e->entry, storageIsReady() ? "ready" : "none");
    return -1;
  }
  files_hash += roomHash(0, src, len);
  if (m42Load(src, len, e->info.id))
  {
    snprintf(play.err, sizeof(play.err), "load: %s", m42_vm_error());
    return -1;
  }
  return 0;
}

static bool playOpen(int i)
{
  play.is_error = false;
  if (!m42PoolOpen(m42_sram_kb, M42_PSRAM_KB_DEF))
  {
    snprintf(play.err, sizeof(play.err), "pool %d KB + %d KB", (int)m42_sram_kb, M42_PSRAM_KB_DEF);
    play.is_error = true;
    return false;
  }
  hostOpen();
  files_hash = 0;
  files_done = false;
  if (cartLoad(i, true))
  {
    play.is_error = true;
    playShowError();
  }
  files_done = true;
  return true;
}

// 저장을 마저 쓰고 (m42_vm_close → writer) 읽어 둔 파일을 비운다
static void playClose(void)
{
  m42_vm_close();
  m42EntClose();
  m42PoolClose();
}

// 일시정지 화면: 게임 화면을 흐리게 깔고 가운데에 메뉴
//   items · cnt = 항목, dis = 고를 수 없는 항목 (비트, 빗금), note = 아래 안내 줄 (NULL = 없음)
static void pauseDraw(int sel, const uint8_t *src, const char *const *items, int cnt, uint32_t dis, const char *note)
{
  const int w = note != NULL ? 208 : 168, ih = 24, h = 40 + cnt * ih + 8 + (note != NULL ? 22 : 0);
  const int x = (GFX_W - w) / 2, y = (GFX_H - h) / 2;
  uint8_t  *fb = p_pause_fb;

  memcpy(fb, src, GFX_FB_SIZE);
  gfxDither(fb, 0, 0, GFX_W, GFX_H);
  gfxFill(fb, x + 4, y + 4, w, h, GFX_BLACK);                     // 그림자
  gfxFill(fb, x, y, w, h, GFX_WHITE);
  gfxRect(fb, x, y, w, h, 2, GFX_BLACK);
  gfxText(fb, x + 12, y + 8, GFX_FONT_TEXT, GFX_BLACK, "일시 정지");
  gfxFill(fb, x + 8, y + 30, w - 16, 1, GFX_BLACK);
  for (int k = 0; k < cnt; k++)
  {
    int yy = y + 36 + k * ih;
    if (k == sel)
    {
      gfxRoundFill(fb, x + 6, yy, w - 12, ih - 2, GFX_BLACK);
      gfxText(fb, x + 16, yy + 4, GFX_FONT_TEXT, GFX_WHITE, items[k]);
    }
    else
    {
      if (dis & (1u << k))
        gfxDither(fb, x + 6, yy, w - 12, ih - 2);
      gfxText(fb, x + 16, yy + 4, GFX_FONT_TEXT, GFX_BLACK, items[k]);
    }
  }
  if (note != NULL)
  {
    gfxFill(fb, x + 8, y + 36 + cnt * ih + 4, w - 16, 1, GFX_BLACK);
    gfxText(fb, x + 12, y + 36 + cnt * ih + 9, GFX_FONT_SMALL, GFX_BLACK, note);
  }
}

static void pauseDrawLua(int sel, const uint8_t *src)
{
  const char *const items[PAUSE_ITEM_CNT] = {"계속하기", "설정", m42LinkIsOn() ? "2인용 끝내기" : "다시 시작", "나가기"};

  pauseDraw(sel, src, items, PAUSE_ITEM_CNT, 0, NULL);
}

// ── 호스트: 소리 · 진동 · 기울기 · 터치 · 시각 (54) ──
//
// studio 02 「호스트가 할 일」: 프레임마다 입력 (버튼 · 터치 · 기울기 · 시각) 을 넣고, 프레임 뒤에 진동 세기를 모터에,
// 소리는 m42_snd_mix 로 만들어 I2S 에. 모두 이 스레드 (런타임과 같은 스레드) 에서.
//
// 소리: 프레임 수로 세지 않고, 믹서 채널에 쌓인 양이 목표 (snd_target_ms) 에 모자라는 만큼 만든다 (33 2절).
//       화면이 27 이 아니라 26.7 Hz 라 세면 모자라고, CUBE 처럼 프레임이 늦으면 한 번에 더 만든다.
//       게임 채널은 HW_I2S_CH_GAME 하나를 혼자 쓴다 (메뉴 소리는 다른 채널, i2sGetEmptyChannel 이 주지 않는다).
//       일시정지 동안은 만들지 않는다 — 쌓인 만큼 (최대 snd_target_ms) 나가고 조용해진다.


typedef struct
{
  uint32_t snd_target_ms;
  bool     snd_primed;                        // 한 번 채웠다 (그 뒤에 비면 끊긴 것)
  uint32_t snd_made;                          // 만든 표본 (모노)
  uint32_t snd_under;                         // 프레임 앞에서 채널이 비어 있던 횟수 (끊김)
  uint32_t snd_min_ms;                        // 프레임 앞에서 가장 적게 남았던 양
  uint32_t snd_us_max;                        // 한 프레임의 m42_snd_mix 시간
  uint64_t snd_us_sum;
  uint8_t  vibe;                              // 모터에 낸 세기
  uint32_t vibe_cnt;                          // 세기를 바꾼 횟수
  int      tilt[3];                           // 넣은 기울기 (mg)
  bool     tilt_ok;
  bool     touch_down;
  int      touch_x, touch_y;
  uint32_t touch_cnt;                         // 닿은 횟수
  bool     touch_block;                       // 설정 창을 닫은 손가락 — 뗄 때까지 게임에 넣지 않는다
  uint32_t clock_ms;                          // 마지막으로 시각을 넣은 때
  bool     clock_ok;
  float    acc_scale;                         // g / LSB
} host_t;

static host_t host = {.snd_target_ms = SND_TARGET_MS_DEF};

static void hostClock(void)
{
  host.clock_ms = millis();
  host.clock_ok = rtcIsTimeSet();
  if (host.clock_ok)
    m42_clock_set((int64_t)rtcGetEpochTime() + rtcGetTimeZone() * 60);   // 현지 시각 (초)
}

static void hostOpen(void)
{
  imu_config_t cfg;

  host.snd_primed = false;
  host.snd_made   = 0;
  host.snd_under  = 0;
  host.snd_min_ms = UINT32_MAX;
  host.snd_us_max = 0;
  host.snd_us_sum = 0;
  host.vibe       = 0;
  host.vibe_cnt   = 0;
  host.touch_cnt  = 0;
  host.touch_down = false;
  imuGetConfig(&cfg);
  host.acc_scale = cfg.acc_scale;
  hostClock();                                       // init() 에서 date() 를 쓸 수 있게 불러오기 전에
}

// 일시정지 · 끝: 모터를 끈다. 소리는 쌓인 것만 나가고 그친다
static void hostQuiet(void)
{
  if (host.vibe != 0)
    vibratorOff();
  host.vibe       = 0;
  host.snd_primed = false;                           // 다시 시작할 때 빈 것을 끊김으로 세지 않는다
}

// 프레임 앞: 터치 · 기울기 · 시각
// 넣은 값을 지금 쓸지 (시간이 지났으면 끈다). out 에 복사
static bool injectGet(inject_t *p, int *out)
{
  bool on;

  critical_section_enter_blocking(&status_cs);
  if (p->on && !p->forever && (int32_t)(millis() - p->until_ms) >= 0)
    p->on = false;
  on = p->on;
  if (on)
    memcpy(out, p->v, sizeof(p->v));
  critical_section_exit(&status_cs);
  return on;
}

static void injectSet(inject_t *p, int a, int b, int c, uint32_t ms)
{
  critical_section_enter_blocking(&status_cs);
  p->v[0]     = a;
  p->v[1]     = b;
  p->v[2]     = c;
  p->forever  = (ms == 0);
  p->until_ms = millis() + ms;
  p->on       = true;
  critical_section_exit(&status_cs);
}

void gameInjectTouch(bool down, int x, int y, uint32_t ms)
{
  injectSet(&inj_touch, down ? 1 : 0, x, y, ms);
}

void gameInjectTilt(int x_mg, int y_mg, int z_mg, uint32_t ms)
{
  injectSet(&inj_tilt, x_mg, y_mg, z_mg, ms);
}

void gameInjectRelease(bool touch, bool tilt)
{
  critical_section_enter_blocking(&status_cs);
  if (touch)
    inj_touch.on = false;
  if (tilt)
    inj_tilt.on = false;
  critical_section_exit(&status_cs);
}

static void hostInput(void)
{
  touch_info_t ti;
  imu_raw_t    raw;
  int          iv[3];

  bool down = host.touch_down;
  int  tx   = host.touch_x;
  int  ty   = host.touch_y;

  if (touchGetInfo(&ti))                             // 실패하면 앞 값 그대로 (34: 실패 = 뗌 으로 보면 깜빡인다)
  {
    down = ti.count > 0;
    if (down)
    {
      tx = ti.point[0].x;
      ty = ti.point[0].y;
    }
  }
  if (inputIsGrab())                                 // 컨트롤러 모드: 실제 터치는 게임에 넣지 않는다
    down = false;
  if (!down)
    host.touch_block = false;
  else if (host.touch_block)
    down = false;
  if (injectGet(&inj_touch, iv))                     // 넣은 터치가 실제 것을 가린다 (62)
  {
    down = iv[0] != 0;
    tx   = iv[1];
    ty   = iv[2];
  }
  if (down && !host.touch_down)                      // 앞 프레임과 견줘 누른 순간만 센다
    host.touch_cnt++;
  host.touch_down = down;
  if (down)
  {
    host.touch_x = tx;
    host.touch_y = ty;
  }
  m42_touch_set(host.touch_down, host.touch_x, host.touch_y);

  if (injectGet(&inj_tilt, iv))                      // 넣은 기울기 — IMU 는 읽지 않는다
  {
    host.tilt_ok = true;
    memcpy(host.tilt, iv, sizeof(iv));
    m42_tilt_set(host.tilt[0], host.tilt[1], host.tilt[2]);
  }
  else if (inputIsGrab())                            // 컨트롤러 모드: 수평으로 (1 g 아래)
  {
    host.tilt_ok = true;
    host.tilt[0] = 0;
    host.tilt[1] = 0;
    host.tilt[2] = -1000;
    m42_tilt_set(host.tilt[0], host.tilt[1], host.tilt[2]);
  }
  else if ((host.tilt_ok = imuRead(&raw)))
  {
    host.tilt[0] = (int)(raw.acc[MONO42_TILT_X_AXIS] * host.acc_scale * 1000.0f) * MONO42_TILT_X_SIGN;
    host.tilt[1] = (int)(raw.acc[MONO42_TILT_Y_AXIS] * host.acc_scale * 1000.0f) * MONO42_TILT_Y_SIGN;
    host.tilt[2] = (int)(raw.acc[MONO42_TILT_Z_AXIS] * host.acc_scale * 1000.0f) * MONO42_TILT_Z_SIGN;
    m42_tilt_set(host.tilt[0], host.tilt[1], host.tilt[2]);
  }

  if (millis() - host.clock_ms >= CLOCK_SYNC_MS)    // 런타임은 프레임마다 1/fps 초씩 센다 — 26.7 Hz 라 조금씩 늦는다
    hostClock();
}

// 프레임 뒤: 진동 세기가 바뀌었을 때만 모터에 (vibrator 스레드에 요청)
static void hostVibe(void)
{
  uint8_t v = m42_vibe();

  if (v == host.vibe)
    return;
  host.vibe = v;
  host.vibe_cnt++;
  if (v > 0)
    vibratorOn(v, 0);                                // 0 = 끌 때까지
  else
    vibratorOff();
}

// 프레임 뒤: 모자라는 만큼 소리를 만들어 게임 채널에
static void hostSound(void)
{
  static int16_t mono[SND_CHUNK];
  static int16_t st[SND_CHUNK * 2];
  uint32_t       rate   = i2sGetSampleRate();
  uint32_t       target = rate * host.snd_target_ms / 1000 * 2;            // 스테레오 표본
  uint32_t       fill   = HW_MIXER_MAX_BUF_LEN - 1 - i2sAvailableForWrite(HW_I2S_CH_GAME);
  uint32_t       t0     = micros();

  if (host.snd_primed)
  {
    uint32_t ms = fill / 2 * 1000 / rate;
    if (ms < host.snd_min_ms) host.snd_min_ms = ms;
    if (fill < 2)             host.snd_under++;
  }
  while (fill < target)                              // target (80 ms = 2,560) + 한 덩이 < 채널 4,095
  {
    m42_snd_mix(mono, SND_CHUNK);
    for (int k = 0; k < SND_CHUNK; k++)
      st[k * 2 + 0] = st[k * 2 + 1] = mono[k];
    if (!i2sWrite(HW_I2S_CH_GAME, st, SND_CHUNK * 2))
      break;
    fill          += SND_CHUNK * 2;
    host.snd_made += SND_CHUNK;
  }
  host.snd_primed = true;

  uint32_t us = micros() - t0;
  host.snd_us_sum += us;
  if (us > host.snd_us_max) host.snd_us_max = us;
}

// ── 설정 창 (quick) — 맨 위를 쓸어내리거나 일시정지 메뉴의 「설정」. 열려 있는 동안 게임은 멈춘다 ──

typedef enum { QP_NONE = 0, QP_WAIT, QP_DRAW, QP_CLOSED } quick_play_t;

static quick_play_t quickPlay(uint32_t pressed)
{
  bool redraw = quickUpdate(play.is_paused ? QUICK_PULL_UI : QUICK_PULL_GAME);

  if (quickIsOpen())
  {
    if (!play.is_quick)
    {
      play.is_quick = true;
      hostQuiet();
      redraw = true;
    }
    else
    {
      redraw |= quickKeys(pressed);
    }
    return redraw ? QP_DRAW : QP_WAIT;
  }
  if (!play.is_quick)
    return QP_NONE;
  quickSaveNow();
  play.is_quick    = false;
  pause_drawn      = -1;                           // 일시정지 메뉴였으면 다시 그린다
  host.touch_block = true;
  return QP_CLOSED;
}

// p_pause_fb 에 깔린 그림 위에 창과 상단 바를 덧그려 보낸다. game_fb = 게임 화면을 흐리게 깔고 시작 (NULL = 이미 깔았다)
static void quickPlayDraw(const uint8_t *game_fb)
{
  if (game_fb != NULL)
  {
    memcpy(p_pause_fb, game_fb, GFX_FB_SIZE);
    gfxDither(p_pause_fb, 0, 0, GFX_W, GFX_H);
  }
  quickDraw(p_pause_fb);
  launcherDrawStatus(p_pause_fb, "일시 정지");
  st7305Write(p_pause_fb);
}

// 입력 늦추기 시험 (68-0): 기기 간 통신이 버튼을 늦출 때의 느낌을 무선 없이 본다. 게임에 줄 버튼을 돌려준다
static uint8_t lagInput(uint8_t mask, bool is_first, bool is_tap)
{
  static uint8_t hist[LAG_MAX + 1];               // [0] = 이번 프레임
  const uint8_t  sel = 1 << BTN_SELECT;

  if (is_first)
    memset(hist, 0, sizeof(hist));
  if (lag_key && is_tap)
  {
    if (!lag_skip && lag_frames < LAG_MAX)  lag_frames++;
    else if (!lag_skip)                     { lag_frames = 1; lag_skip = true; }
    else if (lag_frames == 1)               lag_frames = 2;
    else                                    { lag_frames = 0; lag_skip = false; }
  }
  memmove(&hist[1], &hist[0], LAG_MAX);
  hist[0] = mask;

  uint8_t out = hist[lag_frames];
  return lag_key ? out & ~sel : out;
}

// SELECT 만 눌렀다 뗐다 (시험용 단축). SELECT+START 는 일시정지라 세지 않는다
static bool selectTap(uint32_t mask, uint32_t pressed)
{
  static bool    is_only = false;
  const uint32_t sel     = 1 << BTN_SELECT;

  if (pressed & sel)
    is_only = true;
  if (mask & ~sel)
    is_only = false;
  if ((mask & sel) || !is_only)
    return false;
  is_only = false;
  return true;
}

// 붙었다: 이어서 게임이 연결을 쓴다. 버튼을 맞추는 게임은 두 기기 모두 처음부터 다시 불러온다
static void roomLinked(void)
{
  const room_start_t *p = roomStart();
  m42_link_cfg_t      cfg = {
    .me = (uint8_t)roomMe(), .mode = p->mode, .delay = p->delay, .seed = roomSeed(),
    .data = p->data, .data_len = p->data_len, .peer = roomPeerName(),
  };

  roomClose(true);
  if (m42LinkBegin(&cfg) && m42LinkIsInput())
    reload_req = true;
}

// 방 화면 (68-2) 이 열려 있으면 한 바퀴를 맡고 true
static bool roomPlay(int i, uint32_t pressed)
{
  bool          redraw;
  room_result_t ret;

  if (room_req && !roomIsOpen() && !play.is_error && !m42LinkIsOn())
  {
    const game_info_t *gi = gameGetInfo(i);
    room_game_t        g;

    g.game    = gi != NULL ? roomHash(0, gi->id, strlen(gi->id)) : 0;
    g.files   = files_hash;
    g.runtime = roomHash(0, M42_RUNTIME_REV, strlen(M42_RUNTIME_REV));
    hostQuiet();
    room_start.delay = net_delay;
    roomOpen(&g, &room_start);
    pressed = 0;
    memcpy(p_pause_fb, m42_fb(), GFX_FB_SIZE);
    gfxDither(p_pause_fb, 0, 0, GFX_W, GFX_H);
    roomDraw(p_pause_fb);
    st7305Write(p_pause_fb);
  }
  room_req = false;
  if (!roomIsOpen())
    return false;
  ret = roomUpdate(pressed, &redraw);
  if (ret == ROOM_CLOSED)
    return false;
  if (redraw)
  {
    roomDraw(p_pause_fb);
    st7305Write(p_pause_fb);
  }
  else
    delay(5);
  if (ret == ROOM_LINKED)
  {
    roomLinked();                                  // 화면은 「연결되었습니다」 로 두고 불러온다
    return false;
  }
  return true;
}

// 게임이 net.start 를 불렀나
static void roomWant(void)
{
  static m42_net_req_t rq PSRAM_BSS;

  if (m42_net_request(&rq) != M42_NET_REQ_START)
    return;
  room_start.mode     = rq.mode;
  room_start.data_len = rq.data_len;
  memcpy(room_start.data, rq.data, rq.data_len);
  room_req = true;
}

// 게임 화면을 흐리게 깔고 가운데에 알림
static void notePlay(const char *str, const char *foot)
{
  memcpy(p_pause_fb, m42_fb(), GFX_FB_SIZE);
  gfxDither(p_pause_fb, 0, 0, GFX_W, GFX_H);
  m42LinkDraw(p_pause_fb, str, foot);
  st7305Write(p_pause_fb);
}

// 2인용이 끝났다: 까닭을 보이고 (A · B 로 닫는다), 버튼을 맞추던 게임이면 다시 불러오게 한다
static void linkEnded(void)
{
  bool        is_input = m42LinkIsInput();
  const char *str      = m42LinkEndNote(m42LinkClose());
  uint32_t    pre      = 0xFFFFFFFF;

  hostQuiet();
  if (!is_input)
    return;                                        // 게임이 net.on() 으로 안다
  if (str != NULL)
  {
    notePlay(str, "A 확인");
    while (!m42_is_abort)
    {
      uint32_t mask = inputGet();

      if (mask & ~pre & ((1 << BTN_A) | (1 << BTN_B)))
        break;
      pre = mask;
      delay(10);
    }
  }
  reload_req = true;
}

static void lagDraw(uint8_t *fb)
{
  char str[16];

  snprintf(str, sizeof(str), "LAG %d%s", (int)lag_frames, lag_skip ? "+S" : "");
  gfxFill(fb, 0, 280, 72, 20, GFX_WHITE);
  gfxText(fb, 4, 282, GFX_FONT_TEXT, GFX_BLACK, str);
}

static void runPlay(int i)
{
  const uint32_t combo = (1 << BTN_SELECT) | (1 << BTN_START);
  uint32_t       pre_mask = 0xFFFFFFFF;           // 처음에는 모두 눌린 것으로: 런처에서 누른 A 가 게임에 새지 않게
  uint32_t       ignore   = 0;                    // 뗄 때까지 게임에 넘기지 않는 버튼 (일시정지에서 돌아온 직후)
  uint32_t       pre_us;
  int            sel = 0;
  uint32_t       lag_cnt = 0;                     // 시험용으로 쉬기까지 (68-0)
  const char    *note    = NULL;                  // 기다린다는 알림을 그려 두었다 (68)

  memset(&play, 0, sizeof(play));
  play.cart = i;
  if (p_pause_fb == NULL)
    p_pause_fb = memMalloc(GFX_FB_SIZE);

  launcherSetEnable(false);                        // 화면은 한 곳만 쓴다
  infoSetEnable(false);
  is_stop_req = false;
  reload_req  = false;
  room_req    = false;
  statusStart(gameGetInfo(i) != NULL ? gameGetInfo(i)->id : "?");
  gameInjectRelease(true, true);                   // 앞 게임에 넣은 터치 · 기울기가 넘어오지 않게
  if (!playOpen(i))
    goto out;

  play.start_ms = millis();
  pre_us        = micros();
  while (!m42_is_abort)
  {
    uint32_t mask    = inputGet();
    uint32_t pressed = mask & ~pre_mask;

    pre_mask = mask;

    if (reload_req)                                  // 2인용이 시작했거나 끝났다
    {
      reload_req = false;
      playClose();
      play.frames = 0; play.sum_us = 0; play.max_us = 0; play.late = 0; play.err[0] = 0;
      play.is_paused = false;
      ignore         = mask;
      note           = NULL;
      if (!playOpen(i))
        goto out;
      play.start_ms = millis();
      pre_us        = micros();
      if (play.is_error)
        m42LinkClose();                              // 불러오다 오류 — 상대에게는 런타임이 알렸다
    }
    m42LinkPump(play.is_paused || play.is_quick);

    bool is_tap = selectTap(mask, pressed);
    if (is_tap && room_key && !play.is_paused && !play.is_quick)
    {
      room_start.mode     = M42_NET_INPUT;
      room_start.data_len = 0;
      room_req            = true;
    }
    if (p_pause_fb != NULL && !play.is_paused && !play.is_quick)
    {
      bool is_room = roomIsOpen();

      if (roomPlay(i, pressed))
        continue;
      if (reload_req)                                // 붙었다
        continue;
      if (is_room)                                   // 막 닫았다
      {
        ignore           = mask;
        pressed          = 0;
        pre_us           = micros();
        host.touch_block = true;
      }
    }

    quick_play_t qp = p_pause_fb != NULL ? quickPlay(pressed) : QP_NONE;
    if (qp == QP_CLOSED)
    {
      ignore  = mask;
      pressed = 0;
      pre_us  = micros();
    }
    else if (qp != QP_NONE)
    {
      if (qp == QP_WAIT)
        delay(5);
      else if (play.is_paused)
      {
        pauseDrawLua(sel, m42_fb());
        quickPlayDraw(NULL);
      }
      else
        quickPlayDraw(m42_fb());
      continue;
    }

    // SELECT+START: 둘 다 눌린 순간 일시정지 (메뉴에서는 닫기)
    if ((mask & combo) == combo && (pressed & combo) && p_pause_fb != NULL)
    {
      play.is_paused = !play.is_paused;
      sel            = 0;
      pause_drawn    = -1;
      hostQuiet();
      if (play.is_paused && !play.is_error)
      {
        m42_vm_save_flush();                          // 런타임이 쥔 저장을 writer 로
        m42EntSaveFlush(true);                        // 내장 게임은 이때 lfs 에 (멈춰도 메뉴라 티 나지 않는다)
      }
      ignore         = mask;
      pressed        = 0;
    }

    if (play.is_paused)
    {
      int act = -1;

      if (pressed & (1 << BTN_UP))   sel = (sel + PAUSE_ITEM_CNT - 1) % PAUSE_ITEM_CNT;
      if (pressed & (1 << BTN_DOWN)) sel = (sel + 1) % PAUSE_ITEM_CNT;
      if (pressed & (1 << BTN_A))    act = sel;
      if (pressed & (1 << BTN_B))    act = 0;

      if (act == 0)
      {
        play.is_paused = false;
        ignore         = mask;
      }
      else if (act == 1)
      {
        quickOpen();                                  // 닫으면 이 메뉴로 돌아온다
        continue;
      }
      else if (act == 2 && m42LinkIsOn())             // 2인용 끝내기
      {
        reload_req     = m42LinkIsInput();
        play.is_paused = false;
        m42LinkLeave();
        continue;
      }
      else if (act == 2)
      {
        playClose();
        play.is_paused = false;
        play.frames = 0; play.sum_us = 0; play.max_us = 0; play.late = 0; play.err[0] = 0;
        ignore         = mask;
        if (!playOpen(i))
          goto out;
        play.start_ms = millis();
      }
      else if (act == 3)
      {
        break;
      }
      else
      {
        if (sel != pause_drawn)                       // 바뀔 때만 그린다 — 매번 그리면 (TE 기다림 포함) 한 바퀴가 100 ms 가까워
        {                                             // 짧은 누름 (KEY 100 ms) 을 놓쳤다
          pauseDrawLua(sel, m42_fb());
          st7305Write(p_pause_fb);
          pause_drawn = sel;
        }
        else
        {
          delay(10);
        }
        pre_us = micros();
        continue;
      }
    }

    if (m42LinkIsOn() && !play.is_error)             // 두 사람의 버튼이 모인 프레임만 돈다
    {
      ignore &= mask;
      int st = m42LinkStep((uint8_t)(mask & ~ignore));

      if (st == M42_NET_WAIT)
      {
        const char *str = m42LinkNote();

        if (str != note && p_pause_fb != NULL)
        {
          if (str != NULL)
          {
            hostQuiet();
            notePlay(str, NULL);
          }
          note = str;
        }
        if (note == NULL)
          hostSound();                               // 짧은 기다림에 소리가 끊기지 않게
        pre_us = micros();
        continue;
      }
      note = NULL;
      if (st == M42_NET_ENDED)
      {
        linkEnded();
        ignore = 0xFFFFFFFF;
        continue;
      }
    }

    if (!m42LinkIsOn() && lag_skip && !play.is_error && ++lag_cnt >= LAG_SKIP_FRAMES)
    {
      lag_cnt = 0;                                   // 이번 화면은 앞 프레임 그대로 (버튼도 먹지 않는다)
    }
    else if (!play.is_error)
    {
      uint32_t us;
      int      e;

      ignore &= mask;                                // 뗀 버튼은 다시 넘긴다
      if (!m42LinkIsOn())                            // 이어져 있으면 m42LinkStep 이 넣었다
        m42_btn_set(lagInput((uint8_t)(mask & ~ignore), play.frames == 0, is_tap));
      hostInput();
      e = m42Frame(&us);
      if (e)
      {
        snprintf(play.err, sizeof(play.err), "frame %d: %s", (int)play.frames, m42_vm_error());
        play.is_error = true;
        m42LinkClose();
        playShowError();
      }
      else
      {
        roomWant();
        play.frames++;
        play.sum_us += us;
        if (us > play.max_us) play.max_us = us;
        if (lag_key)
          lagDraw(m42_fb());
        hostVibe();
        hostSound();
        m42EntSaveFlush(false);                         // 내장 게임: 한참 조용할 때만 lfs 에
      }
    }

    st7305Write(m42_fb());                            // TE 를 기다려 보낸다 — 이것이 프레임 박자

    uint32_t now = micros();
    if (!play.is_error && now - pre_us > 40000)
      play.late++;
    pre_us = now;
  }
  m42LinkLeave();
  playClose();

out:
  m42LinkLeave();
  roomClose(false);
  hostQuiet();
  statusEnd(is_stop_req ? GAME_END_STOP : play.is_error ? GAME_END_ERROR : GAME_END_EXIT, play.err);
  play.end_ms    = millis();
  play.is_paused = false;
  play.is_quick  = false;
  st7305WaitDone(100);
  quickReset();
  launcherSetEnable(true);
}

// ── GB 롬 (56) ──
//
// 같은 게임 스레드가 Lua 대신 에뮬레이터를 돌린다. 코어 상태 · 화면 · 카트 RAM 은 Lua 힙 SRAM 몫을 빌려 쓴다
// (Lua 는 이때 돌지 않는다). 박자는 시간으로: 지난 시간만큼 GB 프레임 (59.73 Hz) 을 돌리고 마지막 것만 그린다,
// 그리고 화면을 보낸다 (TE 를 기다린다, 26.7 Hz). 화면 한 장에 GB 2 ~ 3 프레임.

static uint32_t gbMemSize(void)
{
  return p_sram_buf != NULL ? (uint32_t)mpoolSramBufSize(m42_sram_kb * 1024) : 0;
}

// 롬 경로를 목록에서 꺼낸다 (목록이 바뀔 수 있어 잠금 안에서 복사)
static bool gbPath(int i, char *out, size_t n)
{
  const m42_ent_t *e;
  bool             ok;

  m42EntLock();
  e  = m42EntGet(i);
  ok = e != NULL && e->info.kind == GAME_KIND_GB;
  if (ok)
    snprintf(out, n, "%s", e->dir);
  m42EntUnlock();
  return ok;
}

static void gbShowError(uint8_t *fb)
{
  memset(fb, 0, GFX_FB_SIZE);
  gfxText(fb, 8, 8, GFX_FONT_TEXT, GFX_BLACK, "GB error");
  gfxText(fb, 8, 32, GFX_FONT_TEXT, GFX_BLACK, play.err);
  gfxText(fb, 8, 276, GFX_FONT_TEXT, GFX_BLACK, "SELECT+START: menu");
}

// 소리: 프레임마다 267 표본 (16 kHz) — 초당 15,947 로 I2S 보다 0.3 % 모자라고, 화면을 보낼 때 TE 를 최대 37 ms 기다린다.
// 그래서 처음 (그리고 비었을 때) 목표 (GB_SND_TARGET_MS) 만큼 조용한 소리를 먼저 깔고,
// 쌓인 것이 목표보다 적으면 모자란 만큼 (한 번에 최대 64 표본) 마지막 표본을 이어 낸다.
static void gbSound(void)
{
  static int16_t pad[128];
  const int16_t *p;
  uint32_t       n      = gbGameAudio(&p);
  uint32_t       target = i2sGetSampleRate() * GB_SND_TARGET_MS / 1000 * 2;
  uint32_t       fill   = HW_MIXER_MAX_BUF_LEN - 1 - i2sAvailableForWrite(HW_I2S_CH_GAME);

  if (n < 2)
    return;
  if (host.snd_primed)
  {
    uint32_t ms = fill / 2 * 1000 / i2sGetSampleRate();
    if (ms < host.snd_min_ms) host.snd_min_ms = ms;
    if (fill < 2)             host.snd_under++;
  }
  if (fill < 2)                                                // 처음 · 끊긴 뒤: 조용한 소리를 목표만큼 먼저
  {
    memset(pad, 0, sizeof(pad));
    for (uint32_t k = 0; k + 128 <= target; k += 128)
      i2sWrite(HW_I2S_CH_GAME, pad, 128);
    fill = target / 128 * 128;
  }
  if (fill + n >= HW_MIXER_MAX_BUF_LEN - 1)                    // 따라잡는 중 — 넘치는 것은 버린다
    return;
  i2sWrite(HW_I2S_CH_GAME, (int16_t *)p, n);
  host.snd_made  += n / 2;
  host.snd_primed = true;
  fill           += n;
  if (fill < target)
  {
    uint32_t m = (target - fill + 1) & ~1u;
    if (m > 128) m = 128;
    for (uint32_t k = 0; k < m; k++)
      pad[k] = p[n - 2 + (k & 1)];
    i2sWrite(HW_I2S_CH_GAME, pad, m);
    host.snd_made += m / 2;
  }
}

// GB 상태 저장 (1) · 불러오기 (2) · 정보 (3) — 멈춤 메뉴와 CLI m42 gbst 가 같이 쓴다. msg = 결과 (영문)
static bool gbStateDo(int what, char *msg, size_t n)
{
  char     err[40] = "";
  uint32_t t0      = millis();
  bool     ok;

  if (what == 3)
  {
    gb_state_info_t st;

    if (!gbGameStateInfo(&st))
    {
      snprintf(msg, n, "state: none");
      return false;
    }
    snprintf(msg, n, "state: %d B, %s, saved %s%02d-%02d-%02d %02d:%02d:%02d", (int)st.size,
             st.usable ? "usable" : "not usable (other core layout)", st.year ? "20" : "", st.year, st.month, st.day,
             st.hour, st.min, st.sec);
    return true;
  }
  ok = what == 1 ? gbGameStateSave(err, sizeof(err)) : gbGameStateLoad(err, sizeof(err));
  snprintf(msg, n, "state %s %s (%d ms)", what == 1 ? "save" : "load", ok ? "OK" : err, (int)(millis() - t0));
  logPrintf("[%s] gb %s\n", ok ? "OK" : "E_", msg);
  return ok;
}

// GB 멈춤 메뉴 아래 줄 (저장한 시각 · 없음 · 맞지 않음). 반환 = 고를 수 없는 항목 비트
static uint32_t gbStateNote(char *note, size_t n)
{
  gb_state_info_t st;

  if (play.is_error)
  {
    snprintf(note, n, "오류로 멈춤");
    return (1u << 1) | (1u << 2);
  }
  if (!gbGameStateInfo(&st))
  {
    snprintf(note, n, "저장한 상태 없음");
    return 1u << 2;
  }
  if (!st.usable)
  {
    snprintf(note, n, "맞지 않는 상태 (코어가 바뀜)");
    return 1u << 2;
  }
  if (st.year == 0)
    snprintf(note, n, "저장한 상태 있음 (시각 모름)");
  else
    snprintf(note, n, "저장: %02d/%02d %02d:%02d", st.month, st.day, st.hour, st.min);
  return 0;
}

static void runPlayGb(int i)
{
  static const char *const items[GB_PAUSE_CNT] = {"계속하기", "상태 저장", "상태 불러오기", "설정", "다시 시작", "나가기"};
  const uint32_t combo    = (1 << BTN_SELECT) | (1 << BTN_START);
  uint32_t       pre_mask = 0xFFFFFFFF;
  uint32_t       ignore   = 0;
  uint64_t       t0       = 0;
  uint32_t       emu      = 0;                      // t0 부터 돌린 GB 프레임
  int            sel      = 0;
  uint32_t       dis      = 0;                      // 멈춤 메뉴에서 고를 수 없는 항목
  char           note[48] = "";
  char           msg[96];
  char           path[M42_ENT_STR];

  memset(&play, 0, sizeof(play));
  play.cart  = i;
  play.is_gb = true;
  if (p_pause_fb == NULL)
    p_pause_fb = memMalloc(GFX_FB_SIZE);

  launcherSetEnable(false);
  infoSetEnable(false);
  is_stop_req = false;
  statusStart(gameGetInfo(i) != NULL ? gameGetInfo(i)->id : "?");
  hostQuiet();
  host.snd_made = 0; host.snd_under = 0; host.snd_min_ms = UINT32_MAX; host.snd_primed = false;
  if (p_pause_fb == NULL)
    goto out;
  if (!gbPath(i, path, sizeof(path)) || !gbGameOpen(path, true, p_sram_buf, gbMemSize(), play.err, sizeof(play.err)))
  {
    if (play.err[0] == 0)
      snprintf(play.err, sizeof(play.err), "not a gb rom");
    play.is_error = true;
    gbShowError(p_pause_fb);
  }

  play.start_ms = millis();
  t0            = time_us_64();
  while (!m42_is_abort)
  {
    uint32_t mask    = inputGet();
    uint32_t pressed = mask & ~pre_mask;

    pre_mask = mask;

    if (gbst_req != 0)                              // CLI m42 gbst — 프레임 사이에서
    {
      bool ok = (gbst_req == 3 || !play.is_error) && gbStateDo(gbst_req, msg, sizeof(msg));

      if (gbst_req != 3 && play.is_error)
        snprintf(msg, sizeof(msg), "game error");
      if (ok && gbst_req == 2)
      {
        play.is_paused = false;
        hostQuiet();
      }
      if (play.is_paused)
      {
        dis         = gbStateNote(note, sizeof(note));
        pause_drawn = -1;
      }
      strlcpy(gbst_msg, msg, sizeof(gbst_msg));
      gbst_req = 0;
      t0       = time_us_64();
      emu      = 0;
    }

    // 오류 화면은 p_pause_fb 에만 있어 창을 덧그리지 않는다
    quick_play_t qp = !play.is_error ? quickPlay(pressed) : QP_NONE;
    if (qp != QP_NONE)
    {
      if (qp == QP_CLOSED)
      {
        ignore  = mask;
        pressed = 0;
      }
      else if (qp == QP_WAIT)
        delay(5);
      else if (play.is_paused)
      {
        pauseDraw(sel, gbGameFb(), items, GB_PAUSE_CNT, dis, note);
        quickPlayDraw(NULL);
      }
      else
        quickPlayDraw(gbGameFb());
      t0  = time_us_64();                           // 멈춘 동안은 세지 않는다
      emu = 0;
      if (qp != QP_CLOSED)
        continue;
    }

    if ((mask & combo) == combo && (pressed & combo))
    {
      play.is_paused = !play.is_paused;
      sel            = 0;
      pause_drawn    = -1;
      hostQuiet();
      if (play.is_paused && !play.is_error && !gbGameSaveFlush())
        logPrintf("[E_] gb save\n");
      if (play.is_paused)
        dis = gbStateNote(note, sizeof(note));
      ignore  = mask;
      pressed = 0;
    }

    if (play.is_paused)
    {
      int act = -1;

      if (pressed & (1 << BTN_UP))
        do { sel = (sel + GB_PAUSE_CNT - 1) % GB_PAUSE_CNT; } while (dis & (1u << sel));
      if (pressed & (1 << BTN_DOWN))
        do { sel = (sel + 1) % GB_PAUSE_CNT; } while (dis & (1u << sel));
      if (pressed & (1 << BTN_A))    act = sel;
      if (pressed & (1 << BTN_B))    act = 0;

      if (act == 0)
      {
        play.is_paused = false;
        ignore         = mask;
      }
      else if (act == 1 || act == 2)                // 상태 저장 · 불러오기
      {
        snprintf(note, sizeof(note), act == 1 ? "저장하는 중..." : "불러오는 중...");
        pauseDraw(sel, gbGameFb(), items, GB_PAUSE_CNT, dis, note);
        st7305Write(p_pause_fb);
        if (gbStateDo(act, msg, sizeof(msg)))
        {
          if (act == 2)                             // 불러오면 바로 이어서 한다
          {
            play.is_paused = false;
            ignore         = mask;
          }
          else
          {
            dis = gbStateNote(note, sizeof(note));
            sel = 0;
          }
        }
        else
        {
          dis = gbStateNote(note, sizeof(note));
          snprintf(note, sizeof(note), "실패: %s", msg + 6);   // msg = "state save <까닭> (N ms)"
        }
        pause_drawn = -1;
      }
      else if (act == 3)
      {
        if (!play.is_error)
          quickOpen();                              // 닫으면 이 메뉴로 돌아온다
      }
      else if (act == 4)
      {
        gbGameClose();
        play.is_paused = false;
        play.is_error  = false;
        play.frames = 0; play.sum_us = 0; play.max_us = 0; play.late = 0; play.shown = 0; play.err[0] = 0;
        ignore = mask;
        if (!gbGameOpen(path, true, p_sram_buf, gbMemSize(), play.err, sizeof(play.err)))
        {
          play.is_error = true;
          gbShowError(p_pause_fb);
        }
        play.start_ms = millis();
      }
      else if (act == 5)
      {
        break;
      }
      else if (sel != pause_drawn)                    // 바뀔 때만 그린다 (runPlay 와 같은 까닭)
      {
        pauseDraw(sel, play.is_error ? p_pause_fb : gbGameFb(), items, GB_PAUSE_CNT, dis, note);
        st7305Write(p_pause_fb);
        pause_drawn = sel;
      }
      else
      {
        delay(10);
      }
      t0  = time_us_64();                           // 멈춘 동안은 세지 않는다
      emu = 0;
      if (play.is_paused)
        continue;
    }

    if (play.is_error)
    {
      st7305Write(p_pause_fb);
      continue;
    }

    uint32_t due = (uint32_t)((time_us_64() - t0) * GB_FPS_X1000 / 1000000000ULL);

    if (due <= emu)
    {
      delay(1);
      continue;
    }
    if (due - emu > GB_CATCHUP_MAX)                 // 너무 늦었다 — 나머지는 버린다 (게임이 느려진다)
    {
      play.late += due - emu - GB_CATCHUP_MAX;
      emu        = due - GB_CATCHUP_MAX;
    }
    ignore &= mask;
    gbGameSetKeys(mask & ~ignore);
    // 화면은 Present 로 줄만 세운다 — TE 인터럽트가 보낸다. 게임 스레드는 TE 를 기다리지 않아 에뮬레이션이
    // 제 박자로 돈다 (전에는 TE 를 바쁘게 기다리다 한 칸 37 ms 를 통째로 잃어 Harry Potter 2 가 54 fps, 56).
    // 줄 선 화면이 아직 나가지 않았으면 이번 묶음은 그리지 않는다 — TE 한 번에 그리기 · 묶기 한 번
    bool draw = !st7305IsQueued();
    while (emu < due)
    {
      uint32_t us = gbGameFrame(draw && emu + 1 == due);   // 마지막 것만 그린다
      emu++;
      play.frames++;
      play.sum_us += us;
      if (us > play.max_us) play.max_us = us;
      gbSound();
    }
    if (draw)
    {
      st7305Present(gbGameFb());
      play.shown++;
    }
  }
  gbGameClose();

out:
  hostQuiet();
  statusEnd(is_stop_req ? GAME_END_STOP : play.is_error ? GAME_END_ERROR : GAME_END_EXIT, play.err);
  play.end_ms    = millis();
  play.is_paused = false;
  play.is_quick  = false;
  st7305WaitDone(100);
  quickReset();
  launcherSetEnable(true);
}

// 표지: 소리 없이 GB_COVER_FRAMES 돌려 마지막 화면을 줄인다. 요청이 오면 그만둔다 (나중에 다시)
static int gbCoverMake(int i, uint8_t *dst)
{
  char path[M42_ENT_STR];
  char err[64];

  if (!gbPath(i, path, sizeof(path)) || !gbGameOpen(path, false, p_sram_buf, gbMemSize(), err, sizeof(err)))
    return -1;
  gbGameSetKeys(0);
  for (int f = 0; f < GB_COVER_FRAMES; f++)
  {
    if (req != REQ_NONE)
    {
      gbGameClose();
      return 1;
    }
    gbGameFrame(f == GB_COVER_FRAMES - 1);
  }
  gbGameCover(dst, GAME_COVER_STRIDE);
  gbGameClose();
  return 0;
}

// ── 표지 ──

static bool coverWanted(void)
{
  if (rescan_req)
    return true;
  for (int k = 0; k < m42EntCount(); k++)
  {
    if (cover_state[k] == COVER_WANT)
      return true;
  }
  return false;
}

// 하나 만든다: 카트 표지 → SD 에 찍어 둔 것 → 찍기 (SD 게임은 찍은 것을 남긴다).
// 요청 (게임 실행 · 측정) 이 오면 그만두고 WANT 로 남긴다
static void coverMakeOne(void)
{
  int              i, cnt = m42EntCount(), how = 0;
  const m42_ent_t *e;
  uint32_t         t0 = millis();
  bool             ok = false;

  for (i = 0; i < cnt && cover_state[i] != COVER_WANT; i++) {}
  if (i == cnt)
    return;
  e = m42EntGet(i);

  if (p_cover[i] == NULL && (p_cover[i] = memMalloc(GAME_COVER_STRIDE * GAME_COVER_H)) == NULL)
  {
    cover_state[i] = COVER_FAIL;
    return;
  }

  if (m42EntCoverLoad(i, p_cover[i], &how))
  {
    cover_how[i] = (uint8_t)how;
    cover_ms[i]  = millis() - t0;
    __dmb();
    cover_state[i] = COVER_OK;
    return;
  }
  cover_how[i] = 0;

  if (e->info.kind == GAME_KIND_GB)
  {
    int r = gbCoverMake(i, p_cover[i]);
    if (r > 0)
      return;                                        // 나중에 다시
    cover_ms[i] = millis() - t0;
    __dmb();
    cover_state[i] = r == 0 ? COVER_OK : COVER_FAIL;
    if (r < 0)
      logPrintf("[E_] gb cover %s\n", e->info.id);
    return;
  }

  if (!m42PoolOpen(m42_sram_kb, M42_PSRAM_KB_DEF))
  {
    cover_state[i] = COVER_FAIL;
    return;
  }
  if (cartLoad(i, false) == 0)
  {
    int f;

    m42_btn_set(0);
    for (f = 0; f < COVER_FRAMES && req == REQ_NONE; f++)
    {
      if (m42Frame(NULL))
        break;
    }
    if (req != REQ_NONE)
    {
      playClose();
      return;                                        // 나중에 다시
    }
    ok = (f == COVER_FRAMES);
    if (ok)
      gfxShrink2(p_cover[i], GAME_COVER_STRIDE, m42_fb());
  }
  playClose();
  if (ok && e->builtin == NULL && !m42EntCoverSave(i, p_cover[i]))
    logPrintf("[W_] m42 cover %s: not saved to sd\n", e->info.id);
  cover_ms[i] = millis() - t0;
  __dmb();
  cover_state[i] = ok ? COVER_OK : COVER_FAIL;
  if (!ok)
    logPrintf("[E_] m42 cover %s\n", e->info.id);
}

// 목록을 바꾸는 순간 (잠금 안) SD 칸의 표지를 처음부터
static void onListSwap(void)
{
  for (int k = m42EntBuiltinCount(); k < M42_CART_MAX; k++)
    cover_state[k] = k < m42EntCount() ? COVER_WANT : COVER_NONE;
}

// 게임 스레드 말고는 모두 코어 0 에 묶는다 (55). 묶지 않으면 메인 스레드 (런처 상단 바의 배터리 · RTC I2C 읽기) ·
// usb · vibrator · cli 가 코어 1 로 와서 게임을 밀어낸다 — 스크롤 스테이지 프레임 시간의 약 9 % (m42 prof).
// 요청마다 다시 한다 (나중에 생긴 스레드도). 쉼 (IDLE) 태스크는 건드리지 않는다
static bool pin_others = true;

static void pinOthers(void)
{
  TaskStatus_t st[24];
  UBaseType_t  n    = uxTaskGetSystemState(st, 24, NULL);
  TaskHandle_t self = xTaskGetCurrentTaskHandle();

  for (UBaseType_t k = 0; k < n; k++)
  {
    TaskHandle_t h = st[k].xHandle;
    if (h == self || h == xTaskGetIdleTaskHandleForCore(0) || h == xTaskGetIdleTaskHandleForCore(1))
      continue;
    vTaskCoreAffinitySet(h, pin_others ? (1 << 0) : tskNO_AFFINITY);
  }
}

void m42Thread(void const *arg)
{
  (void)arg;

  // 코어 1 에 묶고, 중단 알람도 코어 1 에서 받게 이 코어에서 만든다
  vTaskCoreAffinitySet(NULL, 1 << M42_CORE);
  while (get_core_num() != M42_CORE)
    taskYIELD();
  m42_alarm = alarm_pool_create_with_unused_hardware_alarm(4);
  if (m42_alarm == NULL)
    logPrintf("[E_] m42 alarm pool\n");

  // SRAM 이 쪼개지기 전에 Lua 힙 SRAM 몫을 받아 둔다
  extern char     __HeapLimit;
  struct mallinfo mi      = mallinfo();
  int32_t         free_kb;

  boot_free   = (uint32_t)&__HeapLimit - (uint32_t)sbrk(0) + mi.fordblks;
  free_kb     = (int32_t)(boot_free / 1024);
  m42_sram_kb = (uint32_t)constrain(free_kb - M42_SRAM_MARGIN_KB, 0, M42_SRAM_KB_MAX) & ~7u;
  for (; m42_sram_kb > 0; m42_sram_kb -= 8)
  {
    if ((p_sram_buf = malloc(mpoolSramBufSize(m42_sram_kb * 1024))) != NULL)
      break;
  }
  logPrintf("[%s] m42 sram heap %d KB\n", p_sram_buf ? "OK" : "E_", (int)m42_sram_kb);

  m42_vm_set_reader(reader, NULL);
  m42_vm_set_writer(writer, NULL);
  m42_snd_set_stream(stream, NULL);
  // 글꼴은 플래시 자산 영역에서 (service/asset, 40). 없으면 게임의 글자가 나오지 않는다
  for (int k = 0; k < (int)(sizeof(font_names) / sizeof(font_names[0])); k++)
  {
    uint32_t       len;
    const uint8_t *d = assetFind(font_names[k], &len);
    if (d != NULL)
      m42_font_add(font_names[k], d, len);
    else
      logPrintf("[E_] m42 font %s: no asset\n", font_names[k]);
  }

  while (1)
  {
    // 표지를 만들 것이 있으면 기다리지 않고 들여다본다
    osSemaphoreAcquire(h_req, coverWanted() ? 0 : osWaitForever);

    if (synth_req != NULL && req == REQ_NONE)
    {
      uint32_t t0 = millis();
      synthRender(synth_req);
      logPrintf("[OK] m42 synth %d ms (%d samples)\n", (int)(millis() - t0), (int)synth_req->n);
      synth_req->is_done = true;
      synth_req          = NULL;
      continue;
    }

    if (req != REQ_NONE)
      pinOthers();
    if (req == REQ_PLAY)
    {
      int  i  = m42EntFindWhere(req_id, req_where);
      bool gb = i >= 0 && gameGetInfo(i) != NULL && gameGetInfo(i)->kind == GAME_KIND_GB;
      if (i >= 0 && gb)
        runPlayGb(i);
      else if (i >= 0)
        runPlay(i);
    }
    else if (req == REQ_BENCH)
    {
      m42BenchRun();
    }
    else if (rescan_req)
    {
      rescan_run = true;
      rescan_req = false;
      m42EntScan(onListSwap);
      rescan_run = false;
      continue;
    }
    else
    {
      coverMakeOne();
      continue;
    }
    stack_free = uxTaskGetStackHighWaterMark(NULL) * sizeof(StackType_t);
    req        = REQ_NONE;
    is_busy    = false;
  }
}




#if CLI_USE(HW_MPOOL)
void cliCmd(cli_args_t *args)
{
  if (m42ProfCli(args))
    return;
  if (m42BenchCli(args))
    return;

  // 게임을 실제 버튼 · LCD 로 (51). 바로 돌아온다
  if (args->argc == 1 && args->isStr(0, "gbpal"))        // 지금 GBC 팔레트 밝기 (56, 경계 맞추기)
  {
    static uint8_t  luma[64];
    static uint16_t rgb[64];

    if (!gbGameCgbPal(luma, rgb))
    {
      cliPrintf("no gbc game running\n");
      return;
    }
    for (int k = 0; k < 64; k++)
      cliPrintf("%s%d:%3d %02d,%02d,%02d%s", k % 4 == 0 ? (k < 32 ? "bg " : "ob ") : "", k / 4 % 8, luma[k],
                (rgb[k] >> 11) & 31, (rgb[k] >> 6) & 31, rgb[k] & 31, k % 4 == 3 ? "\n" : "  ");
    return;
  }

  if (args->argc == 2 && args->isStr(0, "gbst"))        // GB 상태 저장 · 불러오기 · 정보 (V261220R1) — 게임 스레드가 프레임 사이에서
  {
    int      what = args->isStr(1, "save") ? 1 : args->isStr(1, "load") ? 2 : args->isStr(1, "info") ? 3 : 0;
    uint32_t t0   = millis();

    if (what == 0 || !gbGameIsOpen() || !play.is_gb)
    {
      cliPrintf(what == 0 ? "m42 gbst save|load|info\n" : "no gb game running\n");
      return;
    }
    gbst_msg[0] = 0;
    gbst_req    = what;
    while (gbst_req != 0 && millis() - t0 < GBST_WAIT_MS)
      delay(5);
    if (gbst_req != 0)
    {
      gbst_req = 0;
      cliPrintf("timeout\n");
      return;
    }
    cliPrintf("%s\n", gbst_msg);
    return;
  }
  if (args->argc == 2 && args->isStr(0, "gbopt"))       // GB 코어 시험 옵션 (56): 도는 중에도 바로
  {
    gbGameSetOption(args->argv[1]);
    cliPrintf("gbopt %s\n", args->argv[1]);
    return;
  }
  if (args->argc >= 1 && args->isStr(0, "gbthr"))       // GBC 밝기 → 5 단계 경계 (56). 다음 화면부터 (팔레트를 다시 셀 때)
  {
    uint8_t thr[4];

    if (args->argc == 5)
    {
      for (int k = 0; k < 4; k++)
        thr[k] = (uint8_t)constrain(args->getData(k + 1), 0, 255);
      gbGameSetCgbThr(thr);
    }
    gbGameGetCgbThr(thr);
    cliPrintf("gbc thr : white >= %d, 25%% >= %d, 50%% >= %d, 75%% >= %d, else black (luma 0~255)\n",
              thr[0], thr[1], thr[2], thr[3]);
    return;
  }

  if (args->argc >= 2 && args->isStr(0, "run"))
  {
    char id[M42_ENT_STR] = "";
    int  i;

    for (int k = 1; k < args->argc; k++)             // 띄어쓰기가 있는 id (GB 롬 이름) 는 이어 붙인다
      snprintf(id + strlen(id), sizeof(id) - strlen(id), "%s%s", k > 1 ? " " : "", args->getStr(k));
    i = gameFind(id);
    if (i < 0 && args->argc == 2 && id[0] >= '0' && id[0] <= '9')   // 목록 번호
      i = (int)args->getData(1) < gameCount() ? (int)args->getData(1) : -1;
    if (i < 0)
    {
      cliPrintf("no game: %s (m42 list)\n", id);
      return;
    }
    inputHold(0);
    if (!gameRun(i))
    {
      cliPrintf("busy (m42 stop)\n");
      return;
    }
    cliPrintf("run %s (menu: SELECT+START, or m42 stop)\n", gameGetInfo(i) != NULL ? gameGetInfo(i)->id : id);
    return;
  }

  // 터치 · 기울기 넣기 (62 TOUCH · TILT 와 같다)
  if ((args->argc == 3 || args->argc == 4) && args->isStr(0, "touch"))
  {
    uint32_t ms = args->argc == 4 ? (uint32_t)args->getData(3) : 100;
    gameInjectTouch(true, args->getData(1), args->getData(2), ms);
    cliPrintf("touch %d,%d for %d ms%s\n", args->getData(1), args->getData(2), (int)ms, ms ? "" : " (until m42 touch off)");
    return;
  }
  if (args->argc >= 4 && args->isStr(0, "tilt"))
  {
    uint32_t ms = args->argc >= 5 ? (uint32_t)args->getData(4) : 1000;
    gameInjectTilt(args->getData(1), args->getData(2), args->getData(3), ms);
    cliPrintf("tilt %d %d %d mg for %d ms%s\n", args->getData(1), args->getData(2), args->getData(3), (int)ms,
              ms ? "" : " (until m42 tilt off)");
    return;
  }
  if (args->argc == 2 && (args->isStr(0, "touch") || args->isStr(0, "tilt")) && args->isStr(1, "off"))
  {
    gameInjectRelease(args->isStr(0, "touch"), args->isStr(0, "tilt"));
    cliPrintf("%s released\n", args->getStr(0));
    return;
  }

  if (args->argc == 1 && args->isStr(0, "stop"))
  {
    gameStop();
    cliPrintf("stop %s\n", is_busy ? "timeout" : "OK");
    return;
  }

  if (args->argc == 1 && args->isStr(0, "list"))
  {
    static const char *const st[]  = {"-", "wait", "shot", "FAIL"};
    static const char *const how[] = {"shot", "cart", "sd"};
    uint32_t ms;
    int      skip;

    m42EntScanInfo(&ms, &skip);
    gameListLock();
    cliPrintf("%d games (builtin %d, flash %d, sd %d), list gen %d, scan %d ms, %d dirs skipped\n", gameCount(),
              gameCountWhere(GAME_BUILTIN), gameCountWhere(GAME_FLASH), gameCountWhere(GAME_SD), (int)gameListGen(), (int)ms,
              skip);
    cliPrintf("%-3s %-10s %-4s %-8s %-11s %s\n", "#", "id", "at", "version", "cover", "title");
    for (int i = 0; i < gameCount(); i++)
    {
      const m42_ent_t *e = m42EntGet(i);
      static const char *const at[] = {"fw", "sd", "fl", "ram"};
      bool                     sd = e->info.where == GAME_SD;
      cliPrintf("%-3d %-10s %-4s %-8s %-4s %4d ms  %s%s%s\n", i, e->info.id, at[e->info.where], e->info.version,
                cover_state[i] == COVER_OK ? how[cover_how[i]] : st[cover_state[i]], (int)cover_ms[i], e->info.title,
                !sd ? (e->info.where == GAME_FLASH ? "  /flash/games/" : "") : e->info.kind == GAME_KIND_GB ? "  " : "  /games/",
                e->info.where == GAME_BUILTIN ? "" : e->dir);
    }
    gameListUnlock();
    return;
  }

  if (args->argc >= 1 && args->isStr(0, "store"))  // 플래시 게임 영역 · RAM 묶음 (64)
  {
    store_info_t in;

    if (args->argc == 4 && args->isStr(1, "rm"))
    {
      uint16_t err = storeRemove(args->isStr(2, "ram") ? GAME_RAM : GAME_FLASH, args->getStr(3));
      cliPrintf("rm %s %s: 0x%04X\n", args->getStr(2), args->getStr(3), err);
      gameRescan();
      return;
    }
    storeGetInfo(&in);
    cliPrintf("flash  : %d games, free %d / %d KB, largest %d KB, last op %d ms (erase %d, write %d)\n", in.flash_games,
              (int)(in.flash_free / 1024), (int)(in.flash_total / 1024), (int)(in.flash_max / 1024), (int)in.last_ms,
              (int)in.erase_ms, (int)in.write_ms);
    cliPrintf("ram    : %s %d / %d KB\n", in.ram_loaded ? in.ram_dir : "-", (int)(in.ram_used / 1024), (int)(in.ram_max / 1024));
    storeLock();
    for (int w = GAME_FLASH; w <= GAME_RAM; w++)
    {
      for (int g = 0; g < storeCount((game_where_t)w); g++)
      {
        store_file_view_t v;
        storeFile((game_where_t)w, g, 0, &v);
        cliPrintf("%-5s %-16s %3d files %6d KB  at 0x%08X\n", w == GAME_FLASH ? "flash" : "ram", storeDir((game_where_t)w, g),
                  storeFileCount((game_where_t)w, g), (int)(storeGameSize((game_where_t)w, g) / 1024), (unsigned)(uintptr_t)v.data);
        if (args->argc == 2 && args->isStr(1, "files"))
          for (int k = 0; k < storeFileCount((game_where_t)w, g); k++)
          {
            storeFile((game_where_t)w, g, k, &v);
            cliPrintf("        %-32s %8d B  crc %08X\n", v.name, (int)v.size, (unsigned)v.crc);
          }
      }
    }
    storeUnlock();
    if (args->argc == 1)
      cliPrintf("m42 store [files] | rm flash|ram <dir>\n");
    return;
  }

  if (args->argc == 1 && args->isStr(0, "scan"))
  {
    uint32_t gen = gameListGen(), t0 = millis();

    gameRescan();
    while (gameListGen() == gen && millis() - t0 < 5000)
      delay(10);
    cliPrintf("scan %s: %d sd games (m42 list)\n", gameListGen() != gen ? "OK" : "timeout (busy?)", gameCountWhere(GAME_SD));
    return;
  }

  if (args->argc >= 1 && args->isStr(0, "cover"))
  {
    int i = args->argc >= 2 ? gameFind(args->getStr(1)) : -1;

    for (int k = 0; k < gameCount(); k++)
    {
      if (i < 0 || i == k)
        cover_state[k] = COVER_NONE;
    }
    gameCoverRequest(i);
    cliPrintf("cover %s: requested\n", i < 0 ? "all" : args->getStr(1));
    return;
  }

  // 55 시험: 다른 스레드를 코어 0 에 묶을지 (다음 실행부터)
  if (args->argc >= 1 && args->isStr(0, "pin"))
  {
    if (args->argc == 2)
      pin_others = args->isStr(1, "on");
    cliPrintf("pin others to core 0: %s\n", pin_others ? "on" : "off");
    return;
  }

  // 게임 소리를 얼마나 쌓아 둘지 (ms). 적으면 반응이 빠르고 늦은 프레임에 끊긴다
  if (args->argc >= 1 && args->isStr(0, "snd"))
  {
    if (args->argc == 2)
      host.snd_target_ms = constrain(args->getData(1), 20, 120);
    cliPrintf("snd target %d ms\n", (int)host.snd_target_ms);
    return;
  }

  // 방 화면 (68-2)
  if (args->argc >= 1 && args->isStr(0, "room"))
  {
    if (args->argc == 3 && args->isStr(1, "key"))
      room_key = args->isStr(2, "on");
    else if (args->argc <= 2 && is_busy && req == REQ_PLAY && !play.is_gb)
    {
      const char *str = args->argc == 2 ? args->getStr(1) : "";      // 게임의 net.start 대신 (net.data 에 갈 글)

      room_start.mode     = M42_NET_INPUT;
      room_start.data_len = (uint16_t)MIN(strlen(str), sizeof(room_start.data));
      memcpy(room_start.data, str, room_start.data_len);
      room_req = true;
    }
    cliPrintf("room %s, SELECT key %s, files %08X\n", roomIsOpen() || room_req ? "open" : "closed", room_key ? "on" : "off", (unsigned)files_hash);
    return;
  }

  // 2인용 (68-4)
  if (args->argc >= 1 && args->isStr(0, "net"))
  {
    if (args->argc == 3 && args->isStr(1, "delay"))
      net_delay = (uint8_t)constrain(args->getData(2), 1, M42_NET_DELAY_MAX);
    m42LinkCli(args);
    cliPrintf("delay   : %d frame (room host decides)\n", net_delay);
    return;
  }

  // 입력 늦추기 시험 (68-0). key on 이면 게임 중 SELECT 로 바꾼다
  if (args->argc >= 1 && args->isStr(0, "lag"))
  {
    if (args->argc == 3 && args->isStr(1, "key"))
      lag_key = args->isStr(2, "on");
    else if (args->argc == 3 && args->isStr(1, "skip"))
      lag_skip = args->isStr(2, "on");
    else if (args->argc == 2)
      lag_frames = constrain(args->getData(1), 0, LAG_MAX);
    cliPrintf("lag %d frame (%d ms), skip %s, SELECT key %s\n", (int)lag_frames, (int)lag_frames * 375 / 10,
              lag_skip ? "on" : "off", lag_key ? "on" : "off");
    return;
  }

  if (args->argc == 1 && args->isStr(0, "stat"))
  {
    uint32_t ms = (play.end_ms ? play.end_ms : millis()) - play.start_ms;

    cliPrintf("state  : %s\n", !is_busy ? "idle" : req == REQ_PLAY ? (play.is_quick ? "quick" : play.is_paused ? "pause" : "run") : "bench");
    if (play.cart >= 0)
    {
      const game_info_t *gi = gameGetInfo(play.cart);
      cliPrintf("game   : %s\n", gi != NULL ? gi->id : "?");
      uint32_t fps10 = ms ? (uint32_t)((uint64_t)play.frames * 10000 / ms) : 0;
      cliPrintf("frames : %d, %d.%d fps\n", (int)play.frames, (int)(fps10 / 10), (int)(fps10 % 10));
      cliPrintf("frame  : avg %d us, max %d us, late %d\n",
                play.frames ? (int)(play.sum_us / play.frames) : 0, (int)play.max_us, (int)play.late);
      if (play.is_gb)
      {
        gb_game_info_t gi_;
        gbGameGetInfo(&gi_);
        uint32_t sh10 = ms ? (uint32_t)((uint64_t)play.shown * 10000 / ms) : 0;
        cliPrintf("gb     : \"%s\" %s, rom %d KB (load %d ms), cart ram %d B, core %d B, mem %d / %d B\n", gi_.title,
                  gi_.is_cgb ? "CGB" : "DMG", (int)(gi_.rom_size / 1024), (int)gi_.load_ms, (int)gi_.save_size,
                  (int)gi_.state_size, (int)gi_.mem_used, (int)gbMemSize());
        cliPrintf("screen : %d shown, %d.%d fps (late = dropped gb frames)\n", (int)play.shown, (int)(sh10 / 10), (int)(sh10 % 10));
      }
      else
      {
        cliPrintf("heap   : %d KB (sram %d, psram %d)\n", (int)(m42_vm_heap_used() / 1024),
                  (int)(mpoolGetSramUsed(&m42_pool) / 1024), (int)(mpoolGetPsramUsed(&m42_pool) / 1024));
      }
      cliPrintf("input  : hold 0x%02X, touch %s %d,%d (%d), tilt %s %d %d %d mg\n", (int)inputGetHold(),
                host.touch_down ? "down" : "up", host.touch_x, host.touch_y, (int)host.touch_cnt,
                host.tilt_ok ? "OK" : "FAIL", host.tilt[0], host.tilt[1], host.tilt[2]);
      cliPrintf("sound  : made %d ms, target %d ms, min left %d ms, empty %d, mix avg %d us max %d us\n",
                (int)(host.snd_made * 1000ULL / i2sGetSampleRate()), (int)host.snd_target_ms,
                host.snd_min_ms == UINT32_MAX ? -1 : (int)host.snd_min_ms, (int)host.snd_under,
                play.frames ? (int)(host.snd_us_sum / play.frames) : 0, (int)host.snd_us_max);
      cliPrintf("vibe   : %d now, %d changes\n", (int)host.vibe, (int)host.vibe_cnt);
      cliPrintf("clock  : %s\n", host.clock_ok ? "RTC" : "not set (date() = nil)");
      uint32_t sc, su; bool sd_;
      m42EntSaveInfo(&sc, &su, &sd_);
      cliPrintf("save   : %s, lfs writes %d, last %d us%s\n", gameGetInfo(play.cart) && gameGetInfo(play.cart)->where == GAME_BUILTIN ? "lfs" : "sd",
                (int)sc, (int)su, sd_ ? ", pending" : "");
      if (play.err[0])
        cliPrintf("error  : %s\n", play.err);
    }
    cliPrintf("stack  : %d B free\n", (int)stack_free);
    return;
  }

  if (args->argc == 1 && args->isStr(0, "info"))
  {
    cliPrintf("runtime   : %s\n", M42_RUNTIME_REV);
    cliPrintf("api       : %d, fps %d, snd %d Hz\n", M42_API_VERSION, M42_FPS_DEFAULT, M42_SND_RATE);
    cliPrintf("clock     : %d MHz, game core %d\n", (int)(clock_get_hz(clk_sys) / 1000000), M42_CORE);
#ifdef M42_SPR_PSRAM
    cliPrintf("spr pool  : %d KB PSRAM\n", M42_SPR_POOL_BYTES / 1024);
#else
    cliPrintf("spr pool  : %d KB SRAM\n", M42_SPR_POOL_BYTES / 1024);
#endif
    extern char __HeapLimit;
    struct mallinfo mi = mallinfo();
    cliPrintf("sram heap : %d KB (Lua heap SRAM part, kept from boot, malloc free then %d B)\n", (int)m42_sram_kb, (int)boot_free);
    cliPrintf("sram free : %d KB (malloc)\n", (int)(((uint32_t)&__HeapLimit - (uint32_t)sbrk(0) + mi.fordblks) / 1024));
    cliPrintf("rtos heap : %d KB free, min %d KB (of %d KB)\n", (int)(xPortGetFreeHeapSize() / 1024),
              (int)(xPortGetMinimumEverFreeHeapSize() / 1024), (int)(configTOTAL_HEAP_SIZE / 1024));
    cliPrintf("fonts     : galmuri9 galmuri11 galmuri11b neodgm\n");
    return;
  }

  cliPrintf("m42 info | list | scan        : scan = read sd /games again\n");
  cliPrintf("m42 run id|# | stop | stat\n");
  cliPrintf("m42 gbopt idle|noidle|single|dual : gb core test options\n");
  cliPrintf("m42 gbthr [w l m d]      : gbc luma (0~255) edges for white/25/50/75%% (default %s)\n", "200 150 100 50");
  cliPrintf("m42 gbst save|load|info  : gb save state (<rom>.st1, one slot)\n");
  cliPrintf("m42 touch x y [ms] | off    : put a touch (ms 0 = until off, default 100)\n");
  cliPrintf("m42 tilt x y z [ms] | off   : put tilt in mg (ms 0 = until off, default 1000)\n");
  cliPrintf("m42 cover [id]           : make covers again\n");
  cliPrintf("m42 pin [on|off]         : other threads on core 0 (default on)\n");
  cliPrintf("m42 room [data] | key on|off : 2 player room screen in a Lua game, key = SELECT opens it\n");
  cliPrintf("m42 net [rand on|off] [delay 1~3] : 2 player link statistics, rand = random buttons (test)\n");
  cliPrintf("m42 lag [0~%d] | skip on|off | key on|off : delay buttons by frames (Lua games), key = SELECT changes it in game\n", LAG_MAX);
  cliPrintf("m42 snd [target_ms]      : game sound buffered (20~120, default %d)\n", SND_TARGET_MS_DEF);
  m42BenchHelp();
  m42ProfHelp();
  cliPrintf("(buttons: key a+right [ms] | hold left|none)\n");
}
#endif

// 게임 명령 (62) STAT — cmd 스레드가 읽는다 (게임 스레드가 바꾸는 중일 수 있다 — 통계라 괜찮다)
void gameGetStat(game_stat_t *p)
{
  memset(p, 0, sizeof(*p));
  if (!is_busy || req != REQ_PLAY || play.cart < 0)
    return;
  const game_info_t *gi = gameGetInfo(play.cart);
  p->state    = play.is_error ? GAME_STATE_ERROR : play.is_paused || play.is_quick ? GAME_STATE_PAUSE : GAME_STATE_RUN;
  snprintf(p->id, sizeof(p->id), "%s", gi != NULL ? gi->id : "?");
  p->frames   = play.frames;
  p->run_ms   = millis() - play.start_ms;
  p->avg_us   = play.frames ? (uint32_t)(play.sum_us / play.frames) : 0;
  p->max_us   = play.max_us;
  p->late     = play.late;
  if (!play.is_gb)
  {
    p->heap_kb  = (uint32_t)(m42_vm_heap_used() / 1024);
    p->sram_kb  = (uint32_t)(mpoolGetSramUsed(&m42_pool) / 1024);
    p->psram_kb = (uint32_t)(mpoolGetPsramUsed(&m42_pool) / 1024);
  }
  p->snd_under = host.snd_under;
}
