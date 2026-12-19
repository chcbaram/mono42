#include "m42_host.h"
#include "mem.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "hardware/clocks.h"
#include "hardware/structs/xip_ctrl.h"


/*
 * m42_bench — Lua 런타임을 기기에서 돌려 프레임 시간을 잰다 (50)
 *
 * studio tools/pico-bench/main.c (Pico 2, 150 MHz, PSRAM 없음) 와 같은 측정 · 같은 흉내 입력이라
 * studio docs/12-device-speed.md 의 값과 바로 비교한다. CUBE 는 스테이지 4 · 5 · 7 을 메뉴 입력으로 골라 잰다
 * (studio 가 준 입력 — 시뮬레이터에서 같은 입력으로 프레임마다 맞춰 본다).
 *
 *   CLI `m42 bench` → 게임 스레드 (m42_game.c, 코어 1) 가 m42BenchRun() 으로 잰다 → CLI 가 결과를 찍는다
 * 게임 실행 · 일시정지 · 표지는 m42_game.c (52 에서 나눔).
 */


#define M42_TRACE_MAX     600                 // 프레임마다 시간을 남기는 일 (CUBE) 의 최대 프레임

#define A(n) extern const char a_##n[], a_##n##_end[];
A(lua) A(int) A(tab) A(flt) A(loop) A(draw) A(iso) A(isorot)

typedef uint8_t (*btn_fn_t)(int f, int stage);

typedef struct
{
  const char *name;
  const char *src;
  const char *end;
  int         frames;
  btn_fn_t    btn;
  int         stage;                          // CUBE 스테이지 (0 = 고르지 않음)
  const char *cart;                           // 내장 게임 id — src 대신 카트의 진입점 (mkgames.py 표). NULL = src
} work_t;

typedef struct
{
  int      ok;
  int      done;
  uint32_t load_us, avg_us, max_us, max_frame, peak_kb;
  uint32_t sram_peak, psram_peak, spill, move;
  uint32_t xip_acc, xip_hit;                   // 프레임 구간의 XIP 캐시 접근 · 적중 (두 코어 · DMA 모두)
  char     err[96];
} res_t;


void m42_poly_fx(const int32_t *xy, int n, int c);   // 런타임 안쪽 (m42_internal.h) — 정수 poly

static uint8_t btnFake(int f, int stage);
static uint8_t btnCube(int f, int stage);
static uint8_t btnScroll(int f, int stage);
static int     scrollFrom(int stage);


static const work_t works[] = {
  {"lua",      a_lua,      a_lua_end,      120, btnFake, 0},
  {"int",      a_int,      a_int_end,      60,  btnFake, 0},
  {"tab",      a_tab,      a_tab_end,      60,  btnFake, 0},
  {"flt",      a_flt,      a_flt_end,      60,  btnFake, 0},
  {"loop",     a_loop,     a_loop_end,     1,   btnFake, 0},
  {"cube",     NULL, NULL,     300, btnFake, 0, "cube"},
  {"draw",     a_draw,     a_draw_end,     60,  btnFake, 0},
  {"iso",      a_iso,      a_iso_end,      60,  btnFake, 0},
  {"isorot",   a_isorot,   a_isorot_end,   60,  btnFake, 0},
  {"blocks",   NULL, NULL,   600, btnFake, 0, "blocks"},
  {"bricks",   NULL, NULL,   600, btnFake, 0, "bricks"},
  {"bugtap",   NULL, NULL,   600, btnFake, 0, "bugtap"},
  {"tiltball", NULL, NULL, 600, btnFake, 0, "tiltball"},
  {"cube4",    NULL, NULL,     440, btnCube, 4, "cube"},
  {"cube5",    NULL, NULL,     440, btnCube, 5, "cube"},
  {"cube7",    NULL, NULL,     440, btnCube, 7, "cube"},
  {"scroll5",  NULL, NULL,     316, btnScroll, 5, "cube"},     // 55: 배경이 스크롤되는 스테이지 (studio 입력)
  {"scroll6",  NULL, NULL,     318, btnScroll, 6, "cube"},
  {"scroll7",  NULL, NULL,     320, btnScroll, 7, "cube"},
};
#define WORK_CNT  (int)(sizeof(works) / sizeof(works[0]))

static int              req_work     = -1;     // -1 = 모두
static uint32_t         req_sram_kb  = 0;
static uint32_t         req_psram_kb = M42_PSRAM_KB_DEF;
static char             gc_prefix[160] = "";      // 시험용: 소스 앞에 붙이는 한 줄 (m42 gc)

// 측정 결과는 PSRAM (PSRAM_BSS) — SRAM 을 Lua 힙에 (55)
static res_t            res[WORK_CNT] PSRAM_BSS;
static uint32_t         trace_us[3][M42_TRACE_MAX] PSRAM_BSS;   // cube4 · cube5 · cube7 프레임마다
static uint32_t         mix_us_idle, mix_us_8, c_us;
static uint32_t         d_cls, d_clsg, d_rect, d_rectg, d_hl, d_dl, d_txt, d_txt11, d_spr;
static uint32_t         d_pq36, d_pq150, d_po150, d_pw150, d_fx1, d_fx36, d_ln24;
static int16_t          snd_buf[600] PSRAM_BSS;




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

// 배경이 스크롤되는 구간 (studio 2026-12-18): 고르기 입력은 btnCube 와 같고, A 뒤 80 프레임부터 UP 120 프레임 → RIGHT 100 프레임.
// 시간은 스크롤 구간만 센다 (scrollFrom)
static int scrollFrom(int stage)
{
  return (3 + (stage - 1)) * 2 + 80;
}

uint8_t btnScroll(int f, int stage)
{
  int key_cnt = 3 + (stage - 1) + 1;
  int from    = scrollFrom(stage);

  if (f < key_cnt * 2)
    return btnCube(f, stage);
  if (f < from)        return 0;
  if (f < from + 120)  return 1 << M42_BTN_UP;
  return 1 << M42_BTN_RIGHT;
}

static void runOne(int i)
{
  const work_t *w     = &works[i];
  res_t        *r     = &res[i];
  uint32_t     *trace = w->stage == 4 ? trace_us[0] : w->stage == 5 ? trace_us[1] : w->stage == 7 ? trace_us[2] : NULL;
  uint64_t      sum_us = 0;
  uint32_t      n_sum  = 0;
  uint32_t      t0;
  int           e;

  memset(r, 0, sizeof(*r));

  // 게임은 내장 카트 표에서 (cart.json 의 builtin 이 false 면 없다). 측정 lua 는 require 를 CUBE 파일로
  const char *src0 = w->src;
  const char *end0 = w->end;
  int         ci   = m42CartFind(w->cart != NULL ? w->cart : "cube");
  if (w->cart != NULL)
  {
    if (ci < 0)
    {
      snprintf(r->err, sizeof(r->err), "%s is not builtin", w->cart);
      return;
    }
    src0 = m42CartGet(ci)->files[0].src;
    end0 = m42CartGet(ci)->files[0].end;
  }
  m42UseCart(ci);
  if (!m42PoolOpen(req_sram_kb, req_psram_kb))
  {
    snprintf(r->err, sizeof(r->err), "pool %d KB + %d KB", (int)req_sram_kb, (int)req_psram_kb);
    return;
  }

  // m42 gc: 게임의 collectgarbage("incremental", …) 를 다른 GC 설정으로 바꿔 본다 (studio 요청 실험)
  const char *src = src0;
  size_t      len = (size_t)(end0 - src0);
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
    memcpy(p_src + pre, src0, len);
    src = p_src;
    len += pre;
  }

  t0 = micros();
  e  = m42Load(src, len, w->name);
  memFree(p_src);                              // 불러온 뒤에는 쓰지 않는다
  if (e)
  {
    snprintf(r->err, sizeof(r->err), "load: %s", m42_vm_error());
    goto out;
  }
  r->load_us = micros() - t0;

  xip_ctrl_hw->ctr_acc = 0;                    // 쓰면 지워진다 (WC)
  xip_ctrl_hw->ctr_hit = 0;
  for (int f = 0; f < w->frames && !m42_is_abort; f++)
  {
    uint32_t us;

    m42_btn_set(w->btn(f, w->stage));
    if (w->stage == 0)
    {
      m42_touch_set((f / 20) % 2, (f * 7) % 400, (f * 13) % 300);
      m42_tilt_set(((f / 30) % 3 - 1) * 300, ((f / 45) % 3 - 1) * 300, 950);
    }
    e = m42Frame(&us);
    if (trace != NULL && f < M42_TRACE_MAX)
      trace[f] = us;
    if (e)
    {
      snprintf(r->err, sizeof(r->err), "frame %d after %d ms: %s", f, (int)(us / 1000), m42_vm_error());
      break;
    }
    r->done = f + 1;
    if (w->btn == btnScroll && f < scrollFrom(w->stage))
      continue;                                  // 스크롤 구간만 센다
    sum_us += us;
    n_sum++;
    if (us > r->max_us) { r->max_us = us; r->max_frame = f; }
  }
  r->xip_acc = xip_ctrl_hw->ctr_acc;
  r->xip_hit = xip_ctrl_hw->ctr_hit;
  if (n_sum > 0)
  {
    r->avg_us  = (uint32_t)(sum_us / n_sum);
    r->peak_kb = (uint32_t)(m42_vm_heap_peak() / 1024);
    r->ok      = 1;
  }

out:
  m42_vm_close();
  r->sram_peak  = m42_pool.sram_peak;
  r->psram_peak = m42_pool.psram_peak;
  r->spill      = m42_pool.spill_cnt;
  r->move       = m42_pool.move_cnt;
  m42PoolClose();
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
static void benchC(void)
{
  volatile int32_t *cgrid = malloc(1024 * sizeof(int32_t));   // 잴 때만 SRAM 에 (55, SRAM 비우기)
  int32_t  s = 0;
  uint32_t a;

  if (cgrid == NULL)
  {
    c_us = 0;
    return;
  }
  for (int i = 0; i < 1024; i++) cgrid[i] = i % 7;
  a = micros();
  for (int k = 0; k < 100; k++)
    for (int r = 0; r < 4; r++)
      for (int y = 0; y < 32; y++)
        for (int x = 1; x <= 32; x++) s += cgrid[y * 32 + x - 1] * (x / 3);
  c_us     = (micros() - a) / 100;
  cgrid[0] = s;
  free((void *)cgrid);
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

// 게임 스레드가 부른다 (m42 bench 요청)
void m42BenchRun(void)
{
  for (int i = 0; i < WORK_CNT && !m42_is_abort; i++)
  {
    if (req_work < 0 || req_work == i)
      runOne(i);
  }
  if (req_work < 0 && !m42_is_abort)
  {
    benchMix();
    benchC();
    benchDraw();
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
  uint32_t miss = r->xip_acc - r->xip_hit;

  cliPrintf("%-9s %8d.%d %5d.%02d %5d.%02d %5d %6d %6d %6d %6d %5d.%02d %8d\n", works[i].name,
            (int)(r->load_us / 1000), (int)(r->load_us / 100 % 10),
            (int)(r->avg_us / 1000), (int)(r->avg_us / 10 % 100),
            (int)(r->max_us / 1000), (int)(r->max_us / 10 % 100), (int)r->max_frame,
            (int)r->peak_kb, (int)(r->sram_peak / 1024), (int)(r->psram_peak / 1024), (int)r->spill,
            (int)(r->xip_acc ? (uint64_t)r->xip_hit * 10000 / r->xip_acc / 100 : 0),
            (int)(r->xip_acc ? (uint64_t)r->xip_hit * 10000 / r->xip_acc % 100 : 0),
            (int)(r->done ? miss / r->done : 0));
  if (r->err[0])
    cliPrintf("%-9s   (%d frames, then %s)\n", "", r->done, r->err);
}

bool m42BenchCli(cli_args_t *args)
{
  if (args->argc >= 1 && args->isStr(0, "xip"))    // 지금 도는 것 (게임 없으면 코어 0 백그라운드) 의 XIP 캐시 miss
  {
    uint32_t ms = args->argc >= 2 ? (uint32_t)args->getData(1) : 1000;
    uint32_t acc, hit;

    if (ms < 10 || ms > 10000) ms = 1000;
    xip_ctrl_hw->ctr_acc = 0;
    xip_ctrl_hw->ctr_hit = 0;
    delay(ms);
    acc = xip_ctrl_hw->ctr_acc;
    hit = xip_ctrl_hw->ctr_hit;
    cliPrintf("xip %d ms: acc %u hit %u miss %u (%u per 17 ms)\n", (int)ms, (unsigned)acc, (unsigned)hit,
              (unsigned)(acc - hit), (unsigned)((uint64_t)(acc - hit) * 17 / ms));
    return true;
  }
  if (args->argc >= 1 && args->isStr(0, "bench"))
  {
    int work = -1;

    if (m42HostIsBusy())
    {
      cliPrintf("busy (m42 stop)\n");
      return true;
    }
    req_sram_kb  = args->argc >= 2 ? args->getData(1) : m42_sram_kb;
    if (req_sram_kb > m42_sram_kb)
    {
      cliPrintf("sram_kb max %d\n", (int)m42_sram_kb);
      return true;
    }
    req_psram_kb = args->argc >= 3 ? args->getData(2) : M42_PSRAM_KB_DEF;
    if (args->argc >= 4 && (work = findWork(args->getStr(3))) < 0)
    {
      cliPrintf("no work: %s\n", args->getStr(3));
      return true;
    }

    req_work = work;
    if (!m42HostRequestBench())
    {
      cliPrintf("busy (m42 stop)\n");
      return true;
    }
    cliPrintf("m42 bench: clk %d MHz, pool sram %d KB + psram %d KB, spr pool %s, core %d\n",
              (int)(clock_get_hz(clk_sys) / 1000000), (int)req_sram_kb, (int)req_psram_kb,
#ifdef M42_SPR_PSRAM
              "PSRAM",
#else
              "SRAM",
#endif
              M42_CORE);
    while (m42HostIsBusy())
    {
      if (cliAvailable() > 0) { cliRead(); m42_is_abort = true; }
      delay(10);
    }

    cliPrintf("%-9s %10s %8s %8s %5s %6s %6s %6s %6s %8s %8s\n", "work", "load_ms", "avg_ms", "max_ms", "at", "heapKB", "sramKB", "psramKB", "spill", "xipHit%", "miss/fr");
    for (int i = 0; i < WORK_CNT; i++)
    {
      if (work < 0 || work == i)
        printWork(i);
    }
    if (work < 0 && !m42_is_abort)
    {
      cliPrintf("snd_mix 533 samples: idle %d us, 8 notes %d us\n", (int)mix_us_idle, (int)mix_us_8);
      cliPrintf("C same as 'int' (4096 iters): %d us\n", (int)c_us);
      cliPrintf("draw (us): cls %d, cls gray %d, rect fill %d, gray %d, hline %d, diag %d, text %d, galmuri11 %d, spr 16x16 %d\n",
                (int)d_cls, (int)d_clsg, (int)d_rect, (int)d_rectg, (int)d_hl, (int)d_dl, (int)d_txt, (int)d_txt11, (int)d_spr);
      cliPrintf("poly (us x10): quad36 %d, quad150 %d, oct150 %d, wide150 %d, fx1 %d, fx36 %d, line24 %d\n",
                (int)d_pq36, (int)d_pq150, (int)d_po150, (int)d_pw150, (int)d_fx1, (int)d_fx36, (int)d_ln24);
    }
    if (m42_is_abort)
      cliPrintf("aborted\n");
    return true;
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
      return true;
    }
    cliPrintf("frame,us,btn\n");
    for (int f = 0; f < res[w].done && f < M42_TRACE_MAX; f++)
      cliPrintf("%d,%d,0x%02X\n", f, (int)trace[f], works[w].btn(f, k));
    return true;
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
    return true;
  }

  return false;
}

void m42BenchHelp(void)
{
  cliPrintf("m42 bench [sram_kb] [psram_kb] [work]\n");
  cliPrintf("m42 frames cube4|cube5|cube7\n");
  cliPrintf("m42 xip [ms] : XIP cache access/hit/miss over ms\n");
  cliPrintf("m42 gc incremental|generational a b | off\n");
}
#endif
