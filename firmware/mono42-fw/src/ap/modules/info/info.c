#include "module.h"
#include "logo/logo.h"
#include "lcd/lcd_fonts.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hardware/clocks.h"


#ifdef _USE_HW_ST7305


/*
 * info — 부팅 뒤 기본 화면: 기기 정보 · 버튼 · 터치 입력 (31, 터치 34)
 *
 * 로고가 끝나면 시작한다. 바뀐 것 (버튼, 터치 — 20 ms 마다 읽는다, 1 초마다 값) 이 있을 때만 다시 그린다.
 * 터치한 자리에는 십자를 그린다.
 * 기능이 늘면 info_items[] 에 줄을 더한다 (이름 + 값을 쓰는 함수).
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


static bool infoModuleInit(void);
static void infoModuleUpdate(void const *arg);
static void infoDraw(void);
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
static void itemTouch(char *buf, uint32_t len);
static void itemHeap(char *buf, uint32_t len);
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
  {"TOUCH",  itemTouch},
  {"HEAP",   itemHeap},
  {"UPTIME", itemUptime},
};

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

static bool     is_enable  = true;
static bool     is_started = false;
static uint8_t *p_fb       = NULL;
static uint32_t pre_btn    = 0xFFFFFFFF;
static uint32_t pre_ms     = 0;
static uint32_t draw_cnt   = 0;
static uint32_t draw_us    = 0;
static touch_info_t touch;                   // 마지막으로 읽은 터치 (화면 좌표)
static uint32_t touch_ms   = 0;




bool infoModuleInit(void)
{
#if CLI_USE(HW_ST7305)
  cliAdd("info", cliCmd);
#endif
  return true;
}

void infoModuleUpdate(void const *arg)
{
  (void)arg;

  if (!is_enable || logoIsPlaying() || !st7305IsInit())
    return;

  if (p_fb == NULL)
  {
    p_fb = malloc(ST7305_FB_SIZE);
    if (p_fb == NULL)
      return;
    is_started = true;
    pre_btn    = 0xFFFFFFFF;
  }

  bool touch_changed = false;
  if (millis() - touch_ms >= 20)
  {
    touch_info_t cur;

    touch_ms = millis();
    // 읽기에 실패하면 앞 값을 그대로 둔다 (실패 = 뗌 으로 보면 십자가 깜빡인다)
    if (touchGetInfo(&cur) &&
        (cur.count != touch.count ||
         (cur.count > 0 && memcmp(cur.point, touch.point, sizeof(touch_point_t) * cur.count) != 0)))
    {
      touch         = cur;
      touch_changed = true;
    }
  }

  uint32_t btn = buttonGetData();
  if (btn == pre_btn && !touch_changed && millis() - pre_ms < 1000)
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

void infoDraw(void)
{
  char buf[48];

  memset(p_fb, 0x00, ST7305_FB_SIZE);

  // 제목
  fbText(12, 10, &font_16x26, true, "MONO42");
  fbText(12 + 6 * 16 + 12, 18, &font_11x18, true, "%s", _DEF_FIRMWATRE_VERSION);
  fbFill(12, 42, ST7305_WIDTH - 24, 2, true);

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
  snprintf(buf, len, "SD_CD %d VBUS %d CHG %d TP %d IMU %d RTC %d BLE %d",
           gpioPinRead(GPIO_SD_CD), gpioPinRead(GPIO_VBUS_DET), gpioPinRead(GPIO_CHG_STAT),
           gpioPinRead(GPIO_TP_INT), gpioPinRead(GPIO_IMU_INT1), gpioPinRead(GPIO_RTC_INT),
           gpioPinRead(GPIO_BLE_IRQ));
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

void itemHeap(char *buf, uint32_t len)
{
  snprintf(buf, len, "rtos free %d B", (int)xPortGetFreeHeapSize());
}

void itemUptime(char *buf, uint32_t len)
{
  uint32_t sec = millis() / 1000;
  snprintf(buf, len, "%02d:%02d:%02d", (int)(sec / 3600), (int)(sec / 60 % 60), (int)(sec % 60));
}


#if CLI_USE(HW_ST7305)
void cliCmd(cli_args_t *args)
{
  bool ret = false;

  if (args->argc == 1 && args->isStr(0, "info"))
  {
    cliPrintf("enable   : %s, started %s\n", is_enable ? "on" : "off", is_started ? "yes" : "no");
    cliPrintf("draw     : %d, %d us\n", (int)draw_cnt, (int)draw_us);
    ret = true;
  }

  if (args->argc == 1 && (args->isStr(0, "on") || args->isStr(0, "off")))
  {
    is_enable = args->isStr(0, "on");
    pre_btn   = 0xFFFFFFFF;
    cliPrintf("info %s\n", is_enable ? "on" : "off");
    ret = true;
  }

  if (!ret)
  {
    cliPrintf("info info\n");
    cliPrintf("info on|off\n");
  }
}
#endif

#endif
