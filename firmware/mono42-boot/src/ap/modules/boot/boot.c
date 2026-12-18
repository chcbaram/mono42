#include "module.h"
#include "boot/boot.h"
#include "lcd/lcd_fonts.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "hardware/regs/addressmap.h"


/*
 * boot — 부트로더 화면 · CLI (41, 2026-12-18)
 *
 * 화면은 바뀐 것 (USB 연결 · 버튼) 이 있거나 1 초가 지났을 때만 다시 그린다.
 * 그리기는 앱 info.c 의 작은 1비트 도우미 (점 · 네모 · 글자) 를 옮겨 왔다. 글꼴은 lcd_fonts 의 영문 글꼴만
 * 쓴다 — 한글 글꼴 (자산 영역) 에 기대면 자산이 깨졌을 때 화면이 빈다.
 */


static bool bootModuleInit(void);
static void bootModuleUpdate(void const *arg);
static void bootDraw(void);
static void cliCmd(cli_args_t *args);

MODULE_DEF(boot)
{
  .name     = "boot",
  .priority = MODULE_PRI_NORMAL,
  .init     = bootModuleInit,
  .update   = bootModuleUpdate,
};

extern char __flash_binary_start;
extern char __flash_binary_end;

typedef struct
{
  const char *name;
  uint32_t    ofs;
  uint32_t    end;
} boot_part_t;

static const boot_part_t part_tbl[] =
{
  {"BOOT",  MONO42_FLASH_BOOT_OFS,  MONO42_FLASH_APP_OFS},
  {"APP",   MONO42_FLASH_APP_OFS,   MONO42_FLASH_SLOT_OFS},
  {"SLOT",  MONO42_FLASH_SLOT_OFS,  MONO42_FLASH_ASSET_OFS},
  {"ASSET", MONO42_FLASH_ASSET_OFS, MONO42_FLASH_ASSET_OFS + MONO42_FLASH_ASSET_SIZE},
  {"GAME",  MONO42_FLASH_GAME_OFS,  MONO42_FLASH_NVS_OFS},
  {"NVS",   MONO42_FLASH_NVS_OFS,   HW_FLASH_SIZE},
};

#define PART_CNT  (sizeof(part_tbl) / sizeof(part_tbl[0]))

static uint8_t  fb[ST7305_FB_SIZE];
static uint32_t pre_btn   = 0xFFFFFFFF;
static bool     pre_usb   = false;
static uint32_t pre_ms    = 0;
static uint32_t draw_cnt  = 0;




bool bootModuleInit(void)
{
  logPrintf("[OK] boot %s, image %d KB of %d KB\n", _DEF_FIRMWATRE_VERSION,
            (int)((&__flash_binary_end - &__flash_binary_start) / 1024),
            (MONO42_FLASH_APP_OFS - MONO42_FLASH_BOOT_OFS) / 1024);
  logPrintf("     stay in bootloader (app jump: 42)\n");
  cliAdd("boot", cliCmd);
  return true;
}

void bootModuleUpdate(void const *arg)
{
  (void)arg;

  if (!st7305IsInit())
    return;

  uint32_t btn = buttonGetData();
  bool     usb = usbIsConnect();

  if (btn == pre_btn && usb == pre_usb && millis() - pre_ms < 1000)
    return;
  if (st7305IsBusy())                               // 앞 전송이 끝날 때까지 루프를 막지 않는다
    return;

  pre_btn = btn;
  pre_usb = usb;
  pre_ms  = millis();
  bootDraw();
  st7305Write(fb);
  draw_cnt++;
}


//-- 1비트 그리기 (1 = 검정)
//
static void fbPixel(int x, int y, bool black)
{
  if (x < 0 || y < 0 || x >= ST7305_WIDTH || y >= ST7305_HEIGHT)
    return;
  uint8_t *p = &fb[y * ST7305_FB_STRIDE + (x >> 3)];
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

static void fbTextCenter(int y, const lcd_font_t *p_font, const char *str)
{
  fbText((ST7305_WIDTH - (int)strlen(str) * p_font->width) / 2, y, p_font, true, "%s", str);
}

static void bootDraw(void)
{
  static const char *btn_name[BUTTON_PIN_MAX] = {"U", "D", "L", "R", "A", "B", "ST", "SE"};
  uint32_t img = (uint32_t)(&__flash_binary_end - &__flash_binary_start);

  memset(fb, 0x00, sizeof(fb));

  fbTextCenter(28, &font_16x26, "MONO42");
  fbTextCenter(62, &font_11x18, "BOOTLOADER");
  fbTextCenter(86, &font_07x10, _DEF_FIRMWATRE_VERSION);
  fbFill(24, 104, ST7305_WIDTH - 48, 2, true);

  int y = 116;
  fbText(32, y, &font_07x10, true, "USB    : %s", usbIsConnect() ? "connected" : "-");
  y += 14;
  fbText(32, y, &font_07x10, true, "IMAGE  : %d KB / %d KB", (int)(img / 1024),
         (MONO42_FLASH_APP_OFS - MONO42_FLASH_BOOT_OFS) / 1024);
  y += 14;
  fbText(32, y, &font_07x10, true, "APP    : not checked (42)");
  y += 22;

  // 플래시 배치 — 16 MB 막대와 경계
  const int bx = 32, bw = ST7305_WIDTH - 64, bh = 12;
  #define BOOT_X(o)  (bx + (int)((uint64_t)(o) * bw / HW_FLASH_SIZE))
  fbRect(bx, y, bw, bh);
  fbFill(bx, y, BOOT_X(img) - bx + 1, bh, true);
  for (uint32_t i = 1; i < PART_CNT; i++)
    fbFill(BOOT_X(part_tbl[i].ofs), y - 3, 1, bh + 6, true);
  y += bh + 8;
  for (uint32_t i = 0; i < PART_CNT; i++)
  {
    int x = 32 + (int)(i % 3) * 112;
    int yy = y + (int)(i / 3) * 12;
    fbText(x, yy, &font_07x10, true, "%-5s %5dK", part_tbl[i].name, (int)((part_tbl[i].end - part_tbl[i].ofs) / 1024));
  }

  // 버튼 — 눌린 것을 채운다
  y = 250;
  for (int i = 0; i < BUTTON_PIN_MAX; i++)
  {
    int  x       = 32 + i * 43;
    bool pressed = buttonGetPressed(i);

    if (pressed)
      fbFill(x, y, 36, 20, true);
    else
      fbRect(x, y, 36, 20);
    fbText(x + (36 - (int)strlen(btn_name[i]) * 7) / 2, y + 6, &font_07x10, !pressed, "%s", btn_name[i]);
  }
}


void cliCmd(cli_args_t *args)
{
  bool ret = false;

  if (args->argc == 1 && args->isStr(0, "info"))
  {
    uint32_t start = (uint32_t)&__flash_binary_start;
    uint32_t img   = (uint32_t)(&__flash_binary_end - &__flash_binary_start);
    uint32_t limit = MONO42_FLASH_APP_OFS - MONO42_FLASH_BOOT_OFS;

    cliPrintf("name     : %s\n", _DEF_BOARD_NAME);
    cliPrintf("version  : %s\n", _DEF_FIRMWATRE_VERSION);
    cliPrintf("image    : 0x%08X ~ 0x%08X, %d B (%d%% of %d KB)\n", (unsigned)start, (unsigned)(start + img),
              (int)img, (int)((uint64_t)img * 100 / limit), (int)(limit / 1024));
    cliPrintf("app      : not checked (42)\n");
    cliPrintf("usb      : %s\n", usbIsConnect() ? "connected" : "-");
    cliPrintf("screen   : %d draws\n", (int)draw_cnt);
    cliPrintf("map      :\n");
    for (uint32_t i = 0; i < PART_CNT; i++)
      cliPrintf("  %-6s 0x%06X ~ 0x%06X  %5d KB\n", part_tbl[i].name, (unsigned)part_tbl[i].ofs,
                (unsigned)part_tbl[i].end - 1, (int)((part_tbl[i].end - part_tbl[i].ofs) / 1024));
    ret = true;
  }

  if (!ret)
  {
    cliPrintf("boot info\n");
  }
}
