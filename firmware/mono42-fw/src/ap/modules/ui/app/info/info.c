#include "module.h"
#include "ui/logo/logo.h"
#include "ui/app/info/info.h"
#include "service/vibrator/vibrator.h"
#include "service/storage/storage.h"
#include "service/asset/asset.h"
#include "service/rf/rf.h"
#include "lcd/lcd_fonts.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hardware/clocks.h"
#include "hardware/regs/addressmap.h"


#ifdef _USE_HW_ST7305


/*
 * info — 부팅 뒤 기본 화면: 기기 정보 · 버튼 · 터치 입력 (31, 터치 34)
 *
 * 로고가 끝나면 시작한다. 바뀐 것 (버튼, 터치 — 20 ms 마다 읽는다, 1 초마다 값) 이 있을 때만 다시 그린다.
 * 터치한 자리에는 십자를 그린다.
 *
 * 탭 두 개 — SELECT 를 누르거나 탭을 터치하면 바뀐다 (34)
 *   INFO : 기기 정보 · 버튼 · 터치. 기능이 늘면 info_items[] 에 줄을 더한다 (이름 + 값을 쓰는 함수)
 *   CHIP : 칩마다 한 줄 (chip_items[]), 0.2 초마다. OK 는 부팅 때 결과가 아니라 지금 값이 오는지로 정한다.
 *          스스로 확인할 길이 없는 것은 '-'.
 *   FLASH: 플래시 배치 (02-memory-map) 와 자리마다 쓴 양. A = 자산 CRC 검사 (약 0.15 초)
 *          소리: B = 짧은 삑, 위아래 = 음량 (5 씩, 바꾸면 삑. 3 초 조용하면 저장)
 *          진동 모터: A 또는 MOTOR 줄 터치 = 돌리기, 좌우 = 세기 (약한 세기에서 도는지 본다)
 *
 * 그리기는 이 파일 안의 작은 1비트 도우미 (점 · 네모 · 글자) 로 한다.
 * 그리기 API (이 LCD 전용 lcd.c) 는 런처 (52) 때 들인다 — 그때 이 도우미를 걷어낸다.
 * 글꼴은 공용 lcd/lcd_fonts.h 그대로.
 *
 * CLI `info off` 면 화면을 건드리지 않는다 (`st7305 pattern` 등을 볼 때).
 */


typedef struct
{
  const char *name;
  void      (*func)(char *buf, uint32_t len);
} info_item_t;


typedef enum
{
  TAB_INFO,
  TAB_CHIP,
  TAB_FLASH,

  TAB_MAX
} info_tab_t;

typedef enum
{
  CHIP_NONE,                                  // 확인할 길이 없거나 아직 드라이버가 없다
  CHIP_OK,
  CHIP_FAIL,
} chip_state_t;

typedef struct
{
  const char   *name;
  const char   *kind;
  chip_state_t (*func)(char *buf, uint32_t len);
} chip_item_t;


static bool infoModuleInit(void);
static void infoModuleUpdate(void const *arg);
static void infoDraw(void);
static void infoUpdate(void);
#if CLI_USE(HW_ST7305)
static void cliCmd(cli_args_t *args);
#endif

static void itemFirm(char *buf, uint32_t len);
static void itemCpu(char *buf, uint32_t len);
static void itemTemp(char *buf, uint32_t len);
static void itemPsram(char *buf, uint32_t len);
static void itemLcd(char *buf, uint32_t len);
static void itemUsb(char *buf, uint32_t len);
static void itemGpio(char *buf, uint32_t len);
static void itemImu(char *buf, uint32_t len);
static void itemTouch(char *buf, uint32_t len);
static void itemUptime(char *buf, uint32_t len);

static const info_item_t info_items[] =
{
  {"FW",     itemFirm},
  {"CPU",    itemCpu},
  {"TEMP",   itemTemp},
  {"PSRAM",  itemPsram},
  {"LCD",    itemLcd},
  {"USB",    itemUsb},
  {"GPIO",   itemGpio},
  {"IMU",    itemImu},
  {"TOUCH",  itemTouch},
  {"UPTIME", itemUptime},
};

static chip_state_t chipMcu(char *buf, uint32_t len);
static chip_state_t chipFlash(char *buf, uint32_t len);
static chip_state_t chipPsram(char *buf, uint32_t len);
static chip_state_t chipLcd(char *buf, uint32_t len);
static chip_state_t chipTouch(char *buf, uint32_t len);
static chip_state_t chipImu(char *buf, uint32_t len);
static chip_state_t chipRtc(char *buf, uint32_t len);
static chip_state_t chipGauge(char *buf, uint32_t len);
static chip_state_t chipCharger(char *buf, uint32_t len);
static chip_state_t chipMotor(char *buf, uint32_t len);
static chip_state_t chipSd(char *buf, uint32_t len);
static chip_state_t chipAmp(char *buf, uint32_t len);
static chip_state_t chipBle(char *buf, uint32_t len);

static const chip_item_t chip_items[] =
{
  {"RP2350B",  "MCU",    chipMcu},
  {"W25Q128",  "FLASH",  chipFlash},
  {"APS6404L", "PSRAM",  chipPsram},
  {"ST7305",   "LCD",    chipLcd},
  {"FT3269",   "TOUCH",  chipTouch},
  {"LSM6DS3",  "IMU",    chipImu},
  {"RV-8803",  "RTC",    chipRtc},
  {"MAX17048", "GAUGE",  chipGauge},
  {"TP4056",   "CHARGE", chipCharger},
  {"LCM1027",  "MOTOR",  chipMotor},
  {"microSD",  "SD",     chipSd},
  {"MAX98357", "AUDIO",  chipAmp},
  {"nRF52840", "BLE",    chipBle},
};

#define CHIP_ITEM_CNT   (sizeof(chip_items) / sizeof(chip_items[0]))
#define CHIP_ITEM_Y     54
#define CHIP_ITEM_H     16
#define CHIP_FOOT_Y     280

_Static_assert(CHIP_ITEM_Y + CHIP_ITEM_CNT * CHIP_ITEM_H <= CHIP_FOOT_Y - 8, "chip_items overlap the footer");

// 탭 (제목 줄 가운데)
#define TAB_X           116
#define TAB_Y           12
#define TAB_W           46
#define TAB_H           24
#define TAB_GAP         4

// 배치 (y). 정보 줄이 늘어 버튼 영역을 침범하면 빌드가 멈춘다
#define INFO_ITEM_CNT   (sizeof(info_items) / sizeof(info_items[0]))
#define INFO_ITEM_Y     50
#define INFO_ITEM_H     12                        // 글꼴 07x10 + 2
#define INFO_BTN_Y      182                       // 버튼 제목. 구분선은 8 위

_Static_assert(INFO_ITEM_Y + INFO_ITEM_CNT * INFO_ITEM_H <= INFO_BTN_Y - 8, "info_items overlap the button area");

MODULE_DEF(info)
{
  .name     = "info",
  .priority = MODULE_PRI_NORMAL,
  .init     = infoModuleInit,
  .update   = infoModuleUpdate,
};

static volatile bool is_enable  = false;      // 런처의 START 메뉴 → 정보 (52). CLI `info on` 도 된다
static volatile bool is_drawing = false;     // infoModuleUpdate 안 (화면을 쓰는 중일 수 있다)
static bool     is_started = false;
static uint8_t *p_fb       = NULL;
static uint32_t pre_btn    = 0xFFFFFFFF;
static uint32_t pre_ms     = 0;
static uint32_t draw_cnt   = 0;
static uint32_t draw_us    = 0;
static touch_info_t touch;                   // 마지막으로 읽은 터치 (화면 좌표)
static uint32_t touch_ms   = 0;
static info_tab_t tab      = TAB_INFO;
static int      motor_power = 255;            // CHIP 탭의 진동 시험 세기
static bool     is_volume_dirty = false;      // 음량을 바꾸고 아직 저장하지 않았다
static uint32_t sound_ms   = 0;               // 마지막으로 삑 소리를 낸 때
static int8_t   asset_ok   = -1;              // FLASH 탭 A: -1 아직, 0 FAIL, 1 OK
static uint32_t asset_crc  = 0;




bool infoModuleInit(void)
{
#if CLI_USE(HW_ST7305)
  cliAdd("info", cliCmd);
#endif
  return true;
}

static void motorRun(void)
{
  vibratorOn((uint8_t)motor_power, 500);
}

// 32 · 64 · … · 224 · 255
static void motorAdjust(int step)
{
  int level = constrain((motor_power + 1) / 32 + step, 1, 8);

  motor_power = cmin(level * 32, 255);
}

// 짧은 삑. 이 동안 화면은 멈춘다 (약 0.1 초)
static void soundBeep(void)
{
  i2sPlayBeep(880, 100, 80);
  sound_ms = millis();
}

static void volumeAdjust(int step)
{
  int16_t pre = i2sGetVolume();

  i2sSetVolume(pre + step);
  if (i2sGetVolume() != pre)
    is_volume_dirty = true;
  soundBeep();
}

// 누를 때마다 저장하지 않는다. 플래시를 지우는 50 ms 동안 소리가 튀므로 조용해진 뒤 한 번만 (33)
static void volumeSave(void)
{
  if (!is_volume_dirty || millis() - sound_ms < 3000 || i2sIsBusy())
    return;

  is_volume_dirty = false;
  if (!i2sCfgSave())
    logPrintf("[E_] info volume save\n");
}

// 탭이나 MOTOR 줄을 눌렀을 때. 탭은 손가락에 맞게 위아래로 넉넉히 받는다
static bool infoTouch(int x, int y)
{
  if (tab == TAB_CHIP && y >= CHIP_ITEM_Y)
  {
    uint32_t i = (uint32_t)(y - CHIP_ITEM_Y + 2) / CHIP_ITEM_H;

    if (i < CHIP_ITEM_CNT && chip_items[i].func == chipMotor)
      motorRun();
    return false;
  }
  if (y >= 46 || x < TAB_X)
    return false;

  int i = (x - TAB_X) / (TAB_W + TAB_GAP);
  if (i >= TAB_MAX)
    return false;

  tab = (info_tab_t)i;
  return true;
}

void infoModuleUpdate(void const *arg)
{
  (void)arg;

  if (!is_enable || logoIsPlaying() || !st7305IsInit())
    return;
  is_drawing = true;
  __dmb();
  if (!is_enable)                                  // infoSetEnable(false) 와 엇갈렸다
  {
    is_drawing = false;
    return;
  }
  infoUpdate();
  is_drawing = false;
}

void infoSetEnable(bool enable)
{
  is_enable = enable;
  __dmb();
  pre_btn = 0xFFFFFFFF;
  while (!enable && is_drawing)                    // 그리던 것 (최대 약 0.1 초, 삑) 이 끝날 때까지
    delay(1);
  if (!enable)
    st7305WaitDone(100);
}

bool infoGetEnable(void)
{
  return is_enable;
}

static void infoUpdate(void)
{

  if (p_fb == NULL)
  {
    p_fb = memMalloc(ST7305_FB_SIZE);             // PSRAM (SRAM 은 Lua 힙에 쓴다, 52)
    if (p_fb == NULL)
      return;
    is_started = true;
    pre_btn    = 0xFFFFFFFF;
  }

  bool redraw = false;
  if (millis() - touch_ms >= 20)
  {
    touch_info_t cur;

    touch_ms = millis();
    // 읽기에 실패하면 앞 값을 그대로 둔다 (실패 = 뗌 으로 보면 십자가 깜빡인다)
    if (touchGetInfo(&cur) &&
        (cur.count != touch.count ||
         (cur.count > 0 && memcmp(cur.point, touch.point, sizeof(touch_point_t) * cur.count) != 0)))
    {
      if (touch.count == 0 && cur.count > 0)
        redraw |= infoTouch(cur.point[0].x, cur.point[0].y);
      touch  = cur;
      redraw = true;
    }
  }

  uint32_t btn = buttonGetData();
  uint32_t pressed = btn & ~pre_btn;                // 막 눌린 것 (처음에는 pre_btn 이 모두 1 이라 없다)
  if (pressed & (1 << BTN_SELECT))
    tab = (tab + 1) % TAB_MAX;
  if (tab == TAB_CHIP)
  {
    if (pressed & (1 << BTN_LEFT))  motorAdjust(-1);
    if (pressed & (1 << BTN_RIGHT)) motorAdjust(+1);
    if (pressed & (1 << BTN_A))     motorRun();
    if (pressed & (1 << BTN_UP))    volumeAdjust(+5);
    if (pressed & (1 << BTN_DOWN))  volumeAdjust(-5);
  }
  if (tab == TAB_FLASH && (pressed & (1 << BTN_A)))
    asset_ok = assetCheck(&asset_crc) ? 1 : 0;
  volumeSave();

  if (btn == pre_btn && !redraw && millis() - pre_ms < (tab == TAB_CHIP ? 200 : 1000))
    return;

  pre_btn = btn;
  pre_ms  = millis();

  uint32_t t0 = micros();
  infoDraw();
  draw_us = micros() - t0;
  st7305Write(p_fb);
  draw_cnt++;
}


//-- 1비트 그리기 (1 = 검정)
//
static void fbPixel(int x, int y, bool black)
{
  if (x < 0 || y < 0 || x >= ST7305_WIDTH || y >= ST7305_HEIGHT)
    return;
  uint8_t *p = &p_fb[y * ST7305_FB_STRIDE + (x >> 3)];
  uint8_t  m = 0x80 >> (x & 7);
  if (black) *p |= m;
  else       *p &= ~m;
}

static void fbFill(int x, int y, int w, int h, bool black)
{
  for (int j = 0; j < h; j++)
    for (int i = 0; i < w; i++)
      fbPixel(x + i, y + j, black);
}

static void fbRect(int x, int y, int w, int h)
{
  fbFill(x, y, w, 1, true);
  fbFill(x, y + h - 1, w, 1, true);
  fbFill(x, y, 1, h, true);
  fbFill(x + w - 1, y, 1, h, true);
}

// 글자 — 돌려주는 값은 다음 x
static int fbText(int x, int y, const lcd_font_t *p_font, bool black, const char *fmt, ...)
{
  char    buf[64];
  va_list ap;

  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);

  for (const char *p = buf; *p != 0; p++)
  {
    char c = *p;
    if (c < ' ' || c > '~')
      c = '?';

    const uint16_t *p_glyph = &p_font->data[(c - ' ') * p_font->height];
    for (int j = 0; j < p_font->height; j++)
    {
      uint16_t row = p_glyph[j];
      for (int i = 0; i < p_font->width; i++)
      {
        if (row & (0x8000 >> i))
          fbPixel(x + i, y + j, black);
      }
    }
    x += p_font->width;
  }
  return x;
}

// 버튼 하나: 네모 + 이름, 누르면 채우고 글자를 흰색으로
static void drawButton(int x, int y, int w, int h, uint8_t ch, const char *label)
{
  bool pressed = buttonGetPressed(ch);
  int  tw      = (int)strlen(label) * font_07x10.width;

  if (pressed)
    fbFill(x, y, w, h, true);
  else
    fbRect(x, y, w, h);
  fbText(x + (w - tw) / 2, y + (h - font_07x10.height) / 2 + 1, &font_07x10, !pressed, "%s", label);
}

// 제목 줄 오른쪽 — 시각 (RTC) 과 배터리, 오른쪽 맞춤
static void drawStatus(void)
{
  char       buf[24];
  rtc_info_t t;

  if (rtcGetInfo(&t))
    snprintf(buf, sizeof(buf), "20%02d-%02d-%02d %02d:%02d", t.date.year, t.date.month, t.date.day,
             t.time.hours, t.time.minutes);
  else
    snprintf(buf, sizeof(buf), "time not set");
  fbText(ST7305_WIDTH - 12 - (int)strlen(buf) * font_07x10.width, 12, &font_07x10, true, "%s", buf);

  if (!batteryIsConnected())
  {
    snprintf(buf, sizeof(buf), "no battery");
  }
  else
  {
    int mv = (int)(batteryGetVoltage() * 1000);
    snprintf(buf, sizeof(buf), "%s%d%% %d.%02dV", batteryIsCharging() ? "CHG " : "", (int)batteryGetPercent(),
             mv / 1000, mv % 1000 / 10);
  }
  fbText(ST7305_WIDTH - 12 - (int)strlen(buf) * font_07x10.width, 26, &font_07x10, true, "%s", buf);
}

static void drawTabs(void)
{
  static const char *tab_name[TAB_MAX] = {"INFO", "CHIP", "FLASH"};

  for (int i = 0; i < TAB_MAX; i++)
  {
    int x = TAB_X + i * (TAB_W + TAB_GAP);

    if (i == (int)tab)
      fbFill(x, TAB_Y, TAB_W, TAB_H, true);
    else
      fbRect(x, TAB_Y, TAB_W, TAB_H);
    fbText(x + (TAB_W - (int)strlen(tab_name[i]) * font_07x10.width) / 2, TAB_Y + (TAB_H - font_07x10.height) / 2 + 1, &font_07x10,
           i != (int)tab, "%s", tab_name[i]);
  }
}

static void drawInfo(void);
static void drawChip(void);
static void drawFlash(void);

void infoDraw(void)
{

  memset(p_fb, 0x00, ST7305_FB_SIZE);

  // 제목
  fbText(12, 10, &font_16x26, true, "MONO42");
  drawTabs();
  drawStatus();
  fbFill(12, 42, ST7305_WIDTH - 24, 2, true);

  if (tab == TAB_CHIP)
    drawChip();
  else if (tab == TAB_FLASH)
    drawFlash();
  else
    drawInfo();

  // 터치한 자리에 십자 (흰 테두리를 둘러 무엇 위에서도 보이게)
  for (int i = 0; i < touch.count; i++)
  {
    int tx = touch.point[i].x, ty = touch.point[i].y;

    fbFill(tx - 13, ty - 2, 27, 5, false);
    fbFill(tx - 2, ty - 13, 5, 27, false);
    fbFill(tx - 12, ty - 1, 25, 3, true);
    fbFill(tx - 1, ty - 12, 3, 25, true);
  }
}

static void drawChip(void)
{
  char buf[48];
  int  y = CHIP_ITEM_Y;

  for (uint32_t i = 0; i < CHIP_ITEM_CNT; i++)
  {
    buf[0] = 0;
    chip_state_t state = chip_items[i].func(buf, sizeof(buf));

    fbText(16,  y, &font_07x10, true, "%s", chip_items[i].name);
    fbText(86,  y, &font_07x10, true, "%s", chip_items[i].kind);
    if (state == CHIP_FAIL)
      fbFill(138, y - 2, 34, 13, true);               // 눈에 띄게 뒤집는다
    fbText(141, y, &font_07x10, state != CHIP_FAIL, "%s",
           state == CHIP_OK ? " OK" : (state == CHIP_FAIL ? "FAIL" : " -"));
    fbText(182, y, &font_07x10, true, "%s", buf);
    y += CHIP_ITEM_H;
  }

  fbFill(12, CHIP_FOOT_Y - 8, ST7305_WIDTH - 24, 1, true);
  fbText(16, CHIP_FOOT_Y, &font_07x10, true, "SEL: tab  A: motor (L/R)  B: beep  UP/DOWN: volume");
}

static void drawInfo(void)
{
  char buf[48];

  // 정보 줄
  int y = INFO_ITEM_Y;
  for (uint32_t i = 0; i < INFO_ITEM_CNT; i++)
  {
    buf[0] = 0;
    info_items[i].func(buf, sizeof(buf));
    fbText(16, y, &font_07x10, true, "%-7s", info_items[i].name);
    fbText(16 + 8 * 7, y, &font_07x10, true, "%s", buf);
    y += INFO_ITEM_H;
  }

  // 버튼 — 기기 배치대로 (왼쪽 D-pad, 오른쪽 A · B, 아래 SELECT · START)
  const int by = INFO_BTN_Y;
  fbFill(12, by - 8, ST7305_WIDTH - 24, 1, true);
  fbText(16, by, &font_07x10, true, "BUTTON  0x%02X", (unsigned)buttonGetData());

  const int s  = 30;                  // D-pad 칸
  const int dx = 40, dy = by + 18;
  drawButton(dx + s, dy,         s, s, BTN_UP,    "U");
  drawButton(dx,     dy + s,     s, s, BTN_LEFT,  "L");
  drawButton(dx + 2 * s, dy + s, s, s, BTN_RIGHT, "R");
  drawButton(dx + s, dy + 2 * s, s, s, BTN_DOWN,  "D");

  drawButton(300, dy + 10, 36, 36, BTN_B, "B");
  drawButton(344, dy - 6,  36, 36, BTN_A, "A");

  drawButton(160, dy + 2 * s + 4, 56, 22, BTN_SELECT, "SELECT");
  drawButton(224, dy + 2 * s + 4, 56, 22, BTN_START,  "START");
}


//-- 플래시 배치 (02-memory-map)
//
// 자리마다 쓴 양. 부트로더가 생기기 전까지 앱은 0x000000 에서 시작한다 (BOOT 자리를 앱이 덮는다).
// 빈 자리인지는 앞 256 B 가 모두 0xFF 인지로 본다.
//
extern char __flash_binary_start;
extern char __flash_binary_end;

typedef struct
{
  const char *name;
  uint32_t    ofs;
  uint32_t    size;
  int32_t     used;                           // B, -1 = 모른다 (빈 자리인지만 안다)
  char        note[16];
} flash_part_t;

enum { PART_BOOT, PART_APP, PART_SLOT, PART_ASSET, PART_GAME, PART_NVS, PART_MAX };

static bool flashIsBlank(uint32_t ofs)
{
  const uint32_t *p = (const uint32_t *)(XIP_BASE + ofs);

  for (int i = 0; i < 64; i++)
    if (p[i] != 0xFFFFFFFF)
      return false;
  return true;
}

static void flashGetParts(flash_part_t *p)
{
  uint32_t fw_ofs  = (uint32_t)&__flash_binary_start - XIP_BASE;
  uint32_t fw_size = (uint32_t)(&__flash_binary_end - &__flash_binary_start);
  bool     no_boot = fw_ofs == MONO42_FLASH_BOOT_OFS;

  p[PART_BOOT]  = (flash_part_t){"BOOT",  MONO42_FLASH_BOOT_OFS,  MONO42_FLASH_APP_OFS - MONO42_FLASH_BOOT_OFS,   -1, ""};
  p[PART_APP]   = (flash_part_t){"APP",   MONO42_FLASH_APP_OFS,   MONO42_FLASH_SLOT_OFS - MONO42_FLASH_APP_OFS,   (int32_t)fw_size, ""};
  p[PART_SLOT]  = (flash_part_t){"SLOT",  MONO42_FLASH_SLOT_OFS,  MONO42_FLASH_ASSET_OFS - MONO42_FLASH_SLOT_OFS, -1, ""};
  p[PART_ASSET] = (flash_part_t){"ASSET", MONO42_FLASH_ASSET_OFS, MONO42_FLASH_ASSET_SIZE,                        0, ""};
  p[PART_GAME]  = (flash_part_t){"GAME",  MONO42_FLASH_GAME_OFS,  MONO42_FLASH_NVS_OFS - MONO42_FLASH_GAME_OFS,   -1, ""};
  p[PART_NVS]   = (flash_part_t){"NVS",   MONO42_FLASH_NVS_OFS,   HW_FLASH_SIZE - MONO42_FLASH_NVS_OFS,           0, ""};

  snprintf(p[PART_BOOT].note, sizeof(p[0].note), "%s", no_boot ? "app here" : "boot");
  snprintf(p[PART_APP].note,  sizeof(p[0].note), "@0x%06X", (unsigned)fw_ofs);
  snprintf(p[PART_SLOT].note, sizeof(p[0].note), "%s", flashIsBlank(MONO42_FLASH_SLOT_OFS) ? "empty" : "data");
  snprintf(p[PART_GAME].note, sizeof(p[0].note), "%s", flashIsBlank(MONO42_FLASH_GAME_OFS) ? "empty" : "data");

  const asset_head_t *p_head = assetGetHead();
  if (p_head != NULL)
  {
    p[PART_ASSET].used = (int32_t)p_head->size;
    snprintf(p[PART_ASSET].note, sizeof(p[0].note), "%.8s v%u", p_head->tag, (unsigned)p_head->ver);
  }
  else
  {
    snprintf(p[PART_ASSET].note, sizeof(p[0].note), "none");
  }

  // 설정 littlefs (36) — 플래시 맨 끝 64 KB 중 앞 60 KB
  p[PART_NVS].used = fsGetSize() - fsGetFree();
  snprintf(p[PART_NVS].note, sizeof(p[0].note), "lfs %d KB", (int)(fsGetSize() / 1024));
}

static void drawFlash(void)
{
  flash_part_t part[PART_MAX];
  const int    bx = 16, bw = ST7305_WIDTH - 32, by = 72, bh = 18;

  flashGetParts(part);

  uint32_t fw_ofs = (uint32_t)&__flash_binary_start - XIP_BASE;
  fbText(16, 54, &font_07x10, true, "W25Q128 %d MB   firmware %d KB @0x%06X", HW_FLASH_SIZE / 1024 / 1024,
         (int)(part[PART_APP].used / 1024), (unsigned)fw_ofs);

  // 16 MB 를 한 줄 막대로. 쓴 곳을 채운다
  #define FLASH_X(o)  (bx + (int)((uint64_t)(o) * bw / HW_FLASH_SIZE))
  fbRect(bx, by, bw, bh);
  fbFill(FLASH_X(fw_ofs), by, cmax(FLASH_X(fw_ofs + part[PART_APP].used) - FLASH_X(fw_ofs), 1), bh, true);
  for (int i = PART_SLOT; i < PART_MAX; i++)
  {
    int32_t used = part[i].used;
    if (used < 0)
      used = strcmp(part[i].note, "data") == 0 ? 4096 : 0;
    if (used > 0)
      fbFill(FLASH_X(part[i].ofs), by, cmax(FLASH_X(part[i].ofs + used) - FLASH_X(part[i].ofs), 1), bh, true);
  }
  for (int i = 1; i < PART_MAX; i++)                // 경계 — 막대 위아래로 튀어나온 눈금
  {
    int x = FLASH_X(part[i].ofs);
    fbFill(x, by - 4, 1, 4, true);
    fbFill(x, by + bh, 1, 4, true);
    fbFill(x, by + 1, 1, bh - 2, false);
  }

  // 자리마다 한 줄
  int y = by + bh + 14;
  fbText(16,  y, &font_07x10, true, "AREA  OFFSET     SIZE   USE          USED");
  y += 16;
  for (int i = 0; i < PART_MAX; i++)
  {
    flash_part_t *p = &part[i];

    fbText(16,  y, &font_07x10, true, "%s", p->name);
    fbText(58,  y, &font_07x10, true, "%06X", (unsigned)p->ofs);
    fbText(108, y, &font_07x10, true, "%5d K", (int)(p->size / 1024));
    fbRect(160, y - 1, 82, 10);
    if (p->used >= 0)
    {
      int w = (int)((uint64_t)cmin((uint32_t)p->used, p->size) * 80 / p->size);
      fbFill(161, y, cmax(w, p->used > 0 ? 1 : 0), 8, true);
      fbText(248, y, &font_07x10, true, "%4d K %2d%%", (int)((p->used + 1023) / 1024),
             (int)((uint64_t)p->used * 100 / p->size));
    }
    else
    {
      fbText(248, y, &font_07x10, true, "   -");
    }
    fbText(322, y, &font_07x10, true, "%.9s", p->note);
    y += 16;
  }

  y += 4;
  if (asset_ok < 0)
    fbText(16, y, &font_07x10, true, "asset crc : press A");
  else
    fbText(16, y, &font_07x10, true, "asset crc : %08X %s", (unsigned)asset_crc, asset_ok ? "OK" : "FAIL");

  fbFill(12, CHIP_FOOT_Y - 8, ST7305_WIDTH - 24, 1, true);
  fbText(16, CHIP_FOOT_Y, &font_07x10, true, "SEL: tab  A: asset crc check");
}


//-- 정보 줄
//
void itemFirm(char *buf, uint32_t len)
{
  snprintf(buf, len, "%s %s", _DEF_BOARD_NAME, _DEF_FIRMWATRE_VERSION);
}

void itemCpu(char *buf, uint32_t len)
{
  snprintf(buf, len, "RP2350B %d MHz x2, peri %d MHz", (int)clockGetSysMhz(),
           (int)(clock_get_hz(clk_peri) / 1000000));
}

void itemTemp(char *buf, uint32_t len)
{
  int t10 = (int)(clockGetTemp() * 10);
  snprintf(buf, len, "%d.%d C", t10 / 10, abs(t10 % 10));
}

void itemPsram(char *buf, uint32_t len)
{
  if (psramIsInit())
    snprintf(buf, len, "%d KB", (int)(psramGetLength() / 1024));
  else
    snprintf(buf, len, "none");
}

void itemLcd(char *buf, uint32_t len)
{
  uint32_t spi = st7305GetSpeed();
  snprintf(buf, len, "%dx%d, SPI %d.%d MHz, TE %d Hz, %d fps", ST7305_WIDTH, ST7305_HEIGHT,
           (int)(spi / 1000000), (int)(spi / 100000 % 10), (int)st7305GetTeHz(), (int)st7305GetFps());
}

void itemUsb(char *buf, uint32_t len)
{
  if (!usbIsConnect())
    snprintf(buf, len, "disconnected");
  else
    snprintf(buf, len, "connected, CLI %s, DATA %s",
             cdcIsConnect(HW_CDC_CH_CLI) ? "open" : "-", cdcIsConnect(HW_CDC_CH_DATA) ? "open" : "-");
}

void itemGpio(char *buf, uint32_t len)
{
  snprintf(buf, len, "SD_CD %d CHG %d TP %d IMU %d RTC %d BLE %d",
           gpioPinRead(SD_CD), gpioPinRead(CHG_STAT),
           gpioPinRead(TP_INT), gpioPinRead(IMU_INT1), gpioPinRead(RTC_INT),
           gpioPinRead(BLE_IRQ));
}

void itemImu(char *buf, uint32_t len)
{
  imu_raw_t    raw;
  imu_config_t config;

  if (!imuRead(&raw))
  {
    snprintf(buf, len, "none");
    return;
  }
  imuGetConfig(&config);
  snprintf(buf, len, "acc %d %d %d mg, gyro %d %d %d",
           (int)(raw.acc[0] * config.acc_scale * 1000), (int)(raw.acc[1] * config.acc_scale * 1000),
           (int)(raw.acc[2] * config.acc_scale * 1000), (int)(raw.gyro[0] * config.gyro_scale),
           (int)(raw.gyro[1] * config.gyro_scale), (int)(raw.gyro[2] * config.gyro_scale));
}

void itemTouch(char *buf, uint32_t len)
{
  if (!touchGetEnable())
  {
    snprintf(buf, len, "none");
    return;
  }
  if (touch.count == 0)
  {
    snprintf(buf, len, "FT3269, no touch");
    return;
  }
  int n = snprintf(buf, len, "FT3269, %d:", touch.count);
  for (int i = 0; i < touch.count && n < (int)len; i++)
    n += snprintf(buf + n, len - n, " %d,%d", touch.point[i].x, touch.point[i].y);
}

void itemUptime(char *buf, uint32_t len)
{
  uint32_t sec = millis() / 1000;
  snprintf(buf, len, "%02d:%02d:%02d, rtos heap free %d B", (int)(sec / 3600), (int)(sec / 60 % 60), (int)(sec % 60),
           (int)xPortGetFreeHeapSize());
}


//-- 칩 줄 — 값은 28 자까지 들어간다
//
chip_state_t chipMcu(char *buf, uint32_t len)
{
  int t10 = (int)(clockGetTemp() * 10);

  snprintf(buf, len, "%d MHz, %d.%d C", (int)clockGetSysMhz(), t10 / 10, abs(t10 % 10));
  return CHIP_OK;
}

// 이 코드가 플래시에서 돌고 있으므로 읽기는 되는 것이다
chip_state_t chipFlash(char *buf, uint32_t len)
{
  snprintf(buf, len, "%d MB, running from it", HW_FLASH_SIZE / 1024 / 1024);
  return CHIP_OK;
}

// 캐시를 거치지 않는 주소로 쓰고 다시 읽는다 — 캐시로 하면 칩이 죽어도 맞게 나온다
chip_state_t chipPsram(char *buf, uint32_t len)
{
  static volatile uint32_t *p_word = NULL;
  static uint32_t           cnt    = 0;

  if (!psramIsInit())
  {
    snprintf(buf, len, "no chip");
    return CHIP_FAIL;
  }
  if (p_word == NULL)
  {
    // 캐시 한 줄 (8 B) 을 통째로 쓰게 넉넉히 잡아 가운데를 쓴다
    uint8_t *p_mem = memMalloc(32);
    if (p_mem == NULL)
    {
      snprintf(buf, len, "no memory");
      return CHIP_NONE;
    }
    uint32_t addr = ((uint32_t)p_mem + 15) & ~7UL;
    p_word = (volatile uint32_t *)(addr - XIP_BASE + XIP_NOCACHE_NOALLOC_BASE);
  }

  cnt++;
  p_word[0] = cnt * 0x9E3779B9;
  p_word[1] = ~(cnt * 0x9E3779B9);
  bool ok = p_word[0] == cnt * 0x9E3779B9 && p_word[1] == ~(cnt * 0x9E3779B9);

  snprintf(buf, len, "%d MB, write/read %s", (int)(psramGetLength() / 1024 / 1024), ok ? "match" : "ERROR");
  return ok ? CHIP_OK : CHIP_FAIL;
}

// TE 는 패널이 스스로 내는 신호다
chip_state_t chipLcd(char *buf, uint32_t len)
{
  uint32_t te = st7305GetTeHz();

  snprintf(buf, len, "TE %d Hz", (int)te);
  return te > 0 ? CHIP_OK : CHIP_FAIL;
}

// 손을 대지 않으면 칩이 잠들어 답하지 않는다 (34-touch) — 부팅 때 칩 ID 를 읽은 것으로 정한다
chip_state_t chipTouch(char *buf, uint32_t len)
{
  if (!touchGetEnable())
  {
    snprintf(buf, len, "no chip");
    return CHIP_FAIL;
  }
  if (touch.count > 0)
    snprintf(buf, len, "%d point, %d,%d", touch.count, touch.point[0].x, touch.point[0].y);
  else
    snprintf(buf, len, "touch the screen");
  return CHIP_OK;
}

chip_state_t chipImu(char *buf, uint32_t len)
{
  static uint32_t pre_cnt = 0;
  static uint32_t pre_us  = 0;
  static uint32_t hz      = 0;
  imu_raw_t       raw;
  imu_config_t    config;

  if (!imuIsInit())
  {
    snprintf(buf, len, "no chip");
    return CHIP_FAIL;
  }

  uint32_t dt = micros() - pre_us;
  if (dt >= 500000)
  {
    uint32_t cnt = imuGetIntCount();

    hz      = (uint32_t)((uint64_t)(cnt - pre_cnt) * 1000000 / dt);
    pre_cnt = cnt;
    pre_us  = micros();
  }

  if (!imuRead(&raw))
  {
    snprintf(buf, len, "no data (imu off?)");
    return CHIP_FAIL;
  }
  imuGetConfig(&config);
  snprintf(buf, len, "%d %d %d mg, %d Hz", (int)(raw.acc[0] * config.acc_scale * 1000),
           (int)(raw.acc[1] * config.acc_scale * 1000), (int)(raw.acc[2] * config.acc_scale * 1000), (int)hz);
  return CHIP_OK;
}

// 시각이 실제로 흐르는지 본다
chip_state_t chipRtc(char *buf, uint32_t len)
{
  static uint32_t pre_epoch = 0;
  static uint32_t change_ms = 0;
  rtc_info_t      t;

  if (!rtcIsInit())
  {
    snprintf(buf, len, "no chip");
    return CHIP_FAIL;
  }
  if (!rtcGetInfo(&t))
  {
    snprintf(buf, len, "time not set");
    return CHIP_NONE;
  }

  uint32_t epoch = rtcGetEpochTime();
  if (epoch != pre_epoch)
  {
    pre_epoch = epoch;
    change_ms = millis();
  }
  snprintf(buf, len, "20%02d-%02d-%02d %02d:%02d:%02d", t.date.year, t.date.month, t.date.day,
           t.time.hours, t.time.minutes, t.time.seconds);
  return millis() - change_ms < 2500 ? CHIP_OK : CHIP_FAIL;
}

chip_state_t chipGauge(char *buf, uint32_t len)
{
  int mv = (int)(batteryGetVoltage() * 1000);       // 읽지 못하면 0

  if (mv == 0)
  {
    snprintf(buf, len, "no answer");
    return CHIP_FAIL;
  }
  snprintf(buf, len, "%d mV, %d %%%s", mv, (int)batteryGetPercent(), batteryIsConnected() ? "" : ", no battery");
  return CHIP_OK;
}

// 상태 핀 하나뿐이라 충전 중일 때만 살아 있는 것을 안다
chip_state_t chipCharger(char *buf, uint32_t len)
{
  bool charging = batteryIsCharging();

  snprintf(buf, len, "%s", charging ? "charging" : (usbIsConnect() ? "not charging" : "no USB"));
  return charging ? CHIP_OK : CHIP_NONE;
}

chip_state_t chipMotor(char *buf, uint32_t len)
{
  snprintf(buf, len, "power %d, %s", motor_power, vibratorIsBusy() ? "RUN" : "stop");
  return CHIP_NONE;
}

chip_state_t chipSd(char *buf, uint32_t len)
{
  sd_info_t info;

  if (!sdIsDetected())
  {
    snprintf(buf, len, "no card");
    return CHIP_NONE;
  }
  if (!sdGetInfo(&info))
  {
    snprintf(buf, len, "%s", sdGetState() == SDCARD_ERROR ? "card error" : "connecting");
    return sdGetState() == SDCARD_ERROR ? CHIP_FAIL : CHIP_NONE;
  }
  snprintf(buf, len, "%d.%d GB, %s", (int)(info.card_size / 1024), (int)(info.card_size % 1024 * 10 / 1024),
           storageIsReady() ? "mounted" : "no FAT32");
  return storageIsReady() ? CHIP_OK : CHIP_FAIL;
}

// I2S 는 보내기만 한다. 앰프가 정말 소리를 내는지는 귀로 듣는다
chip_state_t chipAmp(char *buf, uint32_t len)
{
  if (!i2sIsInit())
  {
    snprintf(buf, len, "driver fail");
    return CHIP_FAIL;
  }
  snprintf(buf, len, "%d Hz, volume %d%s", (int)i2sGetSampleRate(), i2sGetVolume(), i2sIsBusy() ? ", play" : "");
  return CHIP_NONE;
}

chip_state_t chipBle(char *buf, uint32_t len)
{
  rf_info_t info;

  switch (rfGetInfo(&info))
  {
    case 1:
      snprintf(buf, len, "%.11s %02X:%02X:%02X:%02X:%02X:%02X", info.version,
               info.mac[0], info.mac[1], info.mac[2], info.mac[3], info.mac[4], info.mac[5]);
      return CHIP_OK;
    case 0:
      snprintf(buf, len, "looking");
      return CHIP_NONE;
    case 3:
      snprintf(buf, len, "writing firmware");
      return CHIP_NONE;
    default:
      snprintf(buf, len, "no answer");            // 모듈은 없을 수도 있다 — 고장으로 보지 않는다
      return CHIP_NONE;
  }
}


#if CLI_USE(HW_ST7305)
void cliCmd(cli_args_t *args)
{
  bool ret = false;

  if (args->argc == 1 && args->isStr(0, "info"))
  {
    cliPrintf("enable   : %s, started %s\n", is_enable ? "on" : "off", is_started ? "yes" : "no");
    cliPrintf("tab      : %s\n", tab == TAB_CHIP ? "chip" : "info");
    cliPrintf("draw     : %d, %d us\n", (int)draw_cnt, (int)draw_us);
    ret = true;
  }

  if (args->argc == 1 && (args->isStr(0, "on") || args->isStr(0, "off")))
  {
    infoSetEnable(args->isStr(0, "on"));
    cliPrintf("info %s\n", is_enable ? "on" : "off");
    ret = true;
  }

  if (args->argc == 2 && args->isStr(0, "tab"))
  {
    static const char *name[TAB_MAX] = {"info", "chip", "flash"};

    tab = TAB_INFO;
    for (int i = 0; i < TAB_MAX; i++)
      if (args->isStr(1, name[i]))
        tab = (info_tab_t)i;
    pre_btn = 0xFFFFFFFF;
    cliPrintf("info tab %s\n", name[tab]);
    ret = true;
  }

  if (args->argc == 1 && args->isStr(0, "flash"))
  {
    flash_part_t part[PART_MAX];

    flashGetParts(part);
    cliPrintf("area   offset    size      used        note\n");
    for (int i = 0; i < PART_MAX; i++)
    {
      if (part[i].used >= 0)
        cliPrintf("%-6s 0x%06X %5d KB %5d KB %3d%%  %s\n", part[i].name, (unsigned)part[i].ofs, (int)(part[i].size / 1024),
                  (int)((part[i].used + 1023) / 1024), (int)((uint64_t)part[i].used * 100 / part[i].size), part[i].note);
      else
        cliPrintf("%-6s 0x%06X %5d KB        -        %s\n", part[i].name, (unsigned)part[i].ofs, (int)(part[i].size / 1024),
                  part[i].note);
    }
    ret = true;
  }

  if (!ret)
  {
    cliPrintf("info info\n");
    cliPrintf("info tab info|chip|flash\n");
    cliPrintf("info flash\n");
    cliPrintf("info on|off\n");
  }
}
#endif

#endif
