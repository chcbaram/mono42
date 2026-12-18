#include "module.h"
#include "boot/boot.h"
#include "lcd/lcd_fonts.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "hardware/regs/addressmap.h"
#include "hardware/gpio.h"
#include "hardware/structs/watchdog.h"
#include "hardware/structs/scb.h"
#include "hardware/structs/nvic.h"
#include "hardware/structs/systick.h"


/*
 * boot — 부트로더 화면 · CLI (41, 2026-12-18)
 *
 * 42: bootUp() — main() 처음, 아무것도 켜기 전에 앱을 볼지 정한다.
 *   머무는 때: 앱 요청 (`reset boot` → scratch 부트 모드) · SELECT 를 누른 채 켬 · TAG / CRC / 벡터 표가 맞지 않음.
 *   그 밖에는 바로 점프한다 — USB · LCD 를 켜지 않아 앱이 깨끗하게 시작한다.
 *   머물다 앱으로 가려면 (`boot jump`) 리셋한다. 켜 둔 USB · DMA · 타이머를 일일이 끄는 대신 리셋이 정리한다.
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

static boot_result_t boot_result = BOOT_JUMP;
static uint32_t      crc_us      = 0;              // bootUp 에서 이미지 CRC 를 센 시간
static uint32_t      crc_tbl[256];

static const char *result_str[] =
{
  "jump",
  "no app",
  "bad tag",
  "bad crc",
  "bad vector",
  "SELECT key",
  "request from app",
};


//-- 앱 검사 · 점프 (42)
//
uint32_t bootCrc32(const uint8_t *p, uint32_t len)
{
  uint32_t crc = 0xFFFFFFFF;

  if (crc_tbl[1] == 0)
  {
    for (uint32_t i = 0; i < 256; i++)
    {
      uint32_t c = i;
      for (int k = 0; k < 8; k++)
        c = (c >> 1) ^ (0xEDB88320 & (0 - (c & 1)));
      crc_tbl[i] = c;
    }
  }
  for (uint32_t i = 0; i < len; i++)
    crc = (crc >> 8) ^ crc_tbl[(crc ^ p[i]) & 0xFF];
  return ~crc;
}

boot_result_t bootCheckApp(void)
{
  const app_tag_t *p_tag = (const app_tag_t *)BOOT_APP_TAG_ADDR;

  if (p_tag->magic == 0xFFFFFFFF)
    return BOOT_STAY_NO_APP;
  if (p_tag->magic != BOOT_TAG_MAGIC || p_tag->fmt != BOOT_TAG_FMT ||
      bootCrc32((const uint8_t *)p_tag, offsetof(app_tag_t, tag_crc)) != p_tag->tag_crc ||
      p_tag->addr != BOOT_APP_IMG_ADDR || p_tag->size == 0 || p_tag->size > BOOT_APP_IMG_MAX)
    return BOOT_STAY_BAD_TAG;

  uint32_t t0 = time_us_32();
  uint32_t crc = bootCrc32((const uint8_t *)p_tag->addr, p_tag->size);
  crc_us = time_us_32() - t0;
  if (crc != p_tag->crc)
    return BOOT_STAY_BAD_CRC;

  // 벡터 표: [0] 스택 (SRAM 안), [1] 리셋 처리기 (이미지 안, Thumb)
  const uint32_t *p_vec = (const uint32_t *)p_tag->addr;
  if (p_vec[0] < SRAM_BASE || p_vec[0] > SRAM_END ||
      (p_vec[1] & 1) == 0 || p_vec[1] < p_tag->addr || p_vec[1] >= p_tag->addr + p_tag->size)
    return BOOT_STAY_BAD_VECTOR;

  return BOOT_JUMP;
}

// 앱이 남긴 부트 모드 — reset.c 의 scratch 배치 ([0] 매직 "M4", [1] 비트 8~15 부트 모드).
// resetInit() 은 부르지 않는다: 앱으로 넘어갈 때 앱이 리셋 원인을 그대로 읽어야 한다.
// 머물기로 했으면 hwInit 의 resetInit() 이 모드를 지운다.
static bool bootIsRequested(void)
{
  return (watchdog_hw->scratch[0] & 0xFFFF0000) == 0x4D340000 &&
         (watchdog_hw->scratch[1] & (1 << (8 + MODE_BIT_BOOT)));
}

static bool bootIsKeyPressed(void)
{
  gpio_init(MONO42_BTN_SEL_PIN);
  gpio_set_dir(MONO42_BTN_SEL_PIN, GPIO_IN);
  gpio_disable_pulls(MONO42_BTN_SEL_PIN);          // 외부 10 kΩ 풀업, 누르면 Low
  busy_wait_us(50);
  bool pressed = !gpio_get(MONO42_BTN_SEL_PIN);
  gpio_deinit(MONO42_BTN_SEL_PIN);
  return pressed;
}

static void __attribute__((noreturn)) bootJump(uint32_t addr)
{
  const uint32_t *p_vec = (const uint32_t *)addr;

  // SDK 런타임이 켠 것 (기본 알람 풀 등) 이 앱으로 넘어가 인터럽트를 내지 않게 막고 지운다
  systick_hw->csr = 0;
  for (int i = 0; i < (int)count_of(nvic_hw->icer); i++)
  {
    nvic_hw->icer[i] = 0xFFFFFFFF;
    nvic_hw->icpr[i] = 0xFFFFFFFF;
  }
  scb_hw->vtor = addr;
  __asm volatile ("dsb\n isb" ::: "memory");
  __asm volatile (
    "msr msplim, %2\n"                             // 부트로더 crt0 의 스택 한계를 지운다 (앱 crt0 가 다시 정한다)
    "msr msp, %0\n"
    "bx  %1\n"
    :: "r"(p_vec[0]), "r"(p_vec[1]), "r"(0) : "memory");
  __builtin_unreachable();
}

boot_result_t bootGetResult(void)
{
  return boot_result;
}

const char *bootResultStr(boot_result_t result)
{
  return (uint32_t)result < count_of(result_str) ? result_str[result] : "?";
}

void bootUp(void)
{
  if (bootIsRequested())
    boot_result = BOOT_STAY_REQ;
  else if (bootIsKeyPressed())
    boot_result = BOOT_STAY_KEY;
  else
    boot_result = bootCheckApp();

  if (boot_result == BOOT_JUMP)
    bootJump(BOOT_APP_IMG_ADDR);
}




bool bootModuleInit(void)
{
  logPrintf("[OK] boot %s, image %d KB of %d KB\n", _DEF_FIRMWATRE_VERSION,
            (int)((&__flash_binary_end - &__flash_binary_start) / 1024),
            (MONO42_FLASH_APP_OFS - MONO42_FLASH_BOOT_OFS) / 1024);
  logPrintf("     stay in bootloader : %s\n", result_str[boot_result]);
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

// 글자를 scale 배로 (점 하나 = scale × scale 네모). 제목용
static void fbTextScale(int y, const lcd_font_t *p_font, int scale, const char *str)
{
  int x = (ST7305_WIDTH - (int)strlen(str) * p_font->width * scale) / 2;

  for (const char *p = str; *p != 0; p++)
  {
    const uint16_t *p_glyph = &p_font->data[(*p - ' ') * p_font->height];
    for (int j = 0; j < p_font->height; j++)
      for (int i = 0; i < p_font->width; i++)
        if (p_glyph[j] & (0x8000 >> i))
          fbFill(x + i * scale, y + j * scale, scale, scale, true);
    x += p_font->width * scale;
  }
}

static void bootDraw(void)
{
  static const char *btn_name[BUTTON_PIN_MAX] = {"U", "D", "L", "R", "A", "B", "ST", "SE"};
  uint32_t img = (uint32_t)(&__flash_binary_end - &__flash_binary_start);

  memset(fb, 0x00, sizeof(fb));

  const app_tag_t *p_tag = (const app_tag_t *)BOOT_APP_TAG_ADDR;
  // 부팅 때 판정 (boot_result) 이 아니라 지금 TAG 를 본다. 다운로드 (43) 가 FW_BEGIN 으로 TAG 를 지우면
  // 버전 자리가 0xFF 라 '?' 로 찍혔다
  bool             is_app = p_tag->magic == BOOT_TAG_MAGIC;

  fbTextScale(22, &font_11x18, 2, "MONO42");
  fbTextCenter(72, &font_11x18, "BOOTLOADER");
  fbTextCenter(94, &font_07x10, _DEF_FIRMWATRE_VERSION);
  fbFill(24, 112, ST7305_WIDTH - 48, 2, true);

  int y = 124;
  fbText(32, y, &font_07x10, true, "STAY   : %s", result_str[boot_result]);
  y += 14;
  if (is_app)
    fbText(32, y, &font_07x10, true, "APP    : %.31s, %d KB", p_tag->ver, (int)(p_tag->size / 1024));
  else
    fbText(32, y, &font_07x10, true, "APP    : none");
  y += 14;
  fbText(32, y, &font_07x10, true, "IMAGE  : %d KB / %d KB", (int)(img / 1024),
         (MONO42_FLASH_APP_OFS - MONO42_FLASH_BOOT_OFS) / 1024);
  y += 14;
  fbText(32, y, &font_07x10, true, "USB    : %s", usbIsConnect() ? "connected" : "-");
  y += 22;

  // 플래시 배치 — 16 MB 막대와 경계
  const int bx = 32, bw = ST7305_WIDTH - 64, bh = 12;
  #define BOOT_X(o)  (bx + (int)((uint64_t)(o) * bw / HW_FLASH_SIZE))
  fbRect(bx, y, bw, bh);
  fbFill(bx, y, BOOT_X(img) - bx + 1, bh, true);
  if (is_app)                                       // 앱 TAG + 이미지
    fbFill(BOOT_X(MONO42_FLASH_APP_OFS), y, BOOT_X(MONO42_FLASH_APP_OFS + BOOT_TAG_SIZE + p_tag->size) - BOOT_X(MONO42_FLASH_APP_OFS) + 1, bh, true);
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
  y = 258;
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
    const app_tag_t *p_tag = (const app_tag_t *)BOOT_APP_TAG_ADDR;

    cliPrintf("stay     : %s\n", result_str[boot_result]);
    if (p_tag->magic == BOOT_TAG_MAGIC)
    {
      uint32_t t0  = micros();
      uint32_t crc = p_tag->size <= BOOT_APP_IMG_MAX ? bootCrc32((const uint8_t *)p_tag->addr, p_tag->size) : 0;
      uint32_t us  = micros() - t0;

      cliPrintf("app      : %.31s, 0x%08X, %d B\n", p_tag->ver, (unsigned)p_tag->addr, (int)p_tag->size);
      cliPrintf("app crc  : tag %08X, now %08X %s (%d ms at %d MHz)\n", (unsigned)p_tag->crc, (unsigned)crc,
                crc == p_tag->crc ? "OK" : "FAIL", (int)(us / 1000), (int)(clock_get_hz(clk_sys) / 1000000));
    }
    else
    {
      cliPrintf("app      : none\n");
    }
    cliPrintf("usb      : %s\n", usbIsConnect() ? "connected" : "-");
    cliPrintf("screen   : %d draws\n", (int)draw_cnt);
    cliPrintf("map      :\n");
    for (uint32_t i = 0; i < PART_CNT; i++)
      cliPrintf("  %-6s 0x%06X ~ 0x%06X  %5d KB\n", part_tbl[i].name, (unsigned)part_tbl[i].ofs,
                (unsigned)part_tbl[i].end - 1, (int)((part_tbl[i].end - part_tbl[i].ofs) / 1024));
    ret = true;
  }

  if (args->argc == 1 && args->isStr(0, "jump"))
  {
    // 켜 둔 USB · LCD 를 정리하는 대신 리셋한다. 앱 TAG 가 맞으면 bootUp 이 넘어간다 (앱은 원인 JUMP 를 본다)
    cliPrintf("jump to app (reset)...\n");
    delay(100);
    resetToResetBy(RESET_BIT_JUMP);
    ret = true;
  }

  if (!ret)
  {
    cliPrintf("boot info\n");
    cliPrintf("boot jump\n");
  }
}
