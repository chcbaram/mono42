#include "module.h"
#include "m42_host.h"
#include "ui/app/game/game.h"
#include "mem.h"
#include "service/input/input.h"
#include "ui/gfx/gfx.h"
#include "ui/app/info/info.h"
#include "ui/launcher/launcher.h"
#include "service/vibrator/vibrator.h"
#include "service/asset/asset.h"
#include "hardware/clocks.h"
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
 *   표지              놀 때 게임을 화면 없이 COVER_FRAMES 돌려 찍고 반으로 줄인다 (game.h)
 *   m42 bench         m42_bench.c 가 이 스레드에서 잰다
 *
 * 런타임은 전역 상태 하나라 m42_* 는 모두 이 스레드에서만 부른다. 예외는 m42_vm_interrupt 하나:
 * 한 프레임이 M42_LIMIT_MS 를 넘으면 코어 1 의 알람이 부른다 (알람은 프레임 직전에 켜고 직후에 끈다).
 * Lua 힙은 일마다 새 mpool (SRAM 몫 → PSRAM 몫) 을 만들고 끝나면 통째로 돌려준다.
 */


#define PAUSE_ITEM_CNT    3
#define COVER_FRAMES      30                  // 표지를 찍는 프레임 (약 1.1 초 — 제목 화면이 자리 잡는다)

#define A(n) extern const char a_##n[], a_##n##_end[];
A(cube) A(cube_st) A(cube_art) A(cube_bat) A(cube_cov) A(blocks) A(bricks) A(bugtap) A(tiltball) A(timer) A(piano)
#define F(name, sym) {name, a_##sym, a_##sym##_end}

static const char *const font_names[] = {"galmuri9", "galmuri11", "galmuri11b", "neodgm"};

// 펌웨어에 박은 게임. 이름 · 버전 · 제작자는 각 cart.json 에서 옮겨 적었다 (53 에서 SD 의 cart.json 을 읽는다)
static const m42_file_t f_blocks[]   = {F("main.lua", blocks), {NULL}};
static const m42_file_t f_bricks[]   = {F("main.lua", bricks), {NULL}};
static const m42_file_t f_bugtap[]   = {F("main.lua", bugtap), {NULL}};
static const m42_file_t f_tiltball[] = {F("main.lua", tiltball), {NULL}};
static const m42_file_t f_cube[]     = {F("main.lua", cube), F("stages.lua", cube_st), F("art.lua", cube_art),
                                        F("art_battery.lua", cube_bat), F("cover.pbm", cube_cov), {NULL}};
static const m42_file_t f_timer[]    = {F("main.lua", timer), {NULL}};
static const m42_file_t f_piano[]    = {F("main.lua", piano), {NULL}};

static const m42_cart_t carts[] = {
  {"blocks",   "블록 쌓기", "0.1.0", "BARAM", f_blocks},
  {"bricks",   "벽돌 깨기", "0.1.0", "BARAM", f_bricks},
  {"bugtap",   "버그 잡기", "0.1.0", "BARAM", f_bugtap},
  {"cube",     "CUBE",      "0.1.0", "BARAM", f_cube},
  {"tiltball", "공 굴리기", "0.1.0", "BARAM", f_tiltball},
  {"timer",    "타이머",    "0.1.0", "BARAM", f_timer},
  {"piano",    "피아노",    "0.1.0", "BARAM", f_piano},
};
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
  uint32_t start_ms;
  uint32_t end_ms;                            // 끝난 때 (0 = 도는 중)
  uint32_t frames;
  uint64_t sum_us;
  uint32_t max_us;
  uint32_t late;                              // 앞 화면에서 40 ms 넘게 걸린 프레임 (TE 하나를 놓쳤다)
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
volatile bool           m42_is_abort = false;

static osSemaphoreId_t  h_req       = NULL;
static volatile req_t   req         = REQ_NONE;
static volatile bool    is_busy     = false;    // 요청부터 끝날 때까지
static int              req_cart    = -1;
static void            *p_sram_buf  = NULL;     // Lua 힙 SRAM 몫 (관리 구조 포함)
static const m42_cart_t *cur_cart   = NULL;
static play_t           play        = {.cart = -1};
static uint32_t         stack_free  = 0;
static uint8_t         *p_pause_fb  = NULL;     // 일시정지 화면 (PSRAM)

static volatile uint8_t cover_state[CART_CNT];
static uint8_t         *p_cover[CART_CNT];      // PSRAM, GAME_COVER_STRIDE x GAME_COVER_H
static uint32_t         cover_ms[CART_CNT];     // 만드는 데 걸린 시간
static bool             cover_pbm[CART_CNT];    // 카트의 cover.pbm 을 썼다 (아니면 찍은 것)




bool m42GameModuleInit(void)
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
  return mpoolRealloc(&m42_pool, ptr, size);
}

void m42PoolFree(void *ptr)
{
  mpoolFree(&m42_pool, ptr);
}

// require 가 읽는 파일: 지금 카트의 files 에서
static const char *reader(void *ctx, const char *path, size_t *len)
{
  (void)ctx;
  if (cur_cart == NULL)
    return NULL;
  for (const m42_file_t *f = cur_cart->files; f->name != NULL; f++)
  {
    if (strcmp(path, f->name) == 0)
    {
      *len = (size_t)(f->end - f->src);
      return f->src;
    }
  }
  return NULL;
}

static int64_t onLimit(alarm_id_t id, void *ud)
{
  (void)id; (void)ud;
  m42_vm_interrupt();
  return 0;
}

// ── m42_host.h ──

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
  cur_cart = m42CartGet(i);
}

bool m42PoolOpen(uint32_t sram_kb, uint32_t psram_kb)
{
  return mpoolCreateWith(&m42_pool, p_sram_buf, sram_kb * 1024, psram_kb * 1024);
}

void m42PoolClose(void)
{
  mpoolDestroy(&m42_pool);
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

  char line[M42_LOG_LINE_MAX];
  while (m42_log_pop(line, sizeof(line)) >= 0) {}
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
  return CART_CNT;
}

const game_info_t *gameGetInfo(int i)
{
  return (i >= 0 && i < CART_CNT) ? (const game_info_t *)&carts[i] : NULL;   // 앞 네 칸이 game_info_t 와 같다
}

int gameFind(const char *id)
{
  return m42CartFind(id);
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
  if (i < 0 || i >= CART_CNT || is_busy)
    return false;
  req_cart = i;
  return request(REQ_PLAY);
}

bool gameIsRunning(void)
{
  return is_busy && req == REQ_PLAY;
}

void gameStop(void)
{
  uint32_t t0 = millis();

  m42_is_abort = true;
  while (is_busy && millis() - t0 < 3000)
    delay(10);
}

const uint8_t *gameGetCover(int i)
{
  if (i < 0 || i >= CART_CNT || cover_state[i] != COVER_OK)
    return NULL;
  return p_cover[i];
}

void gameCoverRequest(int i)
{
  for (int k = 0; k < CART_CNT; k++)
  {
    if ((i < 0 || i == k) && cover_state[k] != COVER_OK)
      cover_state[k] = COVER_WANT;
  }
  osSemaphoreRelease(h_req);                    // 놀고 있으면 깨운다 (req 는 NONE)
}

_Static_assert(offsetof(m42_cart_t, version) == offsetof(game_info_t, version), "m42_cart_t head must match game_info_t");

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

static bool playOpen(int i)
{
  const m42_cart_t *c = &carts[i];

  play.is_error = false;
  if (!m42PoolOpen(m42_sram_kb, M42_PSRAM_KB_DEF))
  {
    snprintf(play.err, sizeof(play.err), "pool %d KB + %d KB", (int)m42_sram_kb, M42_PSRAM_KB_DEF);
    play.is_error = true;
    return false;
  }
  m42UseCart(i);
  hostOpen();
  if (m42Load(c->files[0].src, (size_t)(c->files[0].end - c->files[0].src), c->id))
  {
    snprintf(play.err, sizeof(play.err), "load: %s", m42_vm_error());
    play.is_error = true;
    playShowError();
  }
  return true;
}

static void playClose(void)
{
  m42_vm_close();
  m42PoolClose();
}

// 일시정지 화면: 게임 화면을 흐리게 깔고 가운데에 메뉴
static void pauseDraw(int sel)
{
  static const char *const items[PAUSE_ITEM_CNT] = {"계속하기", "다시 시작", "나가기"};
  const int w = 168, ih = 24, h = 40 + PAUSE_ITEM_CNT * ih + 8;
  const int x = (GFX_W - w) / 2, y = (GFX_H - h) / 2;
  uint8_t  *fb = p_pause_fb;

  memcpy(fb, m42_fb(), GFX_FB_SIZE);
  gfxDither(fb, 0, 0, GFX_W, GFX_H);
  gfxFill(fb, x + 4, y + 4, w, h, GFX_BLACK);                     // 그림자
  gfxFill(fb, x, y, w, h, GFX_WHITE);
  gfxRect(fb, x, y, w, h, 2, GFX_BLACK);
  gfxText(fb, x + 12, y + 8, GFX_FONT_TEXT, GFX_BLACK, "일시 정지");
  gfxFill(fb, x + 8, y + 30, w - 16, 1, GFX_BLACK);
  for (int k = 0; k < PAUSE_ITEM_CNT; k++)
  {
    int yy = y + 36 + k * ih;
    if (k == sel)
    {
      gfxRoundFill(fb, x + 6, yy, w - 12, ih - 2, GFX_BLACK);
      gfxText(fb, x + 16, yy + 4, GFX_FONT_TEXT, GFX_WHITE, items[k]);
    }
    else
    {
      gfxText(fb, x + 16, yy + 4, GFX_FONT_TEXT, GFX_BLACK, items[k]);
    }
  }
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

#define SND_TARGET_MS_DEF 80                  // 쌓아 둘 소리. 늦은 프레임 (CUBE 최대 56 ms) + TE 기다림을 덮는다
#define SND_CHUNK         64                  // 한 번에 만드는 표본 (16 kHz 에서 4 ms)
#define CLOCK_SYNC_MS     60000               // 이만큼마다 RTC 시각을 다시 넣는다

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
static void hostInput(void)
{
  touch_info_t ti;
  imu_raw_t    raw;

  if (touchGetInfo(&ti))                             // 실패하면 앞 값 그대로 (34: 실패 = 뗌 으로 보면 깜빡인다)
  {
    bool down = ti.count > 0;
    if (down)
    {
      host.touch_x = ti.point[0].x;
      host.touch_y = ti.point[0].y;
      if (!host.touch_down)
        host.touch_cnt++;
    }
    host.touch_down = down;
  }
  m42_touch_set(host.touch_down, host.touch_x, host.touch_y);

  host.tilt_ok = imuRead(&raw);
  if (host.tilt_ok)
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

static void runPlay(int i)
{
  const uint32_t combo = (1 << BTN_SELECT) | (1 << BTN_START);
  uint32_t       pre_mask = 0xFFFFFFFF;           // 처음에는 모두 눌린 것으로: 런처에서 누른 A 가 게임에 새지 않게
  uint32_t       ignore   = 0;                    // 뗄 때까지 게임에 넘기지 않는 버튼 (일시정지에서 돌아온 직후)
  uint32_t       pre_us;
  int            sel = 0;

  memset(&play, 0, sizeof(play));
  play.cart = i;
  if (p_pause_fb == NULL)
    p_pause_fb = memMalloc(GFX_FB_SIZE);

  launcherSetEnable(false);                        // 화면은 한 곳만 쓴다
  infoSetEnable(false);
  if (!playOpen(i))
    goto out;

  play.start_ms = millis();
  pre_us        = micros();
  while (!m42_is_abort)
  {
    uint32_t mask    = inputGet();
    uint32_t pressed = mask & ~pre_mask;

    pre_mask = mask;

    // SELECT+START: 둘 다 눌린 순간 일시정지 (메뉴에서는 닫기)
    if ((mask & combo) == combo && (pressed & combo) && p_pause_fb != NULL)
    {
      play.is_paused = !play.is_paused;
      sel            = 0;
      hostQuiet();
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
        playClose();
        play.is_paused = false;
        play.frames = 0; play.sum_us = 0; play.max_us = 0; play.late = 0; play.err[0] = 0;
        ignore         = mask;
        if (!playOpen(i))
          goto out;
        play.start_ms = millis();
      }
      else if (act == 2)
      {
        break;
      }
      else
      {
        pauseDraw(sel);
        st7305Write(p_pause_fb);
        pre_us = micros();
        continue;
      }
    }

    if (!play.is_error)
    {
      uint32_t us;
      int      e;

      ignore &= mask;                                // 뗀 버튼은 다시 넘긴다
      m42_btn_set((uint8_t)(mask & ~ignore));
      hostInput();
      e = m42Frame(&us);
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
        hostVibe();
        hostSound();
      }
    }

    st7305Write(m42_fb());                            // TE 를 기다려 보낸다 — 이것이 프레임 박자

    uint32_t now = micros();
    if (!play.is_error && now - pre_us > 40000)
      play.late++;
    pre_us = now;
  }
  playClose();

out:
  hostQuiet();
  play.end_ms    = millis();
  play.is_paused = false;
  st7305WaitDone(100);
  launcherSetEnable(true);
}

// ── 표지 ──

static bool coverWanted(void)
{
  for (int k = 0; k < CART_CNT; k++)
  {
    if (cover_state[k] == COVER_WANT)
      return true;
  }
  return false;
}

// PBM 머리의 숫자 하나. 빈칸 · 줄바꿈 · '#' 주석은 건너뛴다 (PBM 규칙)
static int pbmNumber(const char **pp, const char *end)
{
  const char *p = *pp;
  int         v = -1;

  while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == '#'))
  {
    if (*p == '#')
      while (p < end && *p != '\n') p++;
    else
      p++;
  }
  while (p < end && *p >= '0' && *p <= '9' && v < 100000)
    v = (v < 0 ? 0 : v * 10) + (*p++ - '0');
  *pp = p;
  return v;
}

// 카트 표지 cover.pbm (PBM P4, 200 × 150, 1 = 검정, MSB 왼쪽 — 기기 형식 그대로) 를 dst 에.
// 크기가 다르거나 모자라면 false — 찍어서 만든다 (00-context 2026-12-18). 53 에서 SD 카트도 이것을 쓴다
static bool coverFromPbm(uint8_t *dst, const char *src, const char *end)
{
  const char *p = src;
  size_t      size = GAME_COVER_STRIDE * GAME_COVER_H;

  if (end - p < 2 || p[0] != 'P' || p[1] != '4')
    return false;
  p += 2;
  if (pbmNumber(&p, end) != GAME_COVER_W || pbmNumber(&p, end) != GAME_COVER_H)
    return false;
  if (p >= end)
    return false;
  p++;                                               // 머리 끝의 빈칸 하나
  if ((size_t)(end - p) < size)
    return false;
  memcpy(dst, p, size);                              // 200 / 8 = 25 B 라 줄 끝 채움이 없다
  return true;
}

static const m42_file_t *cartFile(const m42_cart_t *c, const char *name)
{
  for (const m42_file_t *f = c->files; f->name != NULL; f++)
  {
    if (strcmp(f->name, name) == 0)
      return f;
  }
  return NULL;
}

// 하나 만든다. 요청 (게임 실행 · 측정) 이 오면 그만두고 WANT 로 남긴다
static void coverMakeOne(void)
{
  int               i;
  const m42_cart_t *c;
  uint32_t          t0 = millis();
  bool              ok = false;

  for (i = 0; i < CART_CNT && cover_state[i] != COVER_WANT; i++) {}
  if (i == CART_CNT)
    return;
  c = &carts[i];

  if (p_cover[i] == NULL && (p_cover[i] = memMalloc(GAME_COVER_STRIDE * GAME_COVER_H)) == NULL)
  {
    cover_state[i] = COVER_FAIL;
    return;
  }

  const m42_file_t *pbm = cartFile(c, "cover.pbm");
  cover_pbm[i] = pbm != NULL && coverFromPbm(p_cover[i], pbm->src, pbm->end);
  if (cover_pbm[i])
  {
    cover_ms[i] = millis() - t0;
    __dmb();
    cover_state[i] = COVER_OK;
    return;
  }
  if (pbm != NULL)
    logPrintf("[W_] m42 cover %s: cover.pbm is not P4 %dx%d, taking one\n", c->id, GAME_COVER_W, GAME_COVER_H);

  if (!m42PoolOpen(m42_sram_kb, M42_PSRAM_KB_DEF))
  {
    cover_state[i] = COVER_FAIL;
    return;
  }
  m42UseCart(i);
  if (m42Load(c->files[0].src, (size_t)(c->files[0].end - c->files[0].src), c->id) == 0)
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
  cover_ms[i] = millis() - t0;
  __dmb();
  cover_state[i] = ok ? COVER_OK : COVER_FAIL;
  if (!ok)
    logPrintf("[E_] m42 cover %s\n", c->id);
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
  int32_t         free_kb = (int32_t)(((uint32_t)&__HeapLimit - (uint32_t)sbrk(0) + mi.fordblks) / 1024);

  m42_sram_kb = (uint32_t)constrain(free_kb - M42_SRAM_MARGIN_KB, 0, M42_SRAM_KB_MAX) & ~7u;
  for (; m42_sram_kb > 0; m42_sram_kb -= 8)
  {
    if ((p_sram_buf = malloc(mpoolSramBufSize(m42_sram_kb * 1024))) != NULL)
      break;
  }
  logPrintf("[%s] m42 sram heap %d KB\n", p_sram_buf ? "OK" : "E_", (int)m42_sram_kb);

  m42_vm_set_reader(reader, NULL);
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
      runPlay(req_cart);
    }
    else if (req == REQ_BENCH)
    {
      m42BenchRun();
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
  if (args->argc >= 2 && args->isStr(0, "run"))
  {
    int i = gameFind(args->getStr(1));

    if (i < 0)
    {
      cliPrintf("no game: %s (m42 list)\n", args->getStr(1));
      return;
    }
    inputHold(0);
    if (!gameRun(i))
    {
      cliPrintf("busy (m42 stop)\n");
      return;
    }
    cliPrintf("run %s (menu: SELECT+START, or m42 stop)\n", carts[i].id);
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
    cliPrintf("%-9s %-8s %-6s %s\n", "id", "version", "cover", "title");
    for (int i = 0; i < CART_CNT; i++)
    {
      static const char *const st[] = {"-", "wait", "OK", "FAIL"};
      cliPrintf("%-9s %-8s %-4s %4d ms  %s\n", carts[i].id, carts[i].version, (cover_state[i] == COVER_OK && cover_pbm[i]) ? "pbm" : st[cover_state[i]],
                (int)cover_ms[i], carts[i].title);
    }
    return;
  }

  if (args->argc >= 1 && args->isStr(0, "cover"))
  {
    int i = args->argc >= 2 ? gameFind(args->getStr(1)) : -1;

    for (int k = 0; k < CART_CNT; k++)
    {
      if (i < 0 || i == k)
        cover_state[k] = COVER_NONE;
    }
    gameCoverRequest(i);
    cliPrintf("cover %s: requested\n", i < 0 ? "all" : carts[i].id);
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

  if (args->argc == 1 && args->isStr(0, "stat"))
  {
    uint32_t ms = (play.end_ms ? play.end_ms : millis()) - play.start_ms;

    cliPrintf("state  : %s\n", !is_busy ? "idle" : req == REQ_PLAY ? (play.is_paused ? "pause" : "run") : "bench");
    if (play.cart >= 0)
    {
      cliPrintf("game   : %s\n", carts[play.cart].id);
      uint32_t fps10 = ms ? (uint32_t)((uint64_t)play.frames * 10000 / ms) : 0;
      cliPrintf("frames : %d, %d.%d fps\n", (int)play.frames, (int)(fps10 / 10), (int)(fps10 % 10));
      cliPrintf("frame  : avg %d us, max %d us, late %d\n",
                play.frames ? (int)(play.sum_us / play.frames) : 0, (int)play.max_us, (int)play.late);
      cliPrintf("heap   : %d KB (sram %d, psram %d)\n", (int)(m42_vm_heap_used() / 1024),
                (int)(mpoolGetSramUsed(&m42_pool) / 1024), (int)(mpoolGetPsramUsed(&m42_pool) / 1024));
      cliPrintf("input  : hold 0x%02X, touch %s %d,%d (%d), tilt %s %d %d %d mg\n", (int)inputGetHold(),
                host.touch_down ? "down" : "up", host.touch_x, host.touch_y, (int)host.touch_cnt,
                host.tilt_ok ? "OK" : "FAIL", host.tilt[0], host.tilt[1], host.tilt[2]);
      cliPrintf("sound  : made %d ms, target %d ms, min left %d ms, empty %d, mix avg %d us max %d us\n",
                (int)(host.snd_made * 1000ULL / i2sGetSampleRate()), (int)host.snd_target_ms,
                host.snd_min_ms == UINT32_MAX ? -1 : (int)host.snd_min_ms, (int)host.snd_under,
                play.frames ? (int)(host.snd_us_sum / play.frames) : 0, (int)host.snd_us_max);
      cliPrintf("vibe   : %d now, %d changes\n", (int)host.vibe, (int)host.vibe_cnt);
      cliPrintf("clock  : %s\n", host.clock_ok ? "RTC" : "not set (date() = nil)");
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
    cliPrintf("sram heap : %d KB (Lua heap SRAM part, kept from boot)\n", (int)m42_sram_kb);
    cliPrintf("sram free : %d KB (malloc)\n", (int)(((uint32_t)&__HeapLimit - (uint32_t)sbrk(0) + mi.fordblks) / 1024));
    cliPrintf("rtos heap : %d KB free, min %d KB (of %d KB)\n", (int)(xPortGetFreeHeapSize() / 1024),
              (int)(xPortGetMinimumEverFreeHeapSize() / 1024), (int)(configTOTAL_HEAP_SIZE / 1024));
    cliPrintf("fonts     : galmuri9 galmuri11 galmuri11b neodgm\n");
    return;
  }

  cliPrintf("m42 info | list\n");
  cliPrintf("m42 run id | stop | stat\n");
  cliPrintf("m42 cover [id]           : make covers again\n");
  cliPrintf("m42 pin [on|off]         : other threads on core 0 (default on)\n");
  cliPrintf("m42 snd [target_ms]      : game sound buffered (20~120, default %d)\n", SND_TARGET_MS_DEF);
  m42BenchHelp();
  m42ProfHelp();
  cliPrintf("(buttons: key a+right [ms] | hold left|none)\n");
}
#endif
