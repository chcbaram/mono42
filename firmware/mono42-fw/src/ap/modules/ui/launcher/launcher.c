#include "launcher.h"
#include "module.h"
#include "mem.h"
#include "ui/app/game/game.h"
#include "service/input/input.h"
#include "ui/gfx/gfx.h"
#include "ui/app/info/info.h"
#include "ui/logo/logo.h"
#include <stdio.h>
#include <string.h>
#include <math.h>


#ifdef _USE_HW_ST7305


/*
 * launcher — 첫 화면 (52)
 *
 *   카드 보기  가운데 큰 표지, 양옆 이웃 표지. ◀▶ 고르기, A 시작
 *   목록 보기  왼쪽 이름 목록 (맨 위 ↔ 맨 아래 이어짐), 오른쪽 표지 · 정보. ▲▼ 고르기, A 시작
 *   SELECT     두 보기를 바꾼다 (nvs 에 남긴다)
 *   START      메뉴 (설정 · 정보) — 게임이 많아도 버튼 한 번
 *   설정       볼륨 · 보기
 *   정보       info 화면 (31 ~ 36 의 보드 정보). B 로 돌아온다
 *
 * moduleUpdate (main 스레드, 코어 0) 에서 돈다. 바뀐 것이 있을 때만 그린다 (st7305Write 는 TE 를 기다린다).
 * 버튼은 input (실제 | CLI key · hold) — PC 에서도 조작한다. 방향키는 400 ms 뒤 120 ms 마다 되풀이.
 * 화면 버퍼는 PSRAM (SRAM 은 Lua 힙에 쓴다).
 */


#define BAR_H           20                    // 상태줄
#define HINT_Y          279                   // 안내줄 구분선
#define REPEAT_FIRST_MS 400
#define REPEAT_MS       120
#define VIEW_NVS_NAME   "ui_view"
#define VOLUME_SAVE_MS  3000                  // 볼륨은 조용해진 뒤 한 번만 저장 (33)

#define CARD_W          GAME_COVER_W
#define CARD_H          GAME_COVER_H
#define CARD_X          ((GFX_W - CARD_W) / 2)
#define CARD_Y          36
#define PEEK_W          80
#define PEEK_H          60

#define LIST_W          150
#define LIST_Y          26
#define LIST_ROW_H      22
#define LIST_ROWS       ((HINT_Y - LIST_Y - 2) / LIST_ROW_H)

typedef enum
{
  VIEW_CARD = 0,
  VIEW_LIST,
} view_t;

typedef enum
{
  PAGE_HOME = 0,
  PAGE_MENU,                                  // START 메뉴 (홈 위에 덮는다)
  PAGE_SETTINGS,
  PAGE_INFO,
} page_t;

enum { MENU_SETTINGS = 0, MENU_INFO, MENU_CNT };
enum { SET_VOLUME = 0, SET_VIEW, SET_CNT };


static bool launcherModuleInit(void);
static void launcherModuleUpdate(void const *arg);
#if CLI_USE(HW_ST7305)
static void cliCmd(cli_args_t *args);
#endif

MODULE_DEF(launcher)
{
  .name     = "launcher",
  .priority = MODULE_PRI_NORMAL,
  .init     = launcherModuleInit,
  .update   = launcherModuleUpdate,
};

static volatile bool is_enable  = true;
static volatile bool is_drawing = false;
static bool     is_dirty    = true;
static uint8_t *p_fb        = NULL;
static view_t   view        = VIEW_CARD;
static page_t   page        = PAGE_HOME;
static int      sel         = 0;              // 고른 게임
static int      list_top    = 0;              // 목록 보기 맨 윗줄
static int      menu_sel    = 0;
static int      set_sel     = 0;
static uint32_t pre_mask    = 0xFFFFFFFF;     // 처음 / 돌아온 직후: 눌려 있던 것은 엣지로 보지 않는다
static uint32_t rep_ms[BUTTON_PIN_MAX];       // 다음 되풀이 시각
static uint32_t cover_mask  = 0;              // 그릴 때 표지가 있던 게임
static char     status_str[32];               // 그릴 때 상태줄 (바뀌면 다시 그린다)
static bool     is_cover_req = false;
static bool     is_volume_dirty = false;
static uint32_t volume_ms   = 0;
static uint32_t draw_cnt    = 0;
static uint32_t draw_us     = 0;




bool launcherModuleInit(void)
{
  uint8_t v;

  if (nvsGet(VIEW_NVS_NAME, &v, sizeof(v)) && v <= VIEW_LIST)
    view = (view_t)v;
#if CLI_USE(HW_ST7305)
  cliAdd("launcher", cliCmd);
#endif
  return true;
}

void launcherSetEnable(bool enable)
{
  is_enable = enable;
  __dmb();
  while (!enable && is_drawing)
    delay(1);
  if (!enable)
    st7305WaitDone(100);
}

bool launcherGetEnable(void)
{
  return is_enable;
}

// ── 그리기 ──

// 표지를 줄여 그린다 (가까운 점)
static void blitScaled(int x, int y, int w, int h, const uint8_t *src)
{
  for (int j = 0; j < h; j++)
  {
    const uint8_t *row = &src[(j * GAME_COVER_H / h) * GAME_COVER_STRIDE];
    for (int i = 0; i < w; i++)
    {
      int sx = i * GAME_COVER_W / w;
      gfxPixel(p_fb, x + i, y + j, (row[sx >> 3] & (0x80 >> (sx & 7))) ? GFX_BLACK : GFX_WHITE);
    }
  }
}

// 표지가 아직 없으면: 빗금 위에 이름
static void drawNoCover(int x, int y, int w, int h, const char *title)
{
  int tw = gfxTextWidth(GFX_FONT_TEXT, title);

  gfxFill(p_fb, x, y, w, h, GFX_WHITE);
  gfxDither(p_fb, x, y, w, h);
  if (w < 120)
    return;
  gfxFill(p_fb, x + (w - tw) / 2 - 6, y + h / 2 - 11, tw + 12, 22, GFX_WHITE);
  gfxRect(p_fb, x + (w - tw) / 2 - 6, y + h / 2 - 11, tw + 12, 22, 1, GFX_BLACK);
  gfxText(p_fb, x + (w - tw) / 2, y + h / 2 - 8, GFX_FONT_TEXT, GFX_BLACK, title);
}

static void drawCover(int i, int x, int y, int w, int h)
{
  const uint8_t *cover = gameGetCover(i);

  if (cover == NULL)
    drawNoCover(x, y, w, h, gameGetInfo(i)->title);
  else if (w == GAME_COVER_W && h == GAME_COVER_H)
    gfxBlit(p_fb, x, y, cover, w, h, GAME_COVER_STRIDE);
  else
    blitScaled(x, y, w, h, cover);
}

static void statusMake(char *buf, size_t len)
{
  rtc_info_t t;
  int        bat = batteryIsInit() ? batteryGetPercent() : -1;

  if (rtcIsTimeSet() && rtcGetInfo(&t))
    snprintf(buf, len, "%d%02d%02d|%d|%d|%d", t.date.day, t.time.hours, t.time.minutes, bat, i2sGetVolume(),
             batteryIsInit() && batteryIsCharging());
  else
    snprintf(buf, len, "--:--|%d|%d|%d", bat, i2sGetVolume(), batteryIsInit() && batteryIsCharging());
}

// 상태줄: 왼쪽 MONO42, 오른쪽 끝부터 배터리 아이콘 · 퍼센트 · 볼륨 · 시계
static void drawStatus(const char *title)
{
  int        bat = batteryIsInit() ? batteryGetPercent() : -1;
  int        vol = i2sGetVolume();
  char       buf[8];
  int        x;

  gfxFill(p_fb, 0, 0, GFX_W, BAR_H, GFX_BLACK);
  gfxText(p_fb, 6, 2, GFX_FONT_TEXT, GFX_WHITE, title);

  // 배터리 아이콘 (맨 오른쪽)
  x = 372;
  gfxRect(p_fb, x, 5, 22, 10, 1, GFX_WHITE);
  gfxFill(p_fb, x + 22, 8, 2, 4, GFX_WHITE);
  if (bat >= 0)
    gfxFill(p_fb, x + 2, 7, constrain(bat, 0, 100) * 18 / 100, 6, GFX_WHITE);
  if (batteryIsInit() && batteryIsCharging())              // 충전 중: 아이콘 가운데 번개 대신 뒤집은 막대
    gfxFill(p_fb, x + 9, 6, 4, 8, GFX_INVERT);

  // 퍼센트 (그 왼쪽)
  if (bat >= 0) snprintf(buf, sizeof(buf), "%d%%", bat);
  else          snprintf(buf, sizeof(buf), "--%%");
  x -= 4 + gfxTextWidth(GFX_FONT_TEXT, buf);
  gfxText(p_fb, x, 2, GFX_FONT_TEXT, GFX_WHITE, buf);

  // 볼륨 막대 3 개 (높이 4 · 7 · 10). 비어 있으면 바닥 점 하나
  x -= 16;
  for (int k = 0; k < 3; k++)
  {
    int h = 4 + k * 3;
    if (vol > k * 33)
      gfxFill(p_fb, x + k * 4, 15 - h, 3, h, GFX_WHITE);
    else
      gfxFill(p_fb, x + k * 4, 14, 3, 1, GFX_WHITE);
  }

  // 시계는 오른쪽 (볼륨 왼쪽), 날짜 ("12월 18일 (금)") 는 가운데. 시각을 맞추지 않았으면 --:-- 만
  static const char *const week[7] = {"일", "월", "화", "수", "목", "금", "토"};
  rtc_info_t info;
  char       date[24];

  if (rtcIsTimeSet() && rtcGetInfo(&info))
  {
    snprintf(buf, sizeof(buf), "%02d:%02d", info.time.hours, info.time.minutes);
    snprintf(date, sizeof(date), "%d월 %d일 (%s)", info.date.month, info.date.day, week[info.date.week % 7]);
  }
  else
  {
    snprintf(buf, sizeof(buf), "--:--");
    date[0] = 0;
  }
  x -= 10 + gfxTextWidth(GFX_FONT_TEXT, buf);
  gfxText(p_fb, x, 2, GFX_FONT_TEXT, GFX_WHITE, buf);
  gfxText(p_fb, (GFX_W - gfxTextWidth(GFX_FONT_TEXT, date)) / 2, 2, GFX_FONT_TEXT, GFX_WHITE, date);
}

// 안내줄: 검정 상자 안의 키 이름 + 설명. items = {키, 설명, 키, 설명, …, NULL}
static void drawHints(const char *const *items)
{
  int x = 6;

  gfxFill(p_fb, 0, HINT_Y, GFX_W, 1, GFX_BLACK);
  for (int k = 0; items[k] != NULL; k += 2)
  {
    int kw = gfxTextWidth(GFX_FONT_TEXT, items[k]) + 6;

    gfxFill(p_fb, x, HINT_Y + 3, kw, 16, GFX_BLACK);
    gfxText(p_fb, x + 3, HINT_Y + 3, GFX_FONT_TEXT, GFX_WHITE, items[k]);
    x += kw + 4;
    x  = gfxText(p_fb, x, HINT_Y + 3, GFX_FONT_TEXT, GFX_BLACK, items[k + 1]) + 12;
  }
}

// "제작  BARAM". x < 0 이면 가운데. 제작자가 없으면 그리지 않는다
static void drawAuthor(const game_info_t *g, int x, int y)
{
  char buf[48];

  if (g->author == NULL || g->author[0] == 0)
    return;
  snprintf(buf, sizeof(buf), "제작  %s", g->author);
  if (x < 0)
    x = (GFX_W - gfxTextWidth(GFX_FONT_TEXT, buf)) / 2;
  gfxText(p_fb, x, y, GFX_FONT_TEXT, GFX_BLACK, buf);
}

static void drawCardView(void)
{
  int         n = gameCount();
  const char *title;
  int         tw;

  // 이웃 (작게)
  for (int d = -1; d <= 1; d += 2)
  {
    int i = sel + d;
    if (i < 0 || i >= n)
      continue;
    int x = d < 0 ? CARD_X - 96 : CARD_X + CARD_W + 16;
    int y = CARD_Y + (CARD_H - PEEK_H) / 2;
    drawCover(i, x, y, PEEK_W, PEEK_H);
    gfxRoundFrame(p_fb, x - 1, y - 1, PEEK_W + 2, PEEK_H + 2, 1, 5, GFX_BLACK, GFX_WHITE);
  }

  drawCover(sel, CARD_X, CARD_Y, CARD_W, CARD_H);
  gfxRoundFrame(p_fb, CARD_X - 4, CARD_Y - 4, CARD_W + 8, CARD_H + 8, 3, 10, GFX_BLACK, GFX_WHITE);

  title = gameGetInfo(sel)->title;
  tw    = gfxTextWidth(GFX_FONT_TEXT, title);
  gfxText(p_fb, (GFX_W - tw) / 2, CARD_Y + CARD_H + 10, GFX_FONT_TEXT, GFX_BLACK, title);
  drawAuthor(gameGetInfo(sel), -1, CARD_Y + CARD_H + 30);

  // 쪽 점. 많으면 숫자
  int y = CARD_Y + CARD_H + 54;
  if (n <= 16)
  {
    int x0 = GFX_W / 2 - n * 6;
    for (int i = 0; i < n; i++)
    {
      if (i == sel) gfxFill(p_fb, x0 + i * 12, y, 7, 7, GFX_BLACK);
      else          gfxRect(p_fb, x0 + i * 12, y, 7, 7, 1, GFX_BLACK);
    }
  }
  else
  {
    char buf[16];
    snprintf(buf, sizeof(buf), "%d / %d", sel + 1, n);
    gfxText(p_fb, (GFX_W - gfxTextWidth(GFX_FONT_TEXT, buf)) / 2, y, GFX_FONT_TEXT, GFX_BLACK, buf);
  }

  static const char *const hints[] = {"◀▶", "고르기", "A", "시작", "START", "메뉴", "SELECT", "목록", NULL};
  drawHints(hints);
}

static void drawListView(void)
{
  int n = gameCount();
  const game_info_t *g;

  for (int r = 0; r < LIST_ROWS && list_top + r < n; r++)
  {
    int i = list_top + r;
    int y = LIST_Y + r * LIST_ROW_H;
    g = gameGetInfo(i);
    if (i == sel)
    {
      gfxFill(p_fb, 4, y, LIST_W - 14, LIST_ROW_H - 2, GFX_BLACK);
      gfxText(p_fb, 12, y + 2, GFX_FONT_TEXT, GFX_WHITE, g->title);
      gfxText(p_fb, LIST_W - 24, y + 2, GFX_FONT_TEXT, GFX_WHITE, "▶");
    }
    else
    {
      gfxText(p_fb, 12, y + 2, GFX_FONT_TEXT, GFX_BLACK, g->title);
    }
  }
  // 스크롤 막대 (넘칠 때)
  if (n > LIST_ROWS)
  {
    int h  = LIST_ROWS * LIST_ROW_H;
    int bh = cmax(h * LIST_ROWS / n, 10);
    int by = LIST_Y + (h - bh) * list_top / (n - LIST_ROWS);
    gfxFill(p_fb, LIST_W - 6, LIST_Y, 1, h, GFX_BLACK);
    gfxFill(p_fb, LIST_W - 7, by, 3, bh, GFX_BLACK);
  }
  gfxFill(p_fb, LIST_W, BAR_H + 2, 1, HINT_Y - BAR_H - 4, GFX_BLACK);

  // 오른쪽: 표지 · 이름 · 정보
  int x = LIST_W + (GFX_W - LIST_W - CARD_W) / 2;
  int y = 30;
  g = gameGetInfo(sel);
  drawCover(sel, x, y, CARD_W, CARD_H);
  gfxRoundFrame(p_fb, x - 2, y - 2, CARD_W + 4, CARD_H + 4, 2, 8, GFX_BLACK, GFX_WHITE);
  gfxText(p_fb, x, y + CARD_H + 10, GFX_FONT_TEXT, GFX_BLACK, g->title);
  drawAuthor(g, x, y + CARD_H + 32);
  gfxPrintf(p_fb, x, y + CARD_H + 54, GFX_FONT_TEXT, GFX_BLACK, "%s  ·  v%s", g->id, g->version);

  static const char *const hints[] = {"▲▼", "고르기", "A", "시작", "START", "메뉴", "SELECT", "카드", NULL};
  drawHints(hints);
}

// 가운데 상자 메뉴 (START 메뉴)
static void drawMenuBox(const char *title, const char *const *items, int cnt, int cur)
{
  const int w = 160, ih = 24, h = 40 + cnt * ih + 6;
  const int x = (GFX_W - w) / 2, y = (GFX_H - h) / 2;

  gfxFill(p_fb, x + 4, y + 4, w, h, GFX_BLACK);
  gfxFill(p_fb, x, y, w, h, GFX_WHITE);
  gfxRect(p_fb, x, y, w, h, 2, GFX_BLACK);
  gfxText(p_fb, x + 12, y + 8, GFX_FONT_TEXT, GFX_BLACK, title);
  gfxFill(p_fb, x + 8, y + 30, w - 16, 1, GFX_BLACK);
  for (int k = 0; k < cnt; k++)
  {
    int yy = y + 36 + k * ih;
    if (k == cur)
    {
      gfxRoundFill(p_fb, x + 6, yy, w - 12, ih - 2, GFX_BLACK);
      gfxText(p_fb, x + 16, yy + 3, GFX_FONT_TEXT, GFX_WHITE, items[k]);
    }
    else
    {
      gfxText(p_fb, x + 16, yy + 3, GFX_FONT_TEXT, GFX_BLACK, items[k]);
    }
  }
}

static void drawSettings(void)
{
  static const char *const names[SET_CNT] = {"볼륨", "보기"};
  char buf[16];

  gfxText(p_fb, 16, 32, GFX_FONT_TEXT, GFX_BLACK, "설정");
  gfxFill(p_fb, 16, 52, GFX_W - 32, 1, GFX_BLACK);
  for (int k = 0; k < SET_CNT; k++)
  {
    int y = 62 + k * 28;
    gfx_color_t c = k == set_sel ? GFX_WHITE : GFX_BLACK;

    if (k == set_sel)
      gfxRoundFill(p_fb, 12, y, GFX_W - 24, 24, GFX_BLACK);
    gfxText(p_fb, 24, y + 4, GFX_FONT_TEXT, c, names[k]);
    if (k == SET_VOLUME) snprintf(buf, sizeof(buf), "%d", i2sGetVolume());
    else                 snprintf(buf, sizeof(buf), "%s", view == VIEW_CARD ? "카드" : "목록");
    int vw = gfxTextWidth(GFX_FONT_TEXT, buf);
    int vx = GFX_W - 60 - vw / 2;
    gfxText(p_fb, vx - 30, y + 4, GFX_FONT_TEXT, c, "◀");
    gfxText(p_fb, vx, y + 4, GFX_FONT_TEXT, c, buf);
    gfxText(p_fb, vx + vw + 18, y + 4, GFX_FONT_TEXT, c, "▶");
  }
  gfxText(p_fb, 16, 130, GFX_FONT_TEXT, GFX_BLACK, "볼륨은 손을 뗀 뒤 3 초에 저장합니다.");

  static const char *const hints[] = {"▲▼", "고르기", "◀▶", "바꾸기", "B", "뒤로", NULL};
  drawHints(hints);
}

// 게임을 불러오는 동안: 지금 화면 위에 가운데 상자
static void drawLoading(const char *title)
{
  const char *msg = "불러오는 중...";
  int         tw  = cmax(gfxTextWidth(GFX_FONT_TEXT, title), gfxTextWidth(GFX_FONT_TEXT, msg));
  int         w   = tw + 48, h = 64;
  int         x   = (GFX_W - w) / 2, y = (GFX_H - h) / 2;

  gfxFill(p_fb, x + 4, y + 4, w, h, GFX_BLACK);
  gfxFill(p_fb, x, y, w, h, GFX_WHITE);
  gfxRect(p_fb, x, y, w, h, 2, GFX_BLACK);
  gfxText(p_fb, (GFX_W - gfxTextWidth(GFX_FONT_TEXT, title)) / 2, y + 14, GFX_FONT_TEXT, GFX_BLACK, title);
  gfxText(p_fb, (GFX_W - gfxTextWidth(GFX_FONT_TEXT, msg)) / 2, y + 36, GFX_FONT_TEXT, GFX_BLACK, msg);
}

static void draw(void)
{
  static const char *const menu_items[MENU_CNT] = {"설정", "정보"};

  gfxClear(p_fb, GFX_WHITE);
  drawStatus("MONO42");
  if (page == PAGE_SETTINGS)
  {
    drawSettings();
  }
  else
  {
    if (view == VIEW_CARD) drawCardView();
    else                   drawListView();
    if (page == PAGE_MENU)
      drawMenuBox("메뉴", menu_items, MENU_CNT, menu_sel);
  }
}

// ── 입력 ──

// 이번에 눌린 것 + 방향키 되풀이
static uint32_t readKeys(void)
{
  uint32_t mask    = inputGet();
  uint32_t pressed = mask & ~pre_mask;
  uint32_t now     = millis();

  pre_mask = mask;
  for (int k = BTN_UP; k <= BTN_RIGHT; k++)
  {
    if (!(mask & (1 << k)))
      continue;
    if (pressed & (1 << k))
      rep_ms[k] = now + REPEAT_FIRST_MS;
    else if ((int32_t)(now - rep_ms[k]) >= 0)
    {
      rep_ms[k] = now + REPEAT_MS;
      pressed |= 1 << k;
    }
  }
  return pressed;
}

// 게임 시작 차임: B5 → E6 두 음이 올라간다. 사인 + 배음 조금 (종소리 느낌), 빠르게 올라가 천천히 줄어든다.
// 120 ms (16 kHz 스테레오 3,840 샘플) 라 믹서 한 채널 (4,096) 에 한 번에 들어간다 — 기다리지 않는다.
static void soundStart(void)
{
  static const struct { float hz; float ms; float tau_ms; } notes[] = {{987.77f, 45, 22}, {1318.51f, 75, 38}};
  static int16_t *p_buf = NULL;
  static uint32_t frames = 0;
  int8_t          ch;

  if (p_buf == NULL)
  {
    uint32_t rate = i2sGetSampleRate();

    for (int k = 0; k < 2; k++)
      frames += (uint32_t)(rate * notes[k].ms / 1000);
    if ((p_buf = memMalloc(frames * 2 * sizeof(int16_t))) == NULL)
      return;

    uint32_t pos = 0;
    for (int k = 0; k < 2; k++)
    {
      uint32_t n   = (uint32_t)(rate * notes[k].ms / 1000);
      float    w   = 2.0f * 3.14159265f * notes[k].hz / rate;
      float    att = rate * 0.002f;                           // 2 ms 에 올라간다
      float    dec = rate * notes[k].tau_ms / 1000;

      for (uint32_t i = 0; i < n; i++, pos++)
      {
        float env  = (i < att ? i / att : 1.0f) * expf(-(float)i / dec);
        float tail = (n - i < att) ? (n - i) / att : 1.0f;    // 끝도 부드럽게 (딸깍 없이)
        float v    = sinf(w * i) + 0.3f * sinf(2 * w * i) + 0.1f * sinf(3 * w * i);
        int16_t s  = (int16_t)(7000.0f / 1.4f * v * env * tail);

        p_buf[pos * 2 + 0] = s;
        p_buf[pos * 2 + 1] = s;
      }
    }
  }
  if ((ch = i2sGetEmptyChannel()) >= 0)
    i2sWrite(ch, p_buf, frames * 2);
}

static void selMove(int d)
{
  int n = gameCount();

  sel = (sel + d + n) % n;                             // 맨 위 ↔ 맨 아래 이어짐
  if (sel < list_top)
    list_top = sel;
  if (sel >= list_top + LIST_ROWS)
    list_top = sel - LIST_ROWS + 1;
}

static void viewSet(view_t v)
{
  uint8_t b = (uint8_t)v;

  view = v;
  if (!nvsSet(VIEW_NVS_NAME, &b, sizeof(b)))
    logPrintf("[E_] launcher view save\n");
}

static void volumeAdjust(int step)
{
  i2sSetVolume(i2sGetVolume() + step);
  is_volume_dirty = true;
  volume_ms       = millis();
  i2sPlayBeep(880, 100, 60);
}

static void volumeSave(void)
{
  if (!is_volume_dirty || millis() - volume_ms < VOLUME_SAVE_MS || i2sIsBusy())
    return;
  is_volume_dirty = false;
  if (!i2sCfgSave())
    logPrintf("[E_] launcher volume save\n");
}

static void handleKeys(uint32_t key)
{
  if (key == 0)
    return;
  is_dirty = true;

  switch (page)
  {
    case PAGE_HOME:
      if (key & (1 << BTN_START))  { page = PAGE_MENU; menu_sel = 0; break; }
      if (key & (1 << BTN_SELECT)) { viewSet(view == VIEW_CARD ? VIEW_LIST : VIEW_CARD); break; }
      if (key & (1 << BTN_A))
      {
        // 불러오기 (CUBE 0.8 초) 동안 멈춘 것처럼 보이지 않게 팝업을 먼저 보낸다.
        // 게임 스레드는 launcherSetEnable(false) 에서 이 전송이 끝나길 기다리고, 첫 프레임이 이 화면을 덮는다
        is_dirty = false;
        if (!gameIsRunning())
        {
          drawLoading(gameGetInfo(sel)->title);
          st7305Write(p_fb);
          if (gameRun(sel))
            soundStart();
          else
            is_dirty = true;                             // 바빴다 (측정 중) — 다시 그려 팝업을 지운다
        }
        break;
      }
      if (view == VIEW_CARD)
      {
        if (key & (1 << BTN_LEFT))  { if (sel > 0) selMove(-1); }
        if (key & (1 << BTN_RIGHT)) { if (sel < gameCount() - 1) selMove(+1); }
      }
      else
      {
        if (key & (1 << BTN_UP))   selMove(-1);
        if (key & (1 << BTN_DOWN)) selMove(+1);
      }
      break;

    case PAGE_MENU:
      if (key & ((1 << BTN_B) | (1 << BTN_START))) { page = PAGE_HOME; break; }
      if (key & (1 << BTN_UP))   menu_sel = (menu_sel + MENU_CNT - 1) % MENU_CNT;
      if (key & (1 << BTN_DOWN)) menu_sel = (menu_sel + 1) % MENU_CNT;
      if (key & (1 << BTN_A))
      {
        if (menu_sel == MENU_SETTINGS)
        {
          page    = PAGE_SETTINGS;
          set_sel = 0;
        }
        else
        {
          page = PAGE_INFO;
          infoSetEnable(true);                         // 그동안 info 가 화면을 쓴다
          is_dirty = false;
        }
      }
      break;

    case PAGE_SETTINGS:
      if (key & (1 << BTN_B))    { page = PAGE_HOME; break; }
      if (key & (1 << BTN_UP))   set_sel = (set_sel + SET_CNT - 1) % SET_CNT;
      if (key & (1 << BTN_DOWN)) set_sel = (set_sel + 1) % SET_CNT;
      if (key & ((1 << BTN_LEFT) | (1 << BTN_RIGHT) | (1 << BTN_A)))
      {
        int d = (key & (1 << BTN_LEFT)) ? -1 : +1;
        if (set_sel == SET_VOLUME) volumeAdjust(d * 5);
        else                       viewSet(view == VIEW_CARD ? VIEW_LIST : VIEW_CARD);
      }
      break;

    case PAGE_INFO:
      if (key & (1 << BTN_B))
      {
        infoSetEnable(false);
        page = PAGE_HOME;
      }
      else
      {
        is_dirty = false;
      }
      break;
  }
}

static uint32_t coverMask(void)
{
  uint32_t m = 0;

  for (int i = 0; i < gameCount() && i < 32; i++)
  {
    if (gameGetCover(i) != NULL)
      m |= 1u << i;
  }
  return m;
}

static void launcherUpdate(void)
{
  char st[sizeof(status_str)];

  if (p_fb == NULL)
  {
    if ((p_fb = memMalloc(GFX_FB_SIZE)) == NULL)
      return;
    is_dirty = true;
  }
  if (!is_cover_req)
  {
    is_cover_req = true;
    gameCoverRequest(-1);                              // 게임 스레드가 놀 때 하나씩
  }

  // CLI `info on` 으로 info 가 켜졌으면 정보 쪽으로 (B 로 돌아온다)
  if (page != PAGE_INFO && infoGetEnable())
    page = PAGE_INFO;
  if (page == PAGE_INFO && !infoGetEnable())
  {
    page     = PAGE_HOME;
    is_dirty = true;
  }

  handleKeys(readKeys());
  volumeSave();
  if (page == PAGE_INFO || gameIsRunning())
    return;

  uint32_t cm = coverMask();
  if (cm != cover_mask)
    is_dirty = true;
  statusMake(st, sizeof(st));
  if (strcmp(st, status_str) != 0)
    is_dirty = true;
  if (!is_dirty)
    return;

  cover_mask = cm;
  strcpy(status_str, st);
  is_dirty = false;

  uint32_t t0 = micros();
  draw();
  draw_us = micros() - t0;
  st7305Write(p_fb);
  draw_cnt++;
}

void launcherModuleUpdate(void const *arg)
{
  (void)arg;

  if (!is_enable || logoIsPlaying() || !st7305IsInit())
  {
    pre_mask = 0xFFFFFFFF;                             // 돌아왔을 때 눌려 있던 것은 무시
    is_dirty = true;
    return;
  }
  is_drawing = true;
  __dmb();
  if (is_enable)
    launcherUpdate();
  is_drawing = false;
}




#if CLI_USE(HW_ST7305)
void cliCmd(cli_args_t *args)
{
  static const char *const page_name[] = {"home", "menu", "settings", "info"};

  if (args->argc == 1 && args->isStr(0, "info"))
  {
    cliPrintf("enable   : %s\n", is_enable ? "on" : "off");
    cliPrintf("page     : %s, view %s\n", page_name[page], view == VIEW_CARD ? "card" : "list");
    cliPrintf("game     : %d / %d %s\n", sel + 1, gameCount(), gameGetInfo(sel)->id);
    cliPrintf("covers   : 0x%X\n", (unsigned)coverMask());
    cliPrintf("draw     : %d times, last %d us\n", (int)draw_cnt, (int)draw_us);
    return;
  }
  if (args->argc == 2 && args->isStr(0, "view"))
  {
    viewSet(args->isStr(1, "list") ? VIEW_LIST : VIEW_CARD);
    is_dirty = true;
    cliPrintf("view %s\n", view == VIEW_CARD ? "card" : "list");
    return;
  }
  cliPrintf("launcher info\n");
  cliPrintf("launcher view card|list\n");
}
#endif

#else
void launcherSetEnable(bool enable) { (void)enable; }
bool launcherGetEnable(void) { return false; }
#endif
