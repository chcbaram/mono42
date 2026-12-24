#include "ui/quick/quick.h"
#include "ui/gfx/icon.h"
#include "module.h"
#include "service/input/input.h"
#include "service/rf/rf.h"
#include "service/rf/rf_link.h"
#include "service/rf/rf_peer.h"
#include "touch.h"


#ifdef _USE_HW_ST7305

#define TOP             20                        // 상태줄 아래에서 나온다
#define PANEL_H         128
#define ROW_H           44
#define ROW_Y(k)        (6 + (k) * (ROW_H + 4))   // 창 안의 자리
#define ROW_X           8
#define ROW_W           (GFX_W - ROW_X * 2)
#define GRIP_Y          (PANEL_H - 24)            // 이 아래는 손잡이

#define MUTE_X1         66                        // 스피커 단추 오른쪽 끝
#define BAR_X           84
#define BAR_LEN         240
#define SW_W            48
#define SW_X            (GFX_W - 24 - SW_W)

#define PULL_Y          26                        // 여기서 시작해 내려오면 연다
#define MOVE_MIN        6                         // 이보다 적게 움직이면 누른 것
#define PUSH_MIN        16                        // 위로 이만큼 쓸면 닫기
#define TOUCH_MS        16
#define ANIM_MS         25
#define VOLUME_STEP     5
#define VOLUME_SAVE_MS  3000                      // 볼륨은 조용해진 뒤 한 번만 저장 (33)

typedef enum { DRAG_NONE = 0, DRAG_PULL, DRAG_PUSH, DRAG_VOLUME, DRAG_MUTE, DRAG_RADIO, DRAG_OUT, DRAG_IGNORE } drag_t;
enum { ROW_VOLUME = 0, ROW_RADIO, ROW_CNT };


static bool quickModuleInit(void);
#if CLI_USE(HW_ST7305)
static void cliCmd(cli_args_t *args);
#endif

MODULE_DEF(quick)
{
  .name     = "quick",
  .priority = MODULE_PRI_NORMAL,
  .init     = quickModuleInit,
};

static struct
{
  int      pos;                                   // 내려온 높이 0 ~ PANEL_H
  int      target;
  drag_t   drag;
  bool     is_down;
  bool     is_moved;
  int      pull_min;                              // DRAG_PULL: 이만큼 내려와야 창이 나온다
  bool     is_pulled;
  int      x, y;                                  // 지금 (뗐으면 마지막) 자리
  int      sx, sy;                                // 누른 자리
  int      sel;                                   // 버튼으로 고른 줄, 터치로 쓰면 -1
  int      mute_vol;                              // 음소거 풀 때 돌아갈 값
  bool     is_volume_dirty;
  uint32_t volume_ms;
  uint32_t touch_ms;
  uint32_t anim_ms;
  int      radio_pre;                             // 마지막으로 그린 무선 상태

  // CLI 로 넣은 쓸기 (quick swipe)
  volatile bool inj_on;
  int      inj_x0, inj_y0, inj_x1, inj_y1;
  uint32_t inj_t0, inj_ms;
} q PSRAM_BSS;




bool quickModuleInit(void)
{
  memset(&q, 0, sizeof(q));
  q.sel = -1;
#if CLI_USE(HW_ST7305)
  cliAdd("quick", cliCmd);
#endif
  return true;
}

//-- 무선
//
typedef enum { RADIO_NONE = 0, RADIO_FLASHING, RADIO_OLD, RADIO_PEER, RADIO_OFF, RADIO_WAIT, RADIO_OPEN } radio_t;

static radio_t radioGet(void)
{
  rf_info_t info;
  uint8_t   st = rfGetInfo(&info);

  if (st == 3)
    return RADIO_FLASHING;
  if (st != 1)
    return RADIO_NONE;
  if ((info.caps & RF_CAP_STUDIO) == 0)
    return RADIO_OLD;
  if (rfPeerState() != RF_LINK_OFF)
    return RADIO_PEER;                            // 다른 기기와 잇는 동안 PC 쪽은 꺼져 있다 (68). 여기서 켜면 무선을 나눠 쓴다
  return !rfLinkIsOn() ? RADIO_OFF : rfLinkIsOpen() ? RADIO_OPEN : RADIO_WAIT;
}

static bool radioCanSet(radio_t r)
{
  return r >= RADIO_OFF;
}

int quickRadioBars(void)
{
  switch (radioGet())
  {
    case RADIO_WAIT: return 0;
    case RADIO_OPEN: return rfLinkBars();
    default:         return -1;
  }
}

static void radioToggle(void)
{
  if (radioCanSet(radioGet()))
    rfLinkSet(!rfLinkIsOn());
}


//-- 볼륨
//
static void volumeSet(int vol, bool is_beep)
{
  vol = constrain(vol, 0, 100);
  if (vol != i2sGetVolume())
  {
    i2sSetVolume(vol);
    q.is_volume_dirty = true;
  }
  q.volume_ms = millis();
  if (is_beep && vol > 0)
    i2sPlayBeep(880, 100, 60);
}

static void muteToggle(void)
{
  int vol = i2sGetVolume();

  if (vol > 0)
  {
    q.mute_vol = vol;
    volumeSet(0, false);
  }
  else
  {
    volumeSet(q.mute_vol > 0 ? q.mute_vol : 30, true);
  }
}

void quickSave(void)
{
  if (millis() - q.volume_ms >= VOLUME_SAVE_MS && !i2sIsBusy())
    quickSaveNow();
}

void quickSaveNow(void)
{
  if (!q.is_volume_dirty)
    return;
  q.is_volume_dirty = false;
  if (!i2sCfgSave())
    logPrintf("[E_] quick volume save\n");
}


//-- 열고 닫기
//
void quickOpen(void)
{
  q.target = PANEL_H;
  q.sel    = ROW_VOLUME;
}

void quickReset(void)
{
  q.pos  = q.target = 0;
  q.sel  = -1;
  q.drag = q.is_down ? DRAG_IGNORE : DRAG_NONE;   // 누른 채였으면 뗄 때까지 보지 않는다
}

bool quickIsOpen(void)
{
  return q.pos > 0 || q.target > 0;
}

bool quickKeys(uint32_t key)
{
  if (key == 0)
    return false;
  if (key & ((1 << BTN_B) | (1 << BTN_START)))
  {
    q.target = 0;
    return true;
  }
  if (q.sel < 0)                                  // 터치로 열었다 — 첫 버튼은 고르는 줄을 보이기만
  {
    q.sel = ROW_VOLUME;
    return true;
  }
  if (key & (1 << BTN_UP))   q.sel = (q.sel + ROW_CNT - 1) % ROW_CNT;
  if (key & (1 << BTN_DOWN)) q.sel = (q.sel + 1) % ROW_CNT;
  if (key & ((1 << BTN_LEFT) | (1 << BTN_RIGHT)))
  {
    bool is_right = (key & (1 << BTN_RIGHT)) != 0;

    if (q.sel == ROW_VOLUME)
      volumeSet(i2sGetVolume() + (is_right ? VOLUME_STEP : -VOLUME_STEP), true);
    else if (is_right != rfLinkIsOn())
      radioToggle();
  }
  if (key & (1 << BTN_A))
  {
    if (q.sel == ROW_VOLUME) muteToggle();
    else                     radioToggle();
  }
  return true;
}


//-- 터치
//
static void volumeTouch(int x)
{
  int v = (x - BAR_X) * 100 / BAR_LEN;

  v = constrain(v, 0, 100);
  volumeSet((v + VOLUME_STEP / 2) / VOLUME_STEP * VOLUME_STEP, false);
}

static bool touchRead(bool *p_down, int *p_x, int *p_y)
{
  touch_info_t ti;

  if (q.inj_on)
  {
    uint32_t t = millis() - q.inj_t0;

    *p_down = t <= q.inj_ms;
    t       = t > q.inj_ms ? q.inj_ms : t;
    *p_x    = q.inj_x0 + (q.inj_x1 - q.inj_x0) * (int)t / (int)q.inj_ms;
    *p_y    = q.inj_y0 + (q.inj_y1 - q.inj_y0) * (int)t / (int)q.inj_ms;
    if (!*p_down)
      q.inj_on = false;
    return true;
  }
  if (inputIsGrab())                              // 컨트롤러 모드: 실제 터치는 PC 로만 (63)
  {
    *p_down = false;
    return true;
  }
  if (!touchGetInfo(&ti))                         // 실패 = 앞 값 그대로 (34)
    return false;
  *p_down = ti.count > 0;
  if (ti.count > 0)
  {
    *p_x = ti.point[0].x;
    *p_y = ti.point[0].y;
  }
  return true;
}

static drag_t dragPick(void)
{
  int y = q.y - TOP - (q.pos - PANEL_H);          // 창 안의 자리

  if (q.pos == 0)
    return q.pull_min > 0 && q.y < PULL_Y ? DRAG_PULL : DRAG_IGNORE;
  if (q.y >= TOP + q.pos)
    return DRAG_OUT;
  if (y >= GRIP_Y)
    return DRAG_PUSH;
  if (y >= ROW_Y(ROW_RADIO) - 2)
    return DRAG_RADIO;
  return q.x < MUTE_X1 ? DRAG_MUTE : DRAG_VOLUME;
}

static void dragMove(void)
{
  int dy = q.y - q.sy;

  if (abs(dy) >= MOVE_MIN || abs(q.x - q.sx) >= MOVE_MIN)
    q.is_moved = true;
  // 줄에서 시작했어도 위로 쓸면 닫기
  if ((q.drag == DRAG_MUTE || q.drag == DRAG_RADIO || q.drag == DRAG_OUT) && dy <= -PUSH_MIN)
    q.drag = DRAG_PUSH;

  if (q.drag == DRAG_PULL && !q.is_pulled)
  {
    if (dy >= q.pull_min)
      q.is_pulled = true;
    else if (abs(q.x - q.sx) >= MOVE_MIN && abs(q.x - q.sx) > dy)
      q.drag = DRAG_IGNORE;                       // 옆으로 그었다
  }
  if (q.drag == DRAG_PULL && q.is_pulled)
    q.pos = q.target = constrain(q.y - TOP, 0, PANEL_H);
  if (q.drag == DRAG_PUSH && q.is_moved)
    q.pos = q.target = constrain(PANEL_H + dy, 0, PANEL_H);
  if (q.drag == DRAG_VOLUME)
    volumeTouch(q.x);
}

static void dragEnd(void)
{
  switch (q.drag)
  {
    case DRAG_PULL:   q.target = q.pos > PANEL_H / 3 ? PANEL_H : 0;                     break;
    case DRAG_PUSH:   q.target = q.is_moved && q.pos > PANEL_H * 3 / 4 ? PANEL_H : 0;   break;   // 손잡이를 누르기만 해도 닫는다
    case DRAG_VOLUME: volumeSet(i2sGetVolume(), true);                                  break;
    case DRAG_MUTE:   muteToggle();                                                     break;
    case DRAG_RADIO:  radioToggle();                                                    break;
    case DRAG_OUT:    q.target = 0;                                                     break;
    default: break;
  }
  q.drag = DRAG_NONE;
}

bool quickUpdate(int pull_min)
{
  int  pre_pos = q.pos;
  int  pre_vol = i2sGetVolume();
  bool redraw  = false;

  if (millis() - q.touch_ms >= TOUCH_MS)
  {
    bool is_down = q.is_down;

    q.touch_ms = millis();
    if (touchRead(&is_down, &q.x, &q.y))
    {
      if (is_down && !q.is_down)
      {
        q.sx       = q.x;
        q.sy       = q.y;
        q.is_moved  = false;
        q.is_pulled = false;
        q.pull_min  = pull_min;
        q.drag      = dragPick();
        if (q.drag != DRAG_IGNORE && q.sel >= 0)
        {
          q.sel  = -1;
          redraw = true;
        }
      }
      if (is_down)
        dragMove();
      else if (q.is_down)
      {
        dragEnd();
        redraw = quickIsOpen();
      }
      q.is_down = is_down;
    }
  }

  if (q.pos != q.target && millis() - q.anim_ms >= ANIM_MS)
  {
    int d = q.target - q.pos;

    q.anim_ms = millis();
    q.pos    += abs(d) <= 8 ? d : d / 2;          // 갈수록 느리게
    if (q.pos == 0)
      q.sel = -1;
  }

  if (quickIsOpen())
  {
    int r = radioGet() * 8 + quickRadioBars();

    if (r != q.radio_pre)
    {
      q.radio_pre = r;
      redraw      = true;
    }
  }
  return redraw || q.pos != pre_pos || i2sGetVolume() != pre_vol;
}


//-- 그리기
//
static void drawVolume(uint8_t *fb, int y)
{
  int  vol = i2sGetVolume();
  int  w   = BAR_LEN * vol / 100;
  int  by  = y + ROW_H / 2 - 7;
  char buf[8];

  if (vol == 0)                                   // 음소거면 채운 단추
    gfxFill(fb, ROW_X + 6, y + 5, 46, ROW_H - 10, GFX_BLACK);
  gfxRoundFrame(fb, ROW_X + 6, y + 5, 46, ROW_H - 10, 1, 5, GFX_BLACK, GFX_WHITE);
  iconSpeaker(fb, ROW_X + 18, y + ROW_H / 2 - 11, 2, vol == 0 ? GFX_WHITE : GFX_BLACK, vol);

  gfxRect(fb, BAR_X, by, BAR_LEN, 14, 1, GFX_BLACK);
  gfxFill(fb, BAR_X, by, w, 14, GFX_BLACK);
  gfxFill(fb, BAR_X + w - 6, by - 6, 12, 26, GFX_WHITE);                                               // 손잡이
  gfxRoundFill(fb, BAR_X + w - 5, by - 5, 10, 24, GFX_BLACK);
  snprintf(buf, sizeof(buf), "%d", vol);
  gfxText(fb, GFX_W - 26 - gfxTextWidth(GFX_FONT_TEXT, buf), y + ROW_H / 2 - 8, GFX_FONT_TEXT, GFX_BLACK, buf);
}

static void drawRadio(uint8_t *fb, int y)
{
  static const char *const str[] = {"무선 모듈이 답하지 않습니다", "모듈 펌웨어를 쓰는 중", "모듈 업데이트가 필요합니다",
                                    "다른 기기와 연결 중",
                                    "꺼짐", "켜짐 - PC 연결을 기다립니다", "켜짐 - PC 와 연결됨"};
  rf_info_t info;
  char    mac[18];
  radio_t r     = radioGet();
  bool    is_on = r >= RADIO_WAIT;
  int     bars  = quickRadioBars();
  int     sy    = y + ROW_H / 2 - 12;

  iconAntenna(fb, ROW_X + 12, y + ROW_H / 2 - 13, 2, GFX_BLACK, bars < 0 ? 0 : bars);
  gfxText(fb, BAR_X, y + 5, GFX_FONT_TEXT, GFX_BLACK, "무선");
  if (rfGetInfo(&info) == 1)                      // 내 주소 — studio 의 기기 목록 · 다른 기기의 방 목록 (끝 네 자리) 에서 찾게.
  {                                               // 아래 줄 「켜짐 - PC」 의 PC 와 시작을 맞춘다
    snprintf(mac, sizeof(mac), "%02X:%02X:%02X:%02X:%02X:%02X", info.mac[0], info.mac[1], info.mac[2], info.mac[3], info.mac[4], info.mac[5]);
    gfxText(fb, BAR_X + gfxTextWidth(GFX_FONT_TEXT, "켜짐 - "), y + 5, GFX_FONT_TEXT, GFX_BLACK, mac);
  }
  gfxText(fb, BAR_X, y + 23, GFX_FONT_TEXT, GFX_BLACK, str[r]);
  if (!radioCanSet(r))
    return;                                       // 켤 수 없으면 스위치를 그리지 않는다 — 까닭은 글로
  if (is_on)
    gfxRoundFill(fb, SW_X, sy, SW_W, 24, GFX_BLACK);
  gfxRoundFrame(fb, SW_X, sy, SW_W, 24, 2, 6, GFX_BLACK, GFX_WHITE);
  if (is_on) gfxRoundFill(fb, SW_X + SW_W - 22, sy + 4, 18, 16, GFX_WHITE);
  else       gfxRoundFill(fb, SW_X + 4, sy + 4, 18, 16, GFX_BLACK);
}

// 줄을 빗겨 그리지 않고 창 전체를 pos 만큼 내려 그린다. 상태줄 위로 올라간 부분은 상태줄이 덮는다 (부르는 쪽이 나중에)
void quickDraw(uint8_t *fb)
{
  int y0 = TOP + q.pos - PANEL_H;

  if (q.pos <= 0)
    return;
  gfxFill(fb, 0, TOP, GFX_W, q.pos, GFX_WHITE);
  gfxFill(fb, 0, y0 + PANEL_H - 2, GFX_W, 2, GFX_BLACK);
  gfxDither(fb, 0, y0 + PANEL_H, GFX_W, 4);       // 그림자
  gfxRoundFill(fb, GFX_W / 2 - 24, y0 + PANEL_H - 14, 48, 5, GFX_BLACK);

  drawVolume(fb, y0 + ROW_Y(ROW_VOLUME));
  drawRadio(fb, y0 + ROW_Y(ROW_RADIO));
  if (q.sel >= 0)
    gfxRoundFrame(fb, ROW_X, y0 + ROW_Y(q.sel), ROW_W, ROW_H, 2, 6, GFX_BLACK, GFX_WHITE);
}


#if CLI_USE(HW_ST7305)
void cliCmd(cli_args_t *args)
{
  if (args->argc == 1 && args->isStr(0, "info"))
  {
    cliPrintf("pos    : %d / %d, target %d, sel %d\n", q.pos, PANEL_H, q.target, q.sel);
    cliPrintf("touch  : %s %d,%d drag %d\n", q.is_down ? "down" : "up", q.x, q.y, q.drag);
    cliPrintf("volume : %d (before mute %d)\n", i2sGetVolume(), q.mute_vol);
    cliPrintf("radio  : %d, bars %d\n", radioGet(), quickRadioBars());
    return;
  }
  if (args->argc == 6 && args->isStr(0, "swipe"))
  {
    q.inj_x0 = args->getData(1);
    q.inj_y0 = args->getData(2);
    q.inj_x1 = args->getData(3);
    q.inj_y1 = args->getData(4);
    q.inj_ms = cmax(args->getData(5), 1);
    q.inj_t0 = millis();
    q.inj_on = true;
    cliPrintf("OK\n");
    return;
  }
  cliPrintf("quick info\n");
  cliPrintf("quick swipe x0 y0 x1 y1 ms : fake finger (launcher, or the window only in a game)\n");
}
#endif

#endif
