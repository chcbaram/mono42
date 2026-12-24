#include "launcher.h"
#include "module.h"
#include "mem.h"
#include "ui/app/game/game.h"
#include "service/input/input.h"
#include "ui/gfx/gfx.h"
#include "ui/app/info/info.h"
#include "ui/logo/logo.h"
#include "service/storage/storage.h"
#include "common/cmd/process/cmd_dev.h"
#include "common/cmd/process/cmd_file.h"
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
 *   START      메뉴 (보기 거르기 · 설정 · 정보) — 게임이 많아도 버튼 한 번
 *   목록       내장 게임 뒤에 SD 카드 게임 (53). 목록 보기는 「내장」「SD 카드」 머리줄로 나누고, 카드 보기는 SD 표를 붙인다.
 *              보기 거르기 = 전체 / 내장 / SD (nvs). SD 를 꽂고 빼면 게임 스레드에 다시 읽게 하고,
 *              목록이 바뀌면 (gameListGen) 고른 게임을 id 로 다시 찾는다. 긴 이름은 ".." 로 줄인다.
 *              목록 보기의 머리줄에도 커서가 선다 — A 로 그 구역을 접고 편다 (nvs). 카드 보기는 접기와 상관없이 모두.
 *   설정       볼륨 · 보기
 *   정보       info 화면 (31 ~ 36 의 보드 정보). B 로 돌아온다
 *   관리       게임에서 B (목록 보기는 ▶ 도) — 오른쪽 상자: 게임 정보 · 저장 지우기 · 게임 지우기 (64).
 *              지우기는 확인을 한 번 더 받고, cmd 스레드에 맡긴다 (studio 의 GAME_RM 과 같은 길 · 같은 스레드)
 *
 * moduleUpdate (main 스레드, 코어 0) 에서 돈다. 바뀐 것이 있을 때만 그린다 (st7305Write 는 TE 를 기다린다).
 * 버튼은 input (실제 | CLI key · hold) — PC 에서도 조작한다. 방향키는 400 ms 뒤 120 ms 마다 되풀이.
 * 화면 버퍼는 PSRAM (SRAM 은 Lua 힙에 쓴다).
 */


#define BAR_H           20                    // 상태줄
#define HINT_Y          279                   // 안내줄 구분선
#define REPEAT_FIRST_MS 400
#define REPEAT_MS       120
#define FILTER_NVS_NAME "ui_filter"
#define FOLD_NVS_NAME   "ui_fold"
#define VIS_MAX         96                    // 보이는 게임 (game m42 의 M42_CART_MAX 와 같게)
#define ROW_HEAD(sec)   (-1 - (int)(sec))     // 목록 보기 머리줄 (구역마다 음수 하나)
#define VOLUME_SAVE_MS  3000                  // 볼륨은 조용해진 뒤 한 번만 저장 (33)

#define CARD_W          GAME_COVER_W
#define CARD_H          GAME_COVER_H

#define LIST_W          150
#define LIST_Y          26
#define LIST_ROW_H      22
#define LIST_ROWS       ((HINT_Y - LIST_Y - 2) / LIST_ROW_H)

typedef enum
{
  PAGE_HOME = 0,
  PAGE_MENU,                                  // START 메뉴 (홈 위에 덮는다)
  PAGE_SETTINGS,
  PAGE_INFO,
  PAGE_MANAGE,                                // 게임 관리 상자 (64)
  PAGE_GAMEINFO,                              // 게임 정보
  PAGE_CONFIRM,                               // 지우기 확인
  PAGE_BUSY,                                  // 지우는 중 (cmd 스레드를 기다린다)
  PAGE_RESULT,                                // 지우지 못했을 때 알림
  PAGE_CATEGORY,                              // 분류 고르기 팝업 (SELECT)
} page_t;

typedef enum
{
  FILTER_ALL = 0,
  FILTER_BUILTIN,
  FILTER_FLASH,                               // 플래시에 설치한 것 (64)
  FILTER_SD,
  FILTER_GB,
  FILTER_CNT,                                 // FILTER_x - 1 = 구역 (sec_t)
} filter_t;

// 목록 구역 (56): 내장 · SD 카드 (Lua 카트) · 게임보이 (롬). 목록 순서도 이 순서라 구역이 이어져 있다
typedef enum
{
  SEC_FW = 0,
  SEC_FLASH,
  SEC_SD,
  SEC_GB,
  SEC_CNT,
} sec_t;

enum { MENU_SETTINGS = 0, MENU_INFO, MENU_CNT };
enum { SET_VOLUME = 0, SET_CNT };
typedef enum { MG_INFO = 0, MG_SAVE_DEL, MG_GAME_DEL, MG_CLOSE } mg_act_t;            // 관리 상자 항목 (있는 것만 보인다)
typedef enum { CF_ALL = 0, CF_KEEP_SAVE, CF_SAVE, CF_CANCEL } cf_act_t;              // 확인 상자 항목


static bool launcherModuleInit(void);
static sec_t headSec(int k);
static bool foldIs(sec_t sec);
static sec_t secOf(const game_info_t *g);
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
static page_t   page        = PAGE_HOME;
static filter_t filter      = FILTER_ALL;
static int      vis[VIS_MAX];                 // 보이는 게임 (game 목록 번호)
static int      vis_cnt     = 0;
static int8_t   rows[VIS_MAX + 4];              // 목록 보기 줄: >= 0 = vis 자리, ROW_HEAD_* = 머리줄
static int      row_cnt     = 0;
static uint32_t list_gen    = 0xFFFFFFFF;     // 마지막으로 본 gameListGen (다르면 vis 를 다시)
static char     sel_id[64];                   // 고른 게임 id — 목록이 바뀌어도 그 게임에 머문다
static bool     pre_sd      = false;          // SD 가 붙어 있었다
static int      sel         = 0;              // 고른 게임 (vis 자리)
static int8_t   head_sel    = 0;              // 목록 보기 커서가 머리줄에 있으면 ROW_HEAD_*, 게임이면 0
static uint8_t  fold_bits   = 0;              // 접은 구역 (1 << sec_t)
static int      list_top    = 0;              // 목록 보기 맨 윗줄 (rows 자리)
static int      menu_sel    = 0;
static int      cat_sel     = 0;              // 분류 팝업 커서 (filter_t)
static char     sec_last[SEC_CNT][64] PSRAM_BSS;   // 분류마다 마지막으로 고른 게임 id (◀▶ 로 돌아올 자리)
static game_item_t mg_item PSRAM_BSS;         // 관리하는 게임 (연 순간의 칸). 정적 SRAM 은 Lua 몫을 줄인다
static mg_act_t mg_acts[4];
static int      mg_cnt      = 0;
static int      mg_sel      = 0;
static cf_act_t cf_acts[3];
static int      cf_cnt      = 0;
static int      cf_sel      = 0;
static bool     cf_save     = false;          // 확인 상자가 저장 지우기용
static char     result_msg[64];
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

  if (nvsGet(FILTER_NVS_NAME, &v, sizeof(v)) && v < FILTER_CNT)
    filter = (filter_t)v;
  if (nvsGet(FOLD_NVS_NAME, &v, sizeof(v)))
    fold_bits = v & ((1 << SEC_CNT) - 1);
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

// max_w 에 들어가게 줄인다 (UTF-8 글자 경계에서 자르고 ".."). 돌려주는 값 = out
static const char *fitText(const char *str, int max_w, char *out, size_t n)
{
  size_t len;

  snprintf(out, n, "%s", str);
  if (gfxTextWidth(GFX_FONT_TEXT, out) <= max_w)
    return out;
  len = strlen(out);
  if (len + 3 > n)
    len = n - 3;
  while (len > 0)
  {
    do { len--; } while (len > 0 && ((uint8_t)out[len] & 0xC0) == 0x80);   // 한 글자 뒤로
    memcpy(&out[len], "..", 3);
    if (gfxTextWidth(GFX_FONT_TEXT, out) <= max_w)
      break;
  }
  return out;
}

// 목록 자리 p 의 게임
static const game_info_t *visInfo(int p)
{
  return gameGetInfo(vis[p]);
}

// 표지가 아직 없으면: 빗금 위에 이름
static void drawNoCover(int x, int y, int w, int h, const char *str)
{
  char        buf[80];
  const char *title = fitText(str, w - 28, buf, sizeof(buf));
  int         tw    = gfxTextWidth(GFX_FONT_TEXT, title);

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

// studio (PC) 가 붙어 있다: CDC 1 로 PING 을 3 초 안에 받았다 (60, 사용자 결정 — 전에는 DTR)
static bool studioIsConnect(void)
{
  return cmdDevIsHostAlive();
}

static void statusMake(char *buf, size_t len)
{
  rtc_info_t t;
  int        bat = batteryIsInit() ? batteryGetPercent() : -1;
  size_t     n;

  if (rtcIsTimeSet() && rtcGetInfo(&t))
    snprintf(buf, len, "%d%02d%02d|%d|%d|%d|%d|%d", t.date.day, t.time.hours, t.time.minutes, bat, i2sGetVolume(),
             batteryIsInit() && batteryIsCharging(), studioIsConnect(), storageIsReady());
  else
    snprintf(buf, len, "--:--|%d|%d|%d|%d|%d", bat, i2sGetVolume(), batteryIsInit() && batteryIsCharging(), studioIsConnect(),
             storageIsReady());
  n = strlen(buf);
  snprintf(buf + n, len - n, "|%d", inputIsGrab());   // 컨트롤러 모드가 바뀌면 다시 그린다
}

// studio 연결 아이콘: 작은 모니터 (14 x 13) — 화면 테두리 · 받침
static void drawStudioIcon(int x)
{
  gfxRect(p_fb, x, 3, 14, 10, 1, GFX_WHITE);
  gfxFill(p_fb, x + 2, 5, 10, 6, GFX_WHITE);
  gfxFill(p_fb, x + 6, 13, 2, 2, GFX_WHITE);
  gfxFill(p_fb, x + 3, 15, 8, 1, GFX_WHITE);
}

// SD 카드 아이콘 (11 x 14): 오른쪽 위 모서리를 깎은 카드, 위쪽에 접점 줄 3 개
static void drawSdIcon(int x)
{
  gfxFill(p_fb, x, 3, 11, 14, GFX_WHITE);
  for (int k = 0; k < 4; k++)                              // 깎은 모서리: 줄마다 오른쪽 4 - k 점
    gfxFill(p_fb, x + 7 + k, 3 + k, 4 - k, 1, GFX_BLACK);
  for (int k = 0; k < 3; k++)                              // 접점
    gfxFill(p_fb, x + 2 + k * 2, 5, 1, 3, GFX_BLACK);
}

// 볼륨 아이콘 (11 x 11): 스피커 + 물결 0 ~ 2 개. 0 이면 물결 자리에 x (음소거)
static void drawSpeakerIcon(int x, int vol)
{
  static const uint8_t body[11] = {1, 2, 3, 5, 5, 5, 5, 5, 3, 2, 1};    // 줄마다 오른쪽 끝 (x + 4) 에서의 폭

  for (int k = 0; k < 11; k++)
    gfxFill(p_fb, x + 5 - body[k], 5 + k, body[k], 1, GFX_WHITE);
  if (vol <= 0)
  {
    for (int k = 0; k < 5; k++)
    {
      gfxFill(p_fb, x + 7 + k, 8 + k, 1, 1, GFX_WHITE);
      gfxFill(p_fb, x + 11 - k, 8 + k, 1, 1, GFX_WHITE);
    }
    return;
  }
  gfxFill(p_fb, x + 6, 8, 1, 1, GFX_WHITE);                             // 안쪽 물결
  gfxFill(p_fb, x + 7, 9, 1, 3, GFX_WHITE);
  gfxFill(p_fb, x + 6, 12, 1, 1, GFX_WHITE);
  if (vol > 50)
  {
    gfxFill(p_fb, x + 8, 6, 1, 1, GFX_WHITE);                           // 바깥 물결
    gfxFill(p_fb, x + 9, 7, 1, 2, GFX_WHITE);
    gfxFill(p_fb, x + 10, 9, 1, 3, GFX_WHITE);
    gfxFill(p_fb, x + 9, 12, 1, 2, GFX_WHITE);
    gfxFill(p_fb, x + 8, 14, 1, 1, GFX_WHITE);
  }
}

// 상태줄: 왼쪽 MONO42, 오른쪽 끝부터 배터리 아이콘 · 퍼센트 · 볼륨 · 시계
static void drawStatus(const char *title)
{
  int        bat = batteryIsInit() ? batteryGetPercent() : -1;
  int        vol = i2sGetVolume();
  char       buf[8];
  int        x;

  gfxFill(p_fb, 0, 0, GFX_W, BAR_H, GFX_BLACK);
  x = gfxText(p_fb, 6, 2, GFX_FONT_TEXT, GFX_WHITE, title);
  x += 8;                                                  // 제목 오른쪽: SD 카드 · studio
  if (storageIsReady())
  {
    drawSdIcon(x);
    x += 11 + 6;
  }
  if (studioIsConnect())
    drawStudioIcon(x);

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

  // 볼륨: 스피커 + 물결 (사용자 결정 2026-12-24 — 막대는 신호 세기로 보였다)
  x -= 16;
  drawSpeakerIcon(x, vol);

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
static void drawAuthor(const game_info_t *g, int x, int y, int max_w)
{
  char buf[80], fit[80];

  if (g->author == NULL || g->author[0] == 0)
    return;
  snprintf(fit, sizeof(fit), "제작  %s", g->author);
  fitText(fit, max_w, buf, sizeof(buf));
  if (x < 0)
    x = (GFX_W - gfxTextWidth(GFX_FONT_TEXT, buf)) / 2;
  gfxText(p_fb, x, y, GFX_FONT_TEXT, GFX_BLACK, buf);
}

// 구역 표 — 이름 오른쪽 (표지 위에 두면 게임 제목을 가린다). SD 게임 = "SD", 게임보이 = "GB" · "GBC", 내장 = 없음
#define SD_BADGE_GAP    6

static const char *const sec_name[SEC_CNT] = {"내장", "FLASH", "SD 카드", "게임보이"};

static sec_t secOf(const game_info_t *g)
{
  return g->where == GAME_BUILTIN ? SEC_FW : g->where == GAME_FLASH ? SEC_FLASH : g->kind == GAME_KIND_GB ? SEC_GB : SEC_SD;
}

static int secCount(sec_t sec)
{
  int n = 0;

  for (int i = 0; i < gameCount(); i++)
  {
    const game_info_t *g = gameGetInfo(i);
    if (g != NULL && secOf(g) == sec)
      n++;
  }
  return n;
}

static const char *badgeText(const game_info_t *g)
{
  sec_t sec = secOf(g);

  return sec == SEC_SD ? "SD" : sec == SEC_FLASH ? "FLASH" : sec == SEC_GB ? g->version : NULL;
}

static int badgeWidth(const game_info_t *g)
{
  const char *t = badgeText(g);

  return t != NULL ? SD_BADGE_GAP + gfxTextWidth(GFX_FONT_TEXT, t) + 8 : 0;
}

static void drawBadge(const game_info_t *g, int x, int y)
{
  const char *t = badgeText(g);

  if (t == NULL)
    return;
  gfxRoundFill(p_fb, x, y - 1, gfxTextWidth(GFX_FONT_TEXT, t) + 8, 19, GFX_BLACK);
  gfxText(p_fb, x + 4, y, GFX_FONT_TEXT, GFX_WHITE, t);
}

// 보이는 게임이 없을 때
static void drawEmpty(void)
{
  const char *msg, *sub;

  if ((filter == FILTER_SD || filter == FILTER_GB) && !storageIsReady())
    msg = "SD 카드가 없습니다";
  else if (filter == FILTER_SD)
    msg = "SD 카드에 게임이 없습니다";
  else if (filter == FILTER_GB)
    msg = "게임보이 롬이 없습니다";
  else if (filter == FILTER_FLASH)
    msg = "FLASH 에 설치한 게임이 없습니다";
  else
    msg = "게임이 없습니다";
  sub = filter == FILTER_ALL ? "SD 카드의 /games/<이름>/cart.json" :
        filter == FILTER_GB  ? "SD 카드의 /roms/gb/*.gb, *.gbc" :
        filter == FILTER_FLASH ? "Studio 에서 대상 FLASH 로 설치" : "SELECT 로 분류를 바꿉니다";
  gfxText(p_fb, (GFX_W - gfxTextWidth(GFX_FONT_TEXT, msg)) / 2, 120, GFX_FONT_TEXT, GFX_BLACK, msg);
  gfxText(p_fb, (GFX_W - gfxTextWidth(GFX_FONT_TEXT, sub)) / 2, 148, GFX_FONT_TEXT, GFX_BLACK, sub);

  static const char *const hints[] = {"START", "메뉴", NULL};
  drawHints(hints);
}

static void drawListView(void)
{
  int                n = row_cnt;
  const game_info_t *g;
  char               buf[80];

  for (int r = 0; r < LIST_ROWS && list_top + r < n; r++)
  {
    int k = rows[list_top + r];
    int y = LIST_Y + r * LIST_ROW_H;

    if (k < 0)                                        // 머리줄: ▼/▶ 이름 (접혔으면 게임 수) + 가는 줄
    {
      sec_t        w   = headSec(k);
      bool         hs  = k == head_sel;
      gfx_color_t  c   = hs ? GFX_WHITE : GFX_BLACK;
      char         hb[32];

      if (foldIs(w))
        snprintf(hb, sizeof(hb), "▶ %s (%d)", sec_name[w], secCount(w));
      else
        snprintf(hb, sizeof(hb), "▼ %s", sec_name[w]);
      if (hs)
        gfxFill(p_fb, 4, y, LIST_W - 14, LIST_ROW_H - 2, GFX_BLACK);
      int x = gfxText(p_fb, 6, y + 2, GFX_FONT_TEXT, c, hb);
      if (x + 12 < LIST_W - 14)
        gfxFill(p_fb, x + 6, y + LIST_ROW_H / 2, LIST_W - 14 - x - 6 - 4, 1, c);
      continue;
    }
    g = visInfo(k);
    fitText(g->title, LIST_W - 28, buf, sizeof(buf));
    if (k == sel && head_sel == 0)
    {
      gfxFill(p_fb, 4, y, LIST_W - 14, LIST_ROW_H - 2, GFX_BLACK);
      gfxText(p_fb, 12, y + 2, GFX_FONT_TEXT, GFX_WHITE, buf);
    }
    else
    {
      gfxText(p_fb, 12, y + 2, GFX_FONT_TEXT, GFX_BLACK, buf);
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

  // 오른쪽: 머리줄이면 구역 안내, 게임이면 표지 · 이름 · 정보
  int x = LIST_W + (GFX_W - LIST_W - CARD_W) / 2;
  int y = 30;
  if (head_sel != 0)
  {
    sec_t w = headSec(head_sel);
    char  hb[48];

    snprintf(hb, sizeof(hb), "%s 게임 %d 개", sec_name[w], secCount(w));
    gfxText(p_fb, x, 120, GFX_FONT_TEXT, GFX_BLACK, hb);
    gfxText(p_fb, x, 146, GFX_FONT_TEXT, GFX_BLACK, foldIs(w) ? "A 로 펼칩니다" : "A 로 접습니다");
    static const char *const hh[] = {"▲▼", "고르기", "A", "접기/펴기", "SELECT", "분류", "START", "메뉴", NULL};
    drawHints(hh);
    return;
  }
  g = visInfo(sel);
  drawCover(vis[sel], x, y, CARD_W, CARD_H);
  gfxRoundFrame(p_fb, x - 2, y - 2, CARD_W + 4, CARD_H + 4, 2, 8, GFX_BLACK, GFX_WHITE);
  int bw = badgeWidth(g);
  int tx = gfxText(p_fb, x, y + CARD_H + 10, GFX_FONT_TEXT, GFX_BLACK, fitText(g->title, GFX_W - x - 4 - bw, buf, sizeof(buf)));
  drawBadge(g, tx + SD_BADGE_GAP, y + CARD_H + 10);
  drawAuthor(g, x, y + CARD_H + 32, GFX_W - x - 4);
  char info[96];
  snprintf(info, sizeof(info), "%s  ·  v%s", g->id, g->version);
  gfxText(p_fb, x, y + CARD_H + 54, GFX_FONT_TEXT, GFX_BLACK, fitText(info, GFX_W - x - 4, buf, sizeof(buf)));

  static const char *const hints[] = {"▲▼", "고르기", "A", "시작", "B", "관리", "SELECT", "분류", "START", "메뉴", NULL};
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
  static const char *const names[SET_CNT] = {"볼륨"};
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
    snprintf(buf, sizeof(buf), "%d", i2sGetVolume());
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
static void drawLoading(const char *str)
{
  char        buf[80];
  const char *title = fitText(str, GFX_W - 100, buf, sizeof(buf));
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

// ── 게임 관리 (64) ──

#define SIDE_X          (LIST_W + 10)         // 오른쪽 상자 (목록 보기의 정보 칸 자리)
#define SIDE_W          (GFX_W - SIDE_X - 8)

static const char *whereName(const game_item_t *it)
{
  switch (it->where)
  {
    case GAME_BUILTIN: return "내장";
    case GAME_FLASH:   return "FLASH";
    case GAME_RAM:     return "RAM";
    default:           return it->kind == GAME_KIND_GB ? "게임보이 (SD)" : "SD 카드";
  }
}

// 오른쪽 상자 틀 (그림자 · 흰 바탕 · 제목 · 밑줄). 안쪽 첫 줄 y 를 돌려준다
static int drawSideFrame(const char *title, int h)
{
  const int x = SIDE_X, y = cmax(BAR_H + 6, (HINT_Y - h) / 2 + 8);
  char      buf[80];

  gfxFill(p_fb, x + 4, y + 4, SIDE_W, h, GFX_BLACK);
  gfxFill(p_fb, x, y, SIDE_W, h, GFX_WHITE);
  gfxRect(p_fb, x, y, SIDE_W, h, 2, GFX_BLACK);
  gfxText(p_fb, x + 12, y + 8, GFX_FONT_TEXT, GFX_BLACK, fitText(title, SIDE_W - 24, buf, sizeof(buf)));
  gfxFill(p_fb, x + 8, y + 30, SIDE_W - 16, 1, GFX_BLACK);
  return y + 36;
}

static void drawSideMenu(const char *title, const char *const *items, int cnt, int cur)
{
  const int ih = 24;
  int       y  = drawSideFrame(title, 40 + cnt * ih + 6);

  for (int k = 0; k < cnt; k++, y += ih)
  {
    if (k == cur)
    {
      gfxRoundFill(p_fb, SIDE_X + 6, y, SIDE_W - 12, ih - 2, GFX_BLACK);
      gfxText(p_fb, SIDE_X + 16, y + 3, GFX_FONT_TEXT, GFX_WHITE, items[k]);
    }
    else
    {
      gfxText(p_fb, SIDE_X + 16, y + 3, GFX_FONT_TEXT, GFX_BLACK, items[k]);
    }
  }
}

// 안내줄만 새로 (아래 보기의 안내를 지운다)
static void drawHintsOver(const char *const *items)
{
  gfxFill(p_fb, 0, HINT_Y, GFX_W, GFX_H - HINT_Y, GFX_WHITE);
  drawHints(items);
}

static void drawManage(void)
{
  static const char *const names[] = {"게임 정보", "저장 지우기", "게임 지우기", "닫기"};
  const char *items[4];

  for (int k = 0; k < mg_cnt; k++)
    items[k] = names[mg_acts[k]];
  drawSideMenu(mg_item.title, items, mg_cnt, mg_sel);

  static const char *const hints[] = {"▲▼", "고르기", "A", "확인", "B", "닫기", NULL};
  drawHintsOver(hints);
}

static void drawGameInfo(void)
{
  const game_info_t *g = visInfo(sel);
  char               line[8][96], buf[96];
  int                n = 0, y;

  snprintf(line[n++], sizeof(line[0]), "id  %s  ·  v%s", mg_item.id, mg_item.version);
  if (mg_item.kind == GAME_KIND_GB)
    snprintf(line[n++], sizeof(line[0]), "종류  %s", mg_item.version);                // GB · GBC (56 은 version 칸에)
  if (g != NULL && g->author != NULL && g->author[0] != 0)
    snprintf(line[n++], sizeof(line[0]), "제작  %s", g->author);
  snprintf(line[n++], sizeof(line[0]), "위치  %s", whereName(&mg_item));
  if (mg_item.where == GAME_SD)
    snprintf(line[n++], sizeof(line[0]), "%s%s", mg_item.kind == GAME_KIND_GB ? "" : "/games/", mg_item.dir);
  else if (mg_item.where == GAME_FLASH)
    snprintf(line[n++], sizeof(line[0]), "/flash/games/%s", mg_item.dir);
  if (mg_item.size >= 10 * 1024)
    snprintf(line[n++], sizeof(line[0]), "크기  %d KB", (int)(mg_item.size / 1024));
  else
    snprintf(line[n++], sizeof(line[0]), "크기  %d B", (int)mg_item.size);
  if (mg_item.save_size >= 0)
    snprintf(line[n++], sizeof(line[0]), "저장  %d B", (int)mg_item.save_size);
  else
    snprintf(line[n++], sizeof(line[0]), "저장  없음");

  y = drawSideFrame(mg_item.title, 40 + n * 22 + 6);
  for (int k = 0; k < n; k++, y += 22)
    gfxText(p_fb, SIDE_X + 12, y + 2, GFX_FONT_TEXT, GFX_BLACK, fitText(line[k], SIDE_W - 24, buf, sizeof(buf)));

  static const char *const hints[] = {"B", "뒤로", NULL};
  drawHintsOver(hints);
}

static void drawConfirm(void)
{
  static const char *const names[] = {"지우기", "게임만 (저장 남김)", "지우기", "취소"};
  const char *items[3];
  char        title[96];

  for (int k = 0; k < cf_cnt; k++)
    items[k] = names[cf_acts[k]];
  if (cf_save)
    snprintf(title, sizeof(title), "저장을 지울까요?");
  else
    snprintf(title, sizeof(title), "게임을 지울까요?%s", mg_item.save_size >= 0 ? " (저장도)" : "");
  drawSideMenu(title, items, cf_cnt, cf_sel);

  static const char *const hints[] = {"▲▼", "고르기", "A", "확인", "B", "뒤로", NULL};
  drawHintsOver(hints);
}

static void drawSideMessage(const char *title, const char *msg, bool can_close)
{
  int  y = drawSideFrame(title, 40 + 28 + 6);
  char buf[96];

  gfxText(p_fb, SIDE_X + 12, y + 4, GFX_FONT_TEXT, GFX_BLACK, fitText(msg, SIDE_W - 24, buf, sizeof(buf)));
  if (can_close)
  {
    static const char *const hints[] = {"A", "확인", NULL};
    drawHintsOver(hints);
  }
  else
  {
    static const char *const hints[] = {NULL};
    drawHintsOver(hints);
  }
}

static const char *const filter_name[FILTER_CNT] = {"전체", "내장", "FLASH", "SD 카드", "게임보이"};

// 분류 팝업: 이름 + 게임 수. 고르면 그 분류로
static void drawCategory(void)
{
  const int w = 180, ih = 24, h = 40 + FILTER_CNT * ih + 6;
  const int x = (GFX_W - w) / 2, y = (GFX_H - h) / 2;
  char      buf[16];

  gfxFill(p_fb, x + 4, y + 4, w, h, GFX_BLACK);
  gfxFill(p_fb, x, y, w, h, GFX_WHITE);
  gfxRect(p_fb, x, y, w, h, 2, GFX_BLACK);
  gfxText(p_fb, x + 12, y + 8, GFX_FONT_TEXT, GFX_BLACK, "분류");
  gfxFill(p_fb, x + 8, y + 30, w - 16, 1, GFX_BLACK);
  for (int k = 0; k < FILTER_CNT; k++)
  {
    int         yy = y + 36 + k * ih;
    gfx_color_t c  = k == cat_sel ? GFX_WHITE : GFX_BLACK;

    if (k == cat_sel)
      gfxRoundFill(p_fb, x + 6, yy, w - 12, ih - 2, GFX_BLACK);
    gfxText(p_fb, x + 16, yy + 3, GFX_FONT_TEXT, c, filter_name[k]);
    snprintf(buf, sizeof(buf), "%d", k == FILTER_ALL ? gameCount() : secCount((sec_t)(k - 1)));
    gfxText(p_fb, x + w - 20 - gfxTextWidth(GFX_FONT_TEXT, buf), yy + 3, GFX_FONT_TEXT, c, buf);
  }

  static const char *const hints[] = {"▲▼", "고르기", "A", "이동", "B", "닫기", NULL};
  drawHintsOver(hints);
}

static void draw(void)
{
  const char *menu_items[MENU_CNT] = {"설정", "정보"};

  char        title[32];

  const char *name = filter_name[filter];                // 거르면 그 분류 이름

  if (filter == FILTER_ALL)                            // 전체: 구역이 나뉘었으면 커서가 있는 분류 (머리줄이 스크롤돼 안 보여도)
  {
    bool is_head = row_cnt > 0 && rows[0] < 0;

    if (!is_head || vis_cnt == 0) name = "MONO42";
    else if (head_sel != 0)       name = sec_name[headSec(head_sel)];
    else                          name = sec_name[secOf(visInfo(sel))];
  }
  snprintf(title, sizeof(title), "%s", inputIsGrab() ? "Studio 컨트롤러" : name);   // 기기 버튼이 PC 로만 가면 (63)
  gfxClear(p_fb, GFX_WHITE);
  drawStatus(title);
  if (page == PAGE_SETTINGS)
  {
    drawSettings();
  }
  else
  {
    if (vis_cnt == 0)        drawEmpty();
    else                     drawListView();
    if (page == PAGE_MENU)
      drawMenuBox("메뉴", menu_items, MENU_CNT, menu_sel);
    else if (page == PAGE_MANAGE)   drawManage();
    else if (page == PAGE_GAMEINFO) drawGameInfo();
    else if (page == PAGE_CONFIRM)  drawConfirm();
    else if (page == PAGE_BUSY)     drawSideMessage(mg_item.title, "지우는 중...", false);
    else if (page == PAGE_RESULT)   drawSideMessage(mg_item.title, result_msg, true);
    else if (page == PAGE_CATEGORY) drawCategory();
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

static sec_t headSec(int k)
{
  return (sec_t)(-1 - k);
}

static bool foldIs(sec_t sec)
{
  return (fold_bits >> sec) & 1;
}

// 목록 보기 커서가 선 줄 (머리줄 또는 고른 게임)
static int curRow(void)
{
  for (int r = 0; r < row_cnt; r++)
  {
    if (head_sel != 0 ? rows[r] == head_sel : rows[r] == sel)
      return r;
  }
  return 0;
}

// 커서를 맞춘다: 머리줄이 없으면 게임에, 고른 게임이 접혀 안 보이면 그 구역 머리줄에
static void cursorFix(void)
{
  bool is_head = row_cnt > 0 && rows[0] < 0;

  if (!is_head)
    head_sel = 0;
  else if (head_sel == 0 && vis_cnt > 0 && foldIs(secOf(visInfo(sel))))
    head_sel = ROW_HEAD(secOf(visInfo(sel)));
}

// 고른 줄이 보이게 (구역 첫 게임이면 위의 머리줄까지)
static void listScroll(void)
{
  int r = curRow();

  if (r > 0 && rows[r - 1] < 0 && r - 1 < list_top)
    list_top = r - 1;
  if (r < list_top)
    list_top = r;
  if (r >= list_top + LIST_ROWS)
    list_top = r - LIST_ROWS + 1;
  list_top = constrain(list_top, 0, cmax(row_cnt - LIST_ROWS, 0));
}

static void selSet(int p)
{
  sel = p;
  if (sel >= 0 && sel < vis_cnt)
  {
    snprintf(sel_id, sizeof(sel_id), "%s", visInfo(sel)->id);
    snprintf(sec_last[secOf(visInfo(sel))], sizeof(sec_last[0]), "%s", sel_id);
  }
  listScroll();
}

// ◀▶: 이전 · 다음 분류로 (이어짐). 그 분류에서 마지막으로 고른 게임, 없으면 첫 게임. 접힌 분류면 머리줄에
static void secJump(int d)
{
  sec_t cur, w;
  int   first[SEC_CNT], last = -1;

  if (vis_cnt == 0)
    return;
  for (int k = 0; k < SEC_CNT; k++)
    first[k] = -1;
  for (int p = 0; p < vis_cnt; p++)
  {
    sec_t k = secOf(visInfo(p));
    if (first[k] < 0)
      first[k] = p;
  }
  cur = head_sel != 0 ? headSec(head_sel) : secOf(visInfo(sel));
  w   = cur;
  do
  {
    w = (sec_t)((w + (d > 0 ? 1 : SEC_CNT - 1)) % SEC_CNT);
  } while (first[w] < 0 && w != cur);
  if (w == cur)
    return;                                            // 분류가 하나뿐
  for (int p = first[w]; p < vis_cnt && secOf(visInfo(p)) == w; p++)
  {
    if (strcmp(visInfo(p)->id, sec_last[w]) == 0)
    {
      last = p;
      break;
    }
  }
  head_sel = 0;
  selSet(last >= 0 ? last : first[w]);
  cursorFix();
  listScroll();
}

// 목록 보기: 머리줄까지 줄 단위로 (맨 위 ↔ 맨 아래 이어짐)
static void listMove(int d)
{
  int r;

  if (row_cnt == 0)
    return;
  r = (curRow() + d + row_cnt) % row_cnt;
  if (rows[r] < 0)
  {
    head_sel = rows[r];
    listScroll();
  }
  else
  {
    head_sel = 0;
    selSet(rows[r]);
  }
}

// 보이는 게임 · 목록 줄을 다시 (목록 · 거르기가 바뀌었을 때). 고른 게임은 id 로 다시 찾는다
static void visBuild(void)
{
  int  n       = gameCount();
  bool is_head = filter == FILTER_ALL && gameCount() > gameCountWhere(GAME_BUILTIN);   // 내장 밖 게임이 있을 때만 구역을 나눈다
  int  pre_w   = -1;
  int  found   = -1;

  vis_cnt = 0;
  row_cnt = 0;
  for (int i = 0; i < n && vis_cnt < VIS_MAX; i++)
  {
    const game_info_t *g = gameGetInfo(i);

    sec_t sec = secOf(g);

    if (filter != FILTER_ALL && (int)sec != (int)filter - 1)
      continue;
    if (is_head && (int)sec != pre_w)
      rows[row_cnt++] = (int8_t)ROW_HEAD(sec);
    pre_w = sec;
    if (strcmp(g->id, sel_id) == 0)
      found = vis_cnt;
    if (!is_head || !foldIs(sec))                      // 접은 구역은 목록 보기 줄에서만 뺀다
      rows[row_cnt++] = (int8_t)vis_cnt;
    vis[vis_cnt++]  = i;
  }
  if (found >= 0)
    sel = found;                                       // 찾지 못하면 자리는 그대로 (sel_id 도 둔다 — 다시 꽂으면 돌아온다)
  sel = constrain(sel, 0, cmax(vis_cnt - 1, 0));
  if (found >= 0 || sel_id[0] == 0)
    selSet(sel);
  cursorFix();
  listScroll();
  list_gen = gameListGen();
}

static void foldToggle(sec_t w)
{
  uint8_t b;

  fold_bits ^= 1 << w;
  b = fold_bits;
  if (!nvsSet(FOLD_NVS_NAME, &b, sizeof(b)))
    logPrintf("[E_] launcher fold save\n");
  visBuild();
}

static void filterSet(filter_t f)
{
  uint8_t b = (uint8_t)f;

  filter   = f;
  list_gen = 0xFFFFFFFF;                               // 다음 update 에서 visBuild
  if (!nvsSet(FILTER_NVS_NAME, &b, sizeof(b)))
    logPrintf("[E_] launcher filter save\n");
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

// 관리 상자를 연다: 지금 고른 게임의 칸을 읽고 (SD 폴더 크기를 세서 수 ms), 할 수 있는 항목만 (64)
static void manageOpen(void)
{
  if (vis_cnt == 0 || head_sel != 0 || !gameItem(vis[sel], &mg_item))
    return;
  mg_cnt = 0;
  mg_acts[mg_cnt++] = MG_INFO;
  if (mg_item.save_size >= 0)
    mg_acts[mg_cnt++] = MG_SAVE_DEL;
  if (mg_item.where != GAME_BUILTIN)
    mg_acts[mg_cnt++] = MG_GAME_DEL;
  mg_acts[mg_cnt++] = MG_CLOSE;
  mg_sel = 0;
  page   = PAGE_MANAGE;
}

static void confirmOpen(bool save)
{
  cf_save = save;
  cf_cnt  = 0;
  if (save)
    cf_acts[cf_cnt++] = CF_SAVE;
  else
  {
    cf_acts[cf_cnt++] = CF_ALL;
    if (mg_item.save_size >= 0 && mg_item.where != GAME_RAM)
      cf_acts[cf_cnt++] = CF_KEEP_SAVE;
  }
  cf_acts[cf_cnt++] = CF_CANCEL;
  cf_sel = cf_cnt - 1;                                 // 처음 자리는 「취소」 — 잘못 눌러 지우지 않게
  page   = PAGE_CONFIRM;
}

static void removeStart(cf_act_t act)
{
  if (!cmdFileRemoveStart(&mg_item, act == CF_SAVE, act == CF_KEEP_SAVE))
  {
    snprintf(result_msg, sizeof(result_msg), "다른 지우기가 진행 중입니다");
    page = PAGE_RESULT;
    return;
  }
  page = PAGE_BUSY;
}

// 지우기가 끝났는지 (launcherUpdate 가 부른다)
static void removePoll(void)
{
  uint16_t err;

  if (page != PAGE_BUSY || !cmdFileRemoveDone(&err))
    return;
  is_dirty = true;
  if (err == CMD_OK)
  {
    page = PAGE_HOME;                                  // 목록은 다시 읽혀 gen 이 바뀌면 visBuild 가 맞춘다
    return;
  }
  snprintf(result_msg, sizeof(result_msg), "%s (0x%04X)",
           err == ERR_FILE_NO_SD ? "SD 카드가 없습니다" : err == ERR_FILE_GAME_RUNNING ? "게임이 도는 중입니다" :
           err == ERR_FILE_BUILTIN ? "내장 게임은 지울 수 없습니다" : "지우지 못했습니다", err);
  page = PAGE_RESULT;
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
      if (key & (1 << BTN_SELECT))                     // 분류 팝업: 커서는 지금 목록 커서가 있는 분류에서
      {
        page    = PAGE_CATEGORY;
        cat_sel = filter;
        if (filter == FILTER_ALL && row_cnt > 0 && rows[0] < 0 && vis_cnt > 0)
          cat_sel = 1 + (head_sel != 0 ? headSec(head_sel) : secOf(visInfo(sel)));   // filter_t = sec_t + 1
        break;
      }
      if (vis_cnt == 0)
        break;
      if (key & ((1 << BTN_LEFT) | (1 << BTN_RIGHT)))  // 목록 안에서 이전 · 다음 분류로
      {
        secJump((key & (1 << BTN_LEFT)) ? -1 : +1);
        break;
      }
      if (key & (1 << BTN_B))
      {
        manageOpen();                                  // 게임 관리 (64)
        break;
      }
      if (head_sel != 0 && (key & (1 << BTN_A)))
      {
        foldToggle(headSec(head_sel));
        break;
      }
      if (key & (1 << BTN_A))
      {
        // 불러오기 (CUBE 0.8 초) 동안 멈춘 것처럼 보이지 않게 팝업을 먼저 보낸다.
        // 게임 스레드는 launcherSetEnable(false) 에서 이 전송이 끝나길 기다리고, 첫 프레임이 이 화면을 덮는다
        is_dirty = false;
        if (!gameIsRunning())
        {
          drawLoading(visInfo(sel)->title);
          st7305Write(p_fb);
          if (gameRun(vis[sel]))
            soundStart();
          else
            is_dirty = true;                             // 바빴다 (측정 중) — 다시 그려 팝업을 지운다
        }
        break;
      }
      if (key & (1 << BTN_UP))   listMove(-1);
      if (key & (1 << BTN_DOWN)) listMove(+1);
      break;

    case PAGE_CATEGORY:
      if (key & ((1 << BTN_B) | (1 << BTN_SELECT))) { page = PAGE_HOME; break; }
      if (key & (1 << BTN_UP))   cat_sel = (cat_sel + FILTER_CNT - 1) % FILTER_CNT;
      if (key & (1 << BTN_DOWN)) cat_sel = (cat_sel + 1) % FILTER_CNT;
      if (key & (1 << BTN_A))
      {
        filterSet((filter_t)cat_sel);
        page = PAGE_HOME;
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

    case PAGE_MANAGE:
      if (key & ((1 << BTN_B) | (1 << BTN_LEFT))) { page = PAGE_HOME; break; }
      if (key & (1 << BTN_UP))   mg_sel = (mg_sel + mg_cnt - 1) % mg_cnt;
      if (key & (1 << BTN_DOWN)) mg_sel = (mg_sel + 1) % mg_cnt;
      if (key & (1 << BTN_A))
      {
        switch (mg_acts[mg_sel])
        {
          case MG_INFO:     page = PAGE_GAMEINFO; break;
          case MG_SAVE_DEL: confirmOpen(true);    break;
          case MG_GAME_DEL: confirmOpen(false);   break;
          default:          page = PAGE_HOME;     break;
        }
      }
      break;

    case PAGE_GAMEINFO:
      if (key & ((1 << BTN_B) | (1 << BTN_A) | (1 << BTN_LEFT))) page = PAGE_MANAGE;
      break;

    case PAGE_CONFIRM:
      if (key & (1 << BTN_B))    { page = PAGE_MANAGE; break; }
      if (key & (1 << BTN_UP))   cf_sel = (cf_sel + cf_cnt - 1) % cf_cnt;
      if (key & (1 << BTN_DOWN)) cf_sel = (cf_sel + 1) % cf_cnt;
      if (key & (1 << BTN_A))
      {
        if (cf_acts[cf_sel] == CF_CANCEL) page = PAGE_MANAGE;
        else                              removeStart(cf_acts[cf_sel]);
      }
      break;

    case PAGE_BUSY:
      is_dirty = false;                                // 끝날 때까지 키는 받지 않는다
      break;

    case PAGE_RESULT:
      if (key & ((1 << BTN_A) | (1 << BTN_B))) page = PAGE_HOME;
      break;

    case PAGE_SETTINGS:
      if (key & (1 << BTN_B))    { page = PAGE_HOME; break; }
      if (key & (1 << BTN_UP))   set_sel = (set_sel + SET_CNT - 1) % SET_CNT;
      if (key & (1 << BTN_DOWN)) set_sel = (set_sel + 1) % SET_CNT;
      if (key & ((1 << BTN_LEFT) | (1 << BTN_RIGHT) | (1 << BTN_A)))
      {
        int d = (key & (1 << BTN_LEFT)) ? -1 : +1;
        volumeAdjust(d * 5);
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

// 표지가 생기면 다시 그린다: 보이는 게임 중 표지가 있는 것의 지문
static uint32_t coverMask(void)
{
  uint32_t m = 0;

  for (int p = 0; p < vis_cnt; p++)
  {
    if (gameGetCover(vis[p]) != NULL)
      m = ((m << 5) | (m >> 27)) ^ (uint32_t)(vis[p] + 1);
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

  // SD 를 꽂고 빼면 게임 스레드에 다시 읽게 한다 (처음 한 번은 게임 스레드가 스스로)
  bool sd = storageIsReady();
  if (sd != pre_sd)
  {
    pre_sd = sd;
    gameRescan();
  }
  if (gameListGen() != list_gen)
  {
    visBuild();
    is_dirty = true;
  }

  handleKeys(readKeys());
  removePoll();
  volumeSave();
  if (page == PAGE_INFO || gameIsRunning() || gameIsBenchRunning())   // 벤치도 게임처럼 — 재는 동안 코어 0 이 캐시를 덜 밀어낸다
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
  {
    gameListLock();                                    // 그리는 동안 목록이 바뀌지 않게 (다시 읽기는 바꾸는 순간만 잠근다)
    launcherUpdate();
    gameListUnlock();
  }
  is_drawing = false;
}




#if CLI_USE(HW_ST7305)
void cliCmd(cli_args_t *args)
{
  static const char *const page_name[] = {"home", "menu", "settings", "info", "manage", "gameinfo", "confirm", "busy", "result", "category"};

  if (args->argc == 1 && args->isStr(0, "info"))
  {
    cliPrintf("enable   : %s\n", is_enable ? "on" : "off");
    cliPrintf("page     : %s, filter %s\n", page_name[page],
              filter == FILTER_ALL ? "all" : filter == FILTER_BUILTIN ? "fw" : filter == FILTER_FLASH ? "flash" :
              filter == FILTER_SD ? "sd" : "gb");
    gameListLock();
    cliPrintf("game     : %d / %d %s (all %d, list gen %d)\n", sel + 1, vis_cnt, vis_cnt ? visInfo(sel)->id : "-",
              gameCount(), (int)list_gen);
    gameListUnlock();
    cliPrintf("covers   : 0x%X\n", (unsigned)coverMask());
    cliPrintf("draw     : %d times, last %d us\n", (int)draw_cnt, (int)draw_us);
    cliPrintf("studio   : %s (ping)\n", studioIsConnect() ? "connected" : "-");
    return;
  }
  if (args->argc == 2 && args->isStr(0, "filter"))
  {
    filterSet(args->isStr(1, "fw") ? FILTER_BUILTIN : args->isStr(1, "flash") ? FILTER_FLASH : args->isStr(1, "sd") ? FILTER_SD :
              args->isStr(1, "gb") ? FILTER_GB : FILTER_ALL);
    is_dirty = true;
    cliPrintf("filter %s\n", filter_name[filter]);
    return;
  }
  cliPrintf("launcher info\n");
  cliPrintf("launcher filter all|fw|flash|sd|gb\n");
}
#endif

#else
void launcherSetEnable(bool enable) { (void)enable; }
bool launcherGetEnable(void) { return false; }
#endif
