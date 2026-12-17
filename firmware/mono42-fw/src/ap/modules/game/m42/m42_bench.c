#include "module.h"
#include "m42.h"
#include "mpool.h"
#include "mem.h"
#include "ui/app/info/info.h"
#include "pico/time.h"
#include "hardware/clocks.h"
#include <malloc.h>
#include <stdio.h>
#include <unistd.h>
#include <string.h>


/*
 * m42_bench — Lua 런타임을 기기에서 돌려 프레임 시간을 잰다 (50)
 *
 * studio tools/pico-bench/main.c (Pico 2, 150 MHz, PSRAM 없음) 와 같은 측정 · 같은 흉내 입력이라
 * studio docs/12-device-speed.md 의 값과 바로 비교한다. CUBE 는 스테이지 4 · 5 · 7 을 메뉴 입력으로 골라 잰다
 * (studio 가 준 입력 — 시뮬레이터에서 같은 입력으로 프레임마다 맞춰 본다).
 *
 *   CLI `m42 bench` → 게임 스레드 (코어 1) 가 측정 → CLI 가 결과를 찍는다
 *   CLI `m42 run 게임` → 게임 스레드가 실제 버튼으로 돌리고 LCD 에 낸다 (51). 바로 돌아온다
 *       버튼 = 실제 버튼 | CLI `m42 key` · `m42 hold` 로 넣은 것 — PC 에서 (Claude 도) 직접 플레이한다.
 *       화면은 tools/lcd_shot.py 로 본다. 끝: SELECT+START 1 초, 또는 `m42 stop`
 *       LCD TE (26.7 Hz) 에 맞춰 한 프레임씩. 정보 화면은 그동안 끈다 (화면은 한 곳만 그린다)
 *
 * 런타임은 전역 상태 하나라 m42_* 는 모두 이 스레드에서만 부른다. 예외는 m42_vm_interrupt 하나:
 * 한 프레임이 M42_LIMIT_MS 를 넘으면 코어 1 의 알람이 부른다 (알람은 프레임 직전에 켜고 직후에 끈다).
 *
 * Lua 힙은 일마다 새 mpool (SRAM 몫 → PSRAM 몫) 을 만들고 끝나면 통째로 돌려준다.
 */


#define M42_CORE          1                   // 게임은 코어 1. 화면 · SD · 소리 · USB 는 코어 0 (55)
#define M42_LIMIT_MS      1000                // 한 프레임
#define M42_LOAD_LIMIT_MS 10000               // 불러오기 (init 까지). CUBE 는 1 초를 넘는다
#define M42_SRAM_KB_MAX   160                 // 부팅 때 이만큼 (안 되면 16 KB 씩 줄여) 받아 계속 쓴다
#define M42_PSRAM_KB_DEF  2048                // 런타임 힙 한도 1 MB + TLSF 머리 · 여유 (CUBE 최대 약 608 KB)
#define M42_TRACE_MAX     600                 // 프레임마다 시간을 남기는 일 (CUBE) 의 최대 프레임

#define A(n) extern const char a_##n[], a_##n##_end[];
A(lua) A(int) A(tab) A(flt) A(loop) A(draw) A(iso) A(isorot) A(cube) A(cube_st) A(cube_art) A(cube_bat)
A(blocks) A(bricks) A(bugtap) A(tiltball) A(galmuri11) A(galmuri9)

typedef uint8_t (*btn_fn_t)(int f, int stage);

typedef struct
{
  const char *name;
  const char *src;
  const char *end;
  int         frames;
  btn_fn_t    btn;
  int         stage;                          // CUBE 스테이지 (0 = 고르지 않음)
} work_t;

typedef struct
{
  int      ok;
  int      done;
  uint32_t load_us, avg_us, max_us, max_frame, peak_kb;
  uint32_t sram_peak, psram_peak, spill, move;
  char     err[96];
} res_t;


void m42_poly_fx(const int32_t *xy, int n, int c);   // 런타임 안쪽 (m42_internal.h) — 정수 poly

static bool m42BenchModuleInit(void);
static void m42Thread(void const *arg);
#if CLI_USE(HW_MPOOL)
static void cliCmd(cli_args_t *args);
#endif
static uint8_t btnFake(int f, int stage);
static uint8_t btnCube(int f, int stage);

MODULE_DEF(m42_bench)
{
  .name     = "m42_bench",
  .priority = MODULE_PRI_NORMAL,
  .init     = m42BenchModuleInit,
};

static const work_t works[] = {
  {"lua",      a_lua,      a_lua_end,      120, btnFake, 0},
  {"int",      a_int,      a_int_end,      60,  btnFake, 0},
  {"tab",      a_tab,      a_tab_end,      60,  btnFake, 0},
  {"flt",      a_flt,      a_flt_end,      60,  btnFake, 0},
  {"loop",     a_loop,     a_loop_end,     1,   btnFake, 0},
  {"cube",     a_cube,     a_cube_end,     300, btnFake, 0},
  {"draw",     a_draw,     a_draw_end,     60,  btnFake, 0},
  {"iso",      a_iso,      a_iso_end,      60,  btnFake, 0},
  {"isorot",   a_isorot,   a_isorot_end,   60,  btnFake, 0},
  {"blocks",   a_blocks,   a_blocks_end,   600, btnFake, 0},
  {"bricks",   a_bricks,   a_bricks_end,   600, btnFake, 0},
  {"bugtap",   a_bugtap,   a_bugtap_end,   600, btnFake, 0},
  {"tiltball", a_tiltball, a_tiltball_end, 600, btnFake, 0},
  {"cube4",    a_cube,     a_cube_end,     440, btnCube, 4},
  {"cube5",    a_cube,     a_cube_end,     440, btnCube, 5},
  {"cube7",    a_cube,     a_cube_end,     440, btnCube, 7},
};
#define WORK_CNT  (int)(sizeof(works) / sizeof(works[0]))

typedef struct
{
  int      work;
  bool     is_error;
  uint32_t start_ms;
  uint32_t frames;
  uint64_t sum_us;
  uint32_t max_us;
  uint32_t late;                              // 앞 화면에서 40 ms 넘게 걸린 프레임 (TE 하나를 놓쳤다)
  char     err[160];
} play_t;

#define PLAY_QUIT_MS      1000                // SELECT+START 를 이만큼 누르면 끝

static osSemaphoreId_t  h_req      = NULL;
static volatile bool    is_play_req = false;
static play_t           play       = {.work = -1};
static volatile uint32_t inj_hold  = 0;             // m42 hold — 풀 때까지
static volatile uint32_t inj_key   = 0;             // m42 key — inj_until 까지
static volatile uint32_t inj_until = 0;
static volatile bool    is_busy    = false;
static volatile bool    is_abort   = false;
static int              req_work   = -1;           // -1 = 모두
static uint32_t         req_sram_kb  = 0;
static void            *p_sram_buf   = NULL;           // Lua 힙 SRAM 몫 (관리 구조 포함)
static uint32_t         sram_kb      = 0;
static uint32_t         req_psram_kb = M42_PSRAM_KB_DEF;
static mpool_t          pool;
static alarm_pool_t    *p_alarm    = NULL;
static uint32_t         stack_free = 0;
static char             gc_prefix[160] = "";            // 시험용: 소스 앞에 붙이는 한 줄 (m42 gc)

static res_t            res[WORK_CNT];
static uint32_t         trace_us[3][M42_TRACE_MAX];   // cube4 · cube5 · cube7 프레임마다
static uint32_t         mix_us_idle, mix_us_8, c_us;
static uint32_t         d_cls, d_clsg, d_rect, d_rectg, d_hl, d_dl, d_txt, d_txt11, d_spr;
static uint32_t         d_pq36, d_pq150, d_po150, d_pw150, d_fx1, d_fx36, d_ln24;
static int16_t          snd_buf[600];




bool m42BenchModuleInit(void)
{
  h_req = osSemaphoreNew(1, 0, NULL);
  if (h_req == NULL)
    return false;

#if CLI_USE(HW_MPOOL)
  cliAdd("m42", cliCmd);
#endif
  return threadCreate("m42", m42Thread, NULL, _HW_DEF_THREAD_M42_PRI, _HW_DEF_THREAD_M42_STACK);
}

// ── 런타임이 부르는 것 (m42_config.h) ──

void *m42PoolRealloc(void *ptr, size_t size)
{
  return mpoolRealloc(&pool, ptr, size);
}

void m42PoolFree(void *ptr)
{
  mpoolFree(&pool, ptr);
}

// require 가 읽는 파일 (CUBE)
static const char *reader(void *ctx, const char *path, size_t *len)
{
  (void)ctx;
  if (strcmp(path, "stages.lua") == 0)      { *len = (size_t)(a_cube_st_end - a_cube_st);   return a_cube_st; }
  if (strcmp(path, "art.lua") == 0)         { *len = (size_t)(a_cube_art_end - a_cube_art); return a_cube_art; }
  if (strcmp(path, "art_battery.lua") == 0) { *len = (size_t)(a_cube_bat_end - a_cube_bat); return a_cube_bat; }
  return NULL;
}

static int64_t onLimit(alarm_id_t id, void *ud)
{
  (void)id; (void)ud;
  m42_vm_interrupt();
  return 0;
}

// pico-bench 와 같은 흉내 입력: 8 프레임마다 바뀐다
uint8_t btnFake(int f, int stage)
{
  static const uint8_t pat[] = {1 << M42_BTN_START, 0, 1 << M42_BTN_A, 1 << M42_BTN_LEFT, 1 << M42_BTN_RIGHT, 0,
                                1 << M42_BTN_RIGHT, 1 << M42_BTN_A, 1 << M42_BTN_DOWN, 1 << M42_BTN_UP, 1 << M42_BTN_LEFT, 0};
  (void)stage;
  return pat[(f / 8) % sizeof(pat)];
}

// CUBE 스테이지 고르기 (studio 가 준 입력): START → 아래 2 번 → 오른쪽 (n - 1) 번 → A, 누른 프레임 사이에 뗀 프레임.
// 그 뒤 70 프레임 (격자 채우기 + 화면 열림) 이 지나면 A 를 누른 채 30 프레임마다 RIGHT — 방 돌리기를 되풀이
uint8_t btnCube(int f, int stage)
{
  static const uint8_t head[] = {1 << M42_BTN_START, 1 << M42_BTN_DOWN, 1 << M42_BTN_DOWN};
  int key_cnt = 3 + (stage - 1) + 1;
  int play_f  = key_cnt * 2 + 70;

  if (f < key_cnt * 2)
  {
    int k = f / 2;
    if (f & 1)       return 0;
    if (k < 3)       return head[k];
    if (k < key_cnt - 1) return 1 << M42_BTN_RIGHT;
    return 1 << M42_BTN_A;
  }
  if (f < play_f)
    return 0;
  return (1 << M42_BTN_A) | (((f - play_f) % 30 == 29) ? (1 << M42_BTN_RIGHT) : 0);
}

static void runOne(int i)
{
  const work_t *w     = &works[i];
  res_t        *r     = &res[i];
  uint32_t     *trace = w->stage == 4 ? trace_us[0] : w->stage == 5 ? trace_us[1] : w->stage == 7 ? trace_us[2] : NULL;
  uint64_t      sum_us = 0;
  uint32_t      t0;
  alarm_id_t    al;
  int           e;

  memset(r, 0, sizeof(*r));
  if (!mpoolCreateWith(&pool, p_sram_buf, req_sram_kb * 1024, req_psram_kb * 1024))
  {
    snprintf(r->err, sizeof(r->err), "pool %d KB + %d KB", (int)req_sram_kb, (int)req_psram_kb);
    return;
  }

  // m42 gc: 게임의 collectgarbage("incremental", …) 를 다른 GC 설정으로 바꿔 본다 (studio 요청 실험)
  const char *src = w->src;
  size_t      len = (size_t)(w->end - w->src);
  char       *p_src = NULL;
  if (gc_prefix[0] != 0)
  {
    size_t pre = strlen(gc_prefix);
    if ((p_src = memMalloc(pre + len)) == NULL)
    {
      snprintf(r->err, sizeof(r->err), "no psram for gc prefix");
      goto out;
    }
    memcpy(p_src, gc_prefix, pre);
    memcpy(p_src + pre, w->src, len);
    src = p_src;
    len += pre;
  }

  t0 = micros();
  al = alarm_pool_add_alarm_in_ms(p_alarm, M42_LOAD_LIMIT_MS, onLimit, NULL, true);
  e  = m42_vm_load(src, len, w->name);
  alarm_pool_cancel_alarm(p_alarm, al);
  memFree(p_src);                              // 불러온 뒤에는 쓰지 않는다
  if (e)
  {
    snprintf(r->err, sizeof(r->err), "load: %s", m42_vm_error());
    goto out;
  }
  r->load_us = micros() - t0;

  for (int f = 0; f < w->frames && !is_abort; f++)
  {
    uint32_t us;

    m42_btn_set(w->btn(f, w->stage));
    if (w->stage == 0)
    {
      m42_touch_set((f / 20) % 2, (f * 7) % 400, (f * 13) % 300);
      m42_tilt_set(((f / 30) % 3 - 1) * 300, ((f / 45) % 3 - 1) * 300, 950);
    }
    t0 = micros();
    al = alarm_pool_add_alarm_in_ms(p_alarm, M42_LIMIT_MS, onLimit, NULL, true);
    e  = m42_vm_frame();
    us = micros() - t0;
    alarm_pool_cancel_alarm(p_alarm, al);
    if (trace != NULL && f < M42_TRACE_MAX)
      trace[f] = us;
    if (e)
    {
      snprintf(r->err, sizeof(r->err), "frame %d after %d ms: %s", f, (int)(us / 1000), m42_vm_error());
      break;
    }
    r->done = f + 1;
    sum_us += us;
    if (us > r->max_us) { r->max_us = us; r->max_frame = f; }

    char line[M42_LOG_LINE_MAX];
    while (m42_log_pop(line, sizeof(line)) >= 0) {}
  }
  if (r->done > 0)
  {
    r->avg_us  = (uint32_t)(sum_us / r->done);
    r->peak_kb = (uint32_t)(m42_vm_heap_peak() / 1024);
    r->ok      = 1;
  }

out:
  m42_vm_close();
  r->sram_peak  = pool.sram_peak;
  r->psram_peak = pool.psram_peak;
  r->spill      = pool.spill_cnt;
  r->move       = pool.move_cnt;
  mpoolDestroy(&pool);
}

static void playShowError(void)
{
  m42_text_opt_t opt = {.c = 1, .scale = 1, .outline = -1, .wrap = 384};

  m42_clip(0, 0, M42_SCREEN_W, M42_SCREEN_H);
  m42_cls(0);
  m42_text_ex(8, 8, "Lua error", &opt);
  m42_text_ex(8, 32, play.err, &opt);
  m42_text_ex(8, 276, "SELECT+START: quit", &opt);
}

static void runPlay(int i)
{
  const work_t *w = &works[i];
  uint32_t      quit_ms = 0;
  uint32_t      pre_us;
  alarm_id_t    al;
  int           e;

  memset(&play, 0, sizeof(play));
  play.work = i;
  if (!mpoolCreateWith(&pool, p_sram_buf, req_sram_kb * 1024, req_psram_kb * 1024))
  {
    snprintf(play.err, sizeof(play.err), "pool %d KB + %d KB", (int)req_sram_kb, (int)req_psram_kb);
    play.is_error = true;
    return;
  }
  infoSetEnable(false);

  al = alarm_pool_add_alarm_in_ms(p_alarm, M42_LOAD_LIMIT_MS, onLimit, NULL, true);
  e  = m42_vm_load(w->src, (size_t)(w->end - w->src), w->name);
  alarm_pool_cancel_alarm(p_alarm, al);
  if (e)
  {
    snprintf(play.err, sizeof(play.err), "load: %s", m42_vm_error());
    play.is_error = true;
    playShowError();
  }

  play.start_ms = millis();
  pre_us        = micros();
  while (!is_abort)
  {
    uint32_t real = buttonGetData();
    uint32_t quit = (1 << BTN_SELECT) | (1 << BTN_START);

    if ((real & quit) == quit)
    {
      if (quit_ms == 0)
        quit_ms = millis();
      else if (millis() - quit_ms >= PLAY_QUIT_MS)
        break;
    }
    else
    {
      quit_ms = 0;
    }

    if (!play.is_error)
    {
      uint32_t mask = real | inj_hold | ((int32_t)(inj_until - millis()) > 0 ? inj_key : 0);
      uint32_t t0, us;

      m42_btn_set((uint8_t)mask);
      t0 = micros();
      al = alarm_pool_add_alarm_in_ms(p_alarm, M42_LIMIT_MS, onLimit, NULL, true);
      e  = m42_vm_frame();
      us = micros() - t0;
      alarm_pool_cancel_alarm(p_alarm, al);

      char line[M42_LOG_LINE_MAX];
      while (m42_log_pop(line, sizeof(line)) >= 0) {}

      if (e)
      {
        snprintf(play.err, sizeof(play.err), "frame %d: %s", (int)play.frames, m42_vm_error());
        play.is_error = true;
        playShowError();
      }
      else
      {
        play.frames++;
        play.sum_us += us;
        if (us > play.max_us) play.max_us = us;
      }
    }

    st7305Write(m42_fb());                            // TE 를 기다려 보낸다 — 이것이 프레임 박자

    uint32_t now = micros();
    if (!play.is_error && now - pre_us > 40000)
      play.late++;
    pre_us = now;
  }

  m42_vm_close();
  mpoolDestroy(&pool);
  st7305WaitDone(100);
  infoSetEnable(true);
}

static void benchMix(void)
{
  uint32_t a;

  m42_snd_reset();
  a = micros();
  for (int k = 0; k < 30; k++) m42_snd_mix(snd_buf, 533);
  mix_us_idle = (micros() - a) / 30;
  m42_snd_program(1, m42_snd_inst_find("piano"));
  for (int k = 0; k < 8; k++) m42_snd_note_on(1, 48 + k * 3, 100);
  a = micros();
  for (int k = 0; k < 30; k++) m42_snd_mix(snd_buf, 533);
  mix_us_8 = (micros() - a) / 30;
  m42_snd_reset();
}

// C 기준: 'int' 와 같은 일을 C 로 — Lua 가 C 보다 몇 배 느린지
static volatile int32_t cgrid[1024];
static void benchC(void)
{
  int32_t  s = 0;
  uint32_t a;

  for (int i = 0; i < 1024; i++) cgrid[i] = i % 7;
  a = micros();
  for (int k = 0; k < 100; k++)
    for (int r = 0; r < 4; r++)
      for (int y = 0; y < 32; y++)
        for (int x = 1; x <= 32; x++) s += cgrid[y * 32 + x - 1] * (x / 3);
  c_us     = (micros() - a) / 100;
  cgrid[0] = s;
}

#define TIME(var, n, stmt) do { uint32_t _a = micros(); for (int _k = 0; _k < (n); _k++) { stmt; } var = (micros() - _a) / (n); } while (0)
#define TIME10(var, stmt)  do { uint32_t _a = micros(); for (int _k = 0; _k < 100; _k++) { stmt; } var = (micros() - _a) / 10; } while (0)

// C 그리기 함수마다 한 번의 시간 (us). poly 는 10 배 값 (소수 한 자리)
static void benchDraw(void)
{
  static char rows[16 * 16 + 1];
  static const double  q36[]  = {224, 112, 200, 124, 200, 100, 224, 88};
  static const double  q150[] = {124, 112, 100, 124, 100, 250, 124, 238};
  static const double  o150[] = {112, 100, 120, 110, 124, 140, 124, 238, 112, 250, 104, 240, 100, 200, 100, 112};
  static const double  w150[] = {324, 100, 20, 124, 20, 250, 324, 226};
  static const int32_t f1[]   = {200 * 256, 100 * 256, 224 * 256, 100 * 256, 224 * 256, 101 * 256, 200 * 256, 101 * 256};
  static const int32_t f36[]  = {224 * 256, 112 * 256, 200 * 256, 124 * 256, 200 * 256, 100 * 256, 224 * 256, 88 * 256};
  int si;

  for (int i = 0; i < 256; i++) rows[i] = "#o:+%."[(i * 7 + i / 16) % 6];
  m42_spr_def("t", 16, 16, rows);
  si = m42_spr_find("t");
  TIME(d_cls, 20, m42_cls(0));
  TIME(d_clsg, 20, m42_cls(M42_GRAY(8)));
  TIME(d_rect, 20, m42_rect(0, 0, 400, 300, 1, 1));
  TIME(d_rectg, 20, m42_rect(0, 0, 400, 300, M42_GRAY(8), 1));
  TIME(d_hl, 200, m42_line(0, _k % 300, 399, _k % 300, 1));
  TIME(d_dl, 200, m42_line(0, 0, 399, 299, 1));
  TIME(d_txt, 50, m42_text(0, 0, "MONO42 speed test 0123456789", 1));
  m42_font_use("galmuri11");
  TIME(d_txt11, 50, m42_text(0, 0, "MONO42 속도 시험 0123456789", 1));
  m42_font_use("default");
  TIME(d_spr, 200, m42_spr_draw(si, (_k * 13) % 380, (_k * 7) % 280, 0, 1));
  TIME10(d_pq36, m42_poly(q36, 4, M42_GRAY(8), 1));
  TIME10(d_pq150, m42_poly(q150, 4, M42_GRAY(8), 1));
  TIME10(d_po150, m42_poly(o150, 8, M42_GRAY(8), 1));
  TIME10(d_pw150, m42_poly(w150, 4, M42_GRAY(8), 1));
  TIME10(d_fx1, m42_poly_fx(f1, 4, M42_GRAY(8)));
  TIME10(d_fx36, m42_poly_fx(f36, 4, M42_GRAY(8)));
  TIME10(d_ln24, m42_line(200, 100, 224, 112, 1));
}

void m42Thread(void const *arg)
{
  (void)arg;

  // 코어 1 에 묶고, 중단 알람도 코어 1 에서 받게 이 코어에서 만든다
  vTaskCoreAffinitySet(NULL, 1 << M42_CORE);
  while (get_core_num() != M42_CORE)
    taskYIELD();
  p_alarm = alarm_pool_create_with_unused_hardware_alarm(4);
  if (p_alarm == NULL)
    logPrintf("[E_] m42 alarm pool\n");

  // SRAM 이 쪼개지기 전에 Lua 힙 SRAM 몫을 받아 둔다
  for (sram_kb = M42_SRAM_KB_MAX; sram_kb > 0; sram_kb -= 16)
  {
    if ((p_sram_buf = malloc(mpoolSramBufSize(sram_kb * 1024))) != NULL)
      break;
  }
  logPrintf("[%s] m42 sram heap %d KB\n", p_sram_buf ? "OK" : "E_", (int)sram_kb);

  m42_vm_set_reader(reader, NULL);
  m42_font_add("galmuri9", (const uint8_t *)a_galmuri9, (size_t)(a_galmuri9_end - a_galmuri9));
  m42_font_add("galmuri11", (const uint8_t *)a_galmuri11, (size_t)(a_galmuri11_end - a_galmuri11));

  while (1)
  {
    osSemaphoreAcquire(h_req, osWaitForever);

    if (is_play_req)
    {
      runPlay(req_work);
      stack_free = uxTaskGetStackHighWaterMark(NULL) * sizeof(StackType_t);
      is_busy    = false;
      continue;
    }

    for (int i = 0; i < WORK_CNT && !is_abort; i++)
    {
      if (req_work < 0 || req_work == i)
        runOne(i);
    }
    if (req_work < 0 && !is_abort)
    {
      benchMix();
      benchC();
      benchDraw();
    }
    stack_free = uxTaskGetStackHighWaterMark(NULL) * sizeof(StackType_t);
    is_busy    = false;
  }
}




#if CLI_USE(HW_MPOOL)
static int findWork(const char *name)
{
  for (int i = 0; i < WORK_CNT; i++)
  {
    if (strcmp(works[i].name, name) == 0)
      return i;
  }
  return -2;
}

static void printWork(int i)
{
  const res_t *r = &res[i];

  if (!r->ok)
  {
    cliPrintf("%-9s ERROR %s\n", works[i].name, r->err);
    return;
  }
  cliPrintf("%-9s %8d.%d %5d.%02d %5d.%02d %5d %6d %6d %6d %6d\n", works[i].name,
            (int)(r->load_us / 1000), (int)(r->load_us / 100 % 10),
            (int)(r->avg_us / 1000), (int)(r->avg_us / 10 % 100),
            (int)(r->max_us / 1000), (int)(r->max_us / 10 % 100), (int)r->max_frame,
            (int)r->peak_kb, (int)(r->sram_peak / 1024), (int)(r->psram_peak / 1024), (int)r->spill);
  if (r->err[0])
    cliPrintf("%-9s   (%d frames, then %s)\n", "", r->done, r->err);
}

void cliCmd(cli_args_t *args)
{
  bool ret = false;


  if (args->argc >= 1 && args->isStr(0, "bench"))
  {
    int work = -1;

    if (is_busy)
    {
      cliPrintf("busy (m42 stop)\n");
      return;
    }
    req_sram_kb  = args->argc >= 2 ? args->getData(1) : sram_kb;
    if (req_sram_kb > sram_kb)
    {
      cliPrintf("sram_kb max %d\n", (int)sram_kb);
      return;
    }
    req_psram_kb = args->argc >= 3 ? args->getData(2) : M42_PSRAM_KB_DEF;
    if (args->argc >= 4 && (work = findWork(args->getStr(3))) < 0)
    {
      cliPrintf("no work: %s\n", args->getStr(3));
      return;
    }

    req_work    = work;
    is_play_req = false;
    is_abort    = false;
    is_busy     = true;
    osSemaphoreRelease(h_req);
    cliPrintf("m42 bench: clk %d MHz, pool sram %d KB + psram %d KB, spr pool %s, core %d\n",
              (int)(clock_get_hz(clk_sys) / 1000000), (int)req_sram_kb, (int)req_psram_kb,
#ifdef M42_SPR_PSRAM
              "PSRAM",
#else
              "SRAM",
#endif
              M42_CORE);
    while (is_busy)
    {
      if (cliAvailable() > 0) { cliRead(); is_abort = true; }
      delay(10);
    }

    cliPrintf("%-9s %10s %8s %8s %5s %6s %6s %6s %6s\n", "work", "load_ms", "avg_ms", "max_ms", "at", "heapKB", "sramKB", "psramKB", "spill");
    for (int i = 0; i < WORK_CNT; i++)
    {
      if (work < 0 || work == i)
        printWork(i);
    }
    if (work < 0 && !is_abort)
    {
      cliPrintf("snd_mix 533 samples: idle %d us, 8 notes %d us\n", (int)mix_us_idle, (int)mix_us_8);
      cliPrintf("C same as 'int' (4096 iters): %d us\n", (int)c_us);
      cliPrintf("draw (us): cls %d, cls gray %d, rect fill %d, gray %d, hline %d, diag %d, text %d, galmuri11 %d, spr 16x16 %d\n",
                (int)d_cls, (int)d_clsg, (int)d_rect, (int)d_rectg, (int)d_hl, (int)d_dl, (int)d_txt, (int)d_txt11, (int)d_spr);
      cliPrintf("poly (us x10): quad36 %d, quad150 %d, oct150 %d, wide150 %d, fx1 %d, fx36 %d, line24 %d\n",
                (int)d_pq36, (int)d_pq150, (int)d_po150, (int)d_pw150, (int)d_fx1, (int)d_fx36, (int)d_ln24);
    }
    cliPrintf("stack free %d B%s\n", (int)stack_free, is_abort ? ", aborted" : "");
    ret = true;
  }

  // CUBE 스테이지의 프레임마다 시간 (us) — studio 가 시뮬레이터 어림과 맞춰 본다
  if (args->argc == 2 && args->isStr(0, "frames"))
  {
    int w = findWork(args->getStr(1));
    int k = w >= 0 ? works[w].stage : 0;
    uint32_t *trace = k == 4 ? trace_us[0] : k == 5 ? trace_us[1] : k == 7 ? trace_us[2] : NULL;

    if (trace == NULL)
    {
      cliPrintf("frames cube4|cube5|cube7\n");
      return;
    }
    cliPrintf("frame,us,btn\n");
    for (int f = 0; f < res[w].done && f < M42_TRACE_MAX; f++)
      cliPrintf("%d,%d,0x%02X\n", f, (int)trace[f], works[w].btn(f, k));
    ret = true;
  }

  // 게임을 실제 버튼 · LCD 로 (51). 바로 돌아온다
  if (args->argc >= 2 && args->isStr(0, "run"))
  {
    int work = findWork(args->getStr(1));

    if (work < 0)
    {
      cliPrintf("no work: %s\n", args->getStr(1));
      return;
    }
    if (is_busy)
    {
      cliPrintf("busy (m42 stop)\n");
      return;
    }
    req_sram_kb  = sram_kb;
    req_psram_kb = M42_PSRAM_KB_DEF;
    req_work     = work;
    is_play_req  = true;
    is_abort     = false;
    inj_hold     = 0;
    inj_key      = 0;
    is_busy      = true;
    osSemaphoreRelease(h_req);
    cliPrintf("run %s (quit: SELECT+START %d ms, or m42 stop)\n", works[work].name, PLAY_QUIT_MS);
    return;
  }

  if (args->argc == 1 && args->isStr(0, "stop"))
  {
    uint32_t t0 = millis();

    is_abort = true;
    while (is_busy && millis() - t0 < 3000)
      delay(10);
    cliPrintf("stop %s\n", is_busy ? "timeout" : "OK");
    return;
  }

  // 버튼 넣기: 이름을 + 로 잇는다 (a+right). key = ms 동안, hold = 풀 때까지 (none)
  if (args->argc >= 2 && (args->isStr(0, "key") || args->isStr(0, "hold")))
  {
    uint32_t mask = 0;
    char     buf[48];
    char    *tok, *save;

    snprintf(buf, sizeof(buf), "%s", args->getStr(1));
    for (tok = strtok_r(buf, "+", &save); tok != NULL; tok = strtok_r(NULL, "+", &save))
    {
      int k;
      for (k = 0; k < M42_BTN_COUNT; k++)
      {
        if (strcmp(tok, m42_btn_names[k]) == 0)
          break;
      }
      if (k == M42_BTN_COUNT && strcmp(tok, "none") != 0)
      {
        cliPrintf("no button: %s (up down left right a b start select none)\n", tok);
        return;
      }
      if (k < M42_BTN_COUNT)
        mask |= 1 << k;
    }
    if (args->isStr(0, "hold"))
    {
      inj_hold = mask;
    }
    else
    {
      inj_key   = mask;
      inj_until = millis() + (args->argc >= 3 ? args->getData(2) : 100);
    }
    cliPrintf("%s 0x%02X\n", args->getStr(0), (int)mask);
    return;
  }

  if (args->argc == 1 && args->isStr(0, "stat"))
  {
    uint32_t ms = millis() - play.start_ms;

    cliPrintf("state  : %s\n", is_busy ? (is_play_req ? "run" : "bench") : "idle");
    if (play.work >= 0)
    {
      cliPrintf("game   : %s\n", works[play.work].name);
      uint32_t fps10 = ms ? (uint32_t)((uint64_t)play.frames * 10000 / ms) : 0;
      cliPrintf("frames : %d, %d.%d fps\n", (int)play.frames, (int)(fps10 / 10), (int)(fps10 % 10));
      cliPrintf("frame  : avg %d us, max %d us, late %d\n",
                play.frames ? (int)(play.sum_us / play.frames) : 0, (int)play.max_us, (int)play.late);
      cliPrintf("heap   : %d KB (sram %d, psram %d)\n", (int)(m42_vm_heap_used() / 1024),
                (int)(mpoolGetSramUsed(&pool) / 1024), (int)(mpoolGetPsramUsed(&pool) / 1024));
      cliPrintf("input  : hold 0x%02X\n", (int)inj_hold);
      if (play.err[0])
        cliPrintf("error  : %s\n", play.err);
    }
    return;
  }

  // 시험: 게임이 부르는 collectgarbage("incremental", …) 를 이 값으로 (off 면 원래대로)
  if (args->argc >= 2 && args->isStr(0, "gc"))
  {
    if (args->isStr(1, "off"))
      gc_prefix[0] = 0;
    else if (args->argc == 4)
      snprintf(gc_prefix, sizeof(gc_prefix),
               "local cg = collectgarbage; collectgarbage = function(o, ...) if o == \"incremental\" then "
               "return cg(\"%s\", %d, %d) end return cg(o, ...) end ",
               args->getStr(1), (int)args->getData(2), (int)args->getData(3));
    cliPrintf("gc prefix : %s\n", gc_prefix[0] ? gc_prefix : "(off)");
    return;
  }

  if (args->argc == 1 && args->isStr(0, "info"))
  {
    cliPrintf("runtime   : %s\n", M42_RUNTIME_REV);
    cliPrintf("api       : %d, fps %d, snd %d Hz\n", M42_API_VERSION, M42_FPS_DEFAULT, M42_SND_RATE);
#ifdef M42_SPR_PSRAM
    cliPrintf("spr pool  : %d KB PSRAM\n", M42_SPR_POOL_BYTES / 1024);
#else
    cliPrintf("spr pool  : %d KB SRAM\n", M42_SPR_POOL_BYTES / 1024);
#endif
    extern char __HeapLimit;
    struct mallinfo mi = mallinfo();
    cliPrintf("sram heap : %d KB (Lua heap SRAM part, kept from boot)\n", (int)sram_kb);
    cliPrintf("sram free : %d KB (malloc)\n", (int)(((uint32_t)&__HeapLimit - (uint32_t)sbrk(0) + mi.fordblks) / 1024));
    cliPrintf("works     :");
    for (int i = 0; i < WORK_CNT; i++)
      cliPrintf(" %s", works[i].name);
    cliPrintf("\n");
    ret = true;
  }

  if (ret == false)
  {
    cliPrintf("m42 info\n");
    cliPrintf("m42 bench [sram_kb] [psram_kb] [work]\n");
    cliPrintf("m42 frames cube4|cube5|cube7\n");
    cliPrintf("m42 gc incremental|generational a b | off\n");
    cliPrintf("m42 run game | stop | stat\n");
    cliPrintf("m42 key a+right [ms] | hold left|none\n");
  }
}
#endif
