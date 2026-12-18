#include "module.h"
#include "boot/boot.h"
#include "lcd/lcd_fonts.h"
#include <stdarg.h>
#include <stddef.h>
#include "boot_cmd.h"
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
static void bootDrawProg(void);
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

//-- 진행 표시 (46)
//
typedef enum
{
  PROG_IDLE = 0,
  PROG_RUN,                                         // BEGIN 뒤 — 지우기 · 쓰기
  PROG_DONE,                                        // END OK
  PROG_FAIL,
} prog_state_t;

typedef enum
{
  BLK_NONE = 0,                                     // 건드리지 않음 (같음 · 아직)
  BLK_ERASED,                                       // 지웠다
  BLK_WRITE,                                        // 쓰는 중 (fill 만큼)
  BLK_DONE,                                         // 다 썼다
} blk_state_t;

typedef struct
{
  volatile uint32_t seq;                            // 바뀔 때마다 +1 (다시 그릴지)
  prog_state_t state;
  uint8_t      target;
  uint32_t     size;
  uint32_t     blk_cnt;
  uint8_t      blk[BOOT_PROG_BLK_MAX];
  uint32_t     fill[BOOT_PROG_BLK_MAX];             // 칸 안에서 쓴 끝 (바이트)
  uint32_t     pos;                                 // 쓴 가장 먼 끝 → %
  uint32_t     bytes;
  uint32_t     erase_cnt;
  uint32_t     write_cnt;
  uint32_t     t_begin;
  uint32_t     t_end;
  char         msg[40];
} prog_t;

static prog_t   prog;
static uint32_t prog_seq_drawn = 0;
static uint32_t prog_draw_ms   = 0;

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

  // TE 동기를 끈다 (46). 켜 두면 st7305Write() 가 TE 까지 최대 ~37 ms 바쁜 대기 → 그동안 USB · cmd 가 멈춘다.
  // 받는 동안 10 Hz 로 그리면 시간의 1/3 을 잃는다. 부트로더 화면은 거의 멈춰 있어 찢어짐이 보이지 않는다
  st7305SetTeSync(false);
  cliAdd("boot", cliCmd);
  return true;
}

void bootModuleUpdate(void const *arg)
{
  (void)arg;

  if (!st7305IsInit())
    return;
  if (st7305IsBusy())                               // 앞 전송이 끝날 때까지 루프를 막지 않는다
    return;

  //-- 진행 화면 (46): 100 ms 마다, 바뀌었을 때만
  if (prog.state == PROG_DONE && millis() - prog.t_end >= 5000)
    prog.state = PROG_IDLE;                         // 끝난 화면은 5 초 (그 사이 점프하면 앱이 화면을 바꾼다)
  if (prog.state == PROG_FAIL && buttonGetData() != 0)
    prog.state = PROG_IDLE;                         // 실패 화면은 버튼을 누를 때까지
  if (prog.state != PROG_IDLE)
  {
    if (prog.seq == prog_seq_drawn || millis() - prog_draw_ms < 100)
      return;
    prog_seq_drawn = prog.seq;
    prog_draw_ms   = millis();
    pre_btn        = 0xFFFFFFFF;                    // 돌아가면 대기 화면을 바로 다시 그린다
    bootDrawProg();
    st7305Write(fb);
    draw_cnt++;
    return;
  }

  uint32_t btn = buttonGetData();
  bool     usb = usbIsConnect();

  if (btn == pre_btn && usb == pre_usb && millis() - pre_ms < 1000)
    return;

  pre_btn = btn;
  pre_usb = usb;
  pre_ms  = millis();
  bootDraw();
  st7305Write(fb);
  draw_cnt++;
}


//-- 진행 상태 (46). cmd 모듈이 부른다 — 값만 바꾸고 그리지 않는다
//
static uint32_t progBlkLen(uint32_t b)
{
  uint32_t ofs = b * BOOT_PROG_BLK_SIZE;
  return prog.size - ofs < BOOT_PROG_BLK_SIZE ? prog.size - ofs : BOOT_PROG_BLK_SIZE;
}

void bootProgBegin(uint8_t target, uint32_t size)
{
  memset(&prog, 0, offsetof(prog_t, msg));          // seq 도 0 이 되므로 아래에서 drawn 과 다르게 맞춘다
  prog.state   = PROG_RUN;
  prog.target  = target;
  prog.size    = size;
  prog.blk_cnt = (size + BOOT_PROG_BLK_SIZE - 1) / BOOT_PROG_BLK_SIZE;
  if (prog.blk_cnt > BOOT_PROG_BLK_MAX)
    prog.blk_cnt = BOOT_PROG_BLK_MAX;
  if (target == BOOT_TARGET_FW && prog.blk_cnt > 0)
    prog.blk[0] = BLK_ERASED;                       // BEGIN 이 TAG 섹터를 지웠다
  prog.t_begin = millis();
  snprintf(prog.msg, sizeof(prog.msg), "begin %d KB", (int)(size / 1024));
  prog.seq = prog_seq_drawn + 1;
}

void bootProgErase(uint32_t offset, uint32_t len)
{
  if (prog.state != PROG_RUN || len == 0)
    return;
  for (uint32_t b = offset / BOOT_PROG_BLK_SIZE; b <= (offset + len - 1) / BOOT_PROG_BLK_SIZE && b < prog.blk_cnt; b++)
  {
    prog.blk[b]  = BLK_ERASED;
    prog.fill[b] = 0;
  }
  prog.erase_cnt++;
  snprintf(prog.msg, sizeof(prog.msg), "erase 0x%06X", (unsigned)offset);
  prog.seq++;
}

void bootProgWrite(uint32_t offset, uint32_t len)
{
  uint32_t b = offset / BOOT_PROG_BLK_SIZE;

  if (prog.state != PROG_RUN)
    return;
  if (b < prog.blk_cnt)
  {
    uint32_t end = offset + len - b * BOOT_PROG_BLK_SIZE;
    if (end > prog.fill[b])
      prog.fill[b] = end;
    prog.blk[b] = prog.fill[b] >= progBlkLen(b) ? BLK_DONE : BLK_WRITE;
  }
  if (offset + len > prog.pos)
    prog.pos = offset + len;
  prog.bytes += len;
  prog.write_cnt++;
  snprintf(prog.msg, sizeof(prog.msg), "write 0x%06X", (unsigned)offset);
  prog.seq++;
}

void bootProgEnd(bool ok, const char *msg)
{
  if (prog.state != PROG_RUN)
    return;
  if (ok)
  {
    // 0xFF 뿐이라 보내지 않은 조각이 있어도 지운 칸은 다 된 것이다
    for (uint32_t b = 0; b < prog.blk_cnt; b++)
      if (prog.blk[b] != BLK_NONE)
        prog.blk[b] = BLK_DONE;
    prog.pos = prog.size;
  }
  prog.state = ok ? PROG_DONE : PROG_FAIL;
  prog.t_end = millis();
  snprintf(prog.msg, sizeof(prog.msg), "%s", msg != NULL ? msg : "");
  prog.seq++;
}

void bootProgFail(const char *msg)
{
  if (prog.state != PROG_RUN)
    return;
  prog.state = PROG_FAIL;
  prog.t_end = millis();
  snprintf(prog.msg, sizeof(prog.msg), "%s", msg != NULL ? msg : "fail");
  prog.seq++;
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


// 진행 화면 (46)
//
//   제목 · % (2 배) · 위치 막대 · 블록 지도 (64 KB 칸) · 범례 · 바이트 · 시간 · 마지막 동작
//
// 블록 지도 칸: 빈 네모 = 건드리지 않음 (같아서 건너뜀 · 아직), 가운데 점 = 지움, 아래부터 채움 = 쓰는 중, 꽉 참 = 다 씀.
// %·막대는 쓴 가장 먼 위치다. 바뀐 블록만 쓰므로 건너뛴 만큼 한 번에 뛴다 — 무엇을 썼는지는 지도가 보여 준다.
#define PROG_COLS     24
#define PROG_CELL_W   12
#define PROG_CELL_H   22
#define PROG_PITCH_X  14
#define PROG_PITCH_Y  26
#define PROG_LINE     16

static void progCell(int x, int y, uint8_t state, uint32_t fill, uint32_t len)
{
  fbRect(x, y, PROG_CELL_W, PROG_CELL_H);
  switch (state)
  {
    case BLK_ERASED:
      fbFill(x + PROG_CELL_W / 2 - 2, y + PROG_CELL_H / 2 - 2, 4, 4, true);
      break;
    case BLK_WRITE:
    {
      int h = (int)((uint64_t)fill * (PROG_CELL_H - 4) / (len ? len : 1));
      fbFill(x + 2, y + PROG_CELL_H - 2 - h, PROG_CELL_W - 4, h, true);
      break;
    }
    case BLK_DONE:
      fbFill(x, y, PROG_CELL_W, PROG_CELL_H, true);
      break;
    default:
      break;
  }
}

static void bootDrawProg(void)
{
  const char *what  = prog.target == BOOT_TARGET_FW ? "APP" : "ASSET";
  uint32_t    t_ms  = (prog.state == PROG_RUN ? millis() : prog.t_end) - prog.t_begin;
  int         pct   = prog.size ? (int)((uint64_t)prog.pos * 100 / prog.size) : 0;
  int         rows  = (int)((prog.blk_cnt + PROG_COLS - 1) / PROG_COLS);
  int         cols  = rows > 0 ? (int)((prog.blk_cnt + rows - 1) / rows) : 1;   // 줄마다 고르게 (25 칸 = 13 + 12)
  char        buf[40];

  if (pct > 100) pct = 100;
  memset(fb, 0x00, sizeof(fb));

  // 전체 높이를 세어 세로 가운데에 놓는다 (블록 줄 수에 따라 달라진다)
  //   제목 18 · 10 · % 36 · 12 · 막대 18 · 14 · 지도 · 12 · 범례 22 · 14 · 글 4 줄 (· 실패 안내)
  int h = 18 + 10 + 36 + 12 + 18 + 14 + (rows * PROG_PITCH_Y - (PROG_PITCH_Y - PROG_CELL_H)) + 12 + PROG_CELL_H + 14
          + 3 * PROG_LINE + 10 + 8 + 10;   // 실패 안내 줄 자리는 늘 둔다 — 실패 때 화면이 위로 밀리지 않게
  int y = (ST7305_HEIGHT - h) / 2;

  if (prog.state == PROG_RUN)
    snprintf(buf, sizeof(buf), "UPDATING %s", what);
  else
    snprintf(buf, sizeof(buf), "%s %s", what, prog.state == PROG_DONE ? "DONE" : "FAIL");
  fbTextCenter(y, &font_11x18, buf);
  y += 18 + 10;

  snprintf(buf, sizeof(buf), "%d%%", pct);
  fbTextScale(y, &font_11x18, 2, buf);
  y += 36 + 12;

  // 위치 막대
  const int bx = 32, bw = ST7305_WIDTH - 64, bh = 18;
  fbRect(bx, y, bw, bh);
  fbFill(bx + 2, y + 2, (int)((uint64_t)(bw - 4) * pct / 100), bh - 4, true);
  y += bh + 14;

  // 블록 지도
  for (uint32_t b = 0; b < prog.blk_cnt; b++)
  {
    int x  = bx + (int)(b % cols) * PROG_PITCH_X;
    int yy = y + (int)(b / cols) * PROG_PITCH_Y;
    progCell(x, yy, prog.blk[b], prog.fill[b], progBlkLen(b));
  }
  y += rows * PROG_PITCH_Y - (PROG_PITCH_Y - PROG_CELL_H) + 12;

  // 범례
  static const char *leg_str[] = {"same", "erased", "writing", "done"};
  for (int i = 0; i < 4; i++)
  {
    int x = bx + i * 84;
    progCell(x, y, (uint8_t)i, PROG_CELL_H / 2, PROG_CELL_H);
    fbText(x + 18, y + (PROG_CELL_H - 10) / 2, &font_07x10, true, "%s", leg_str[i]);
  }
  y += PROG_CELL_H + 14;

  uint32_t changed = 0;
  for (uint32_t b = 0; b < prog.blk_cnt; b++)
    if (prog.blk[b] != BLK_NONE) changed++;
  fbText(bx, y, &font_07x10, true, "BLOCKS : %d / %d changed (64 KB)", (int)changed, (int)prog.blk_cnt);
  y += PROG_LINE;
  fbText(bx, y, &font_07x10, true, "SENT   : %d KB of %d KB", (int)(prog.bytes / 1024), (int)(prog.size / 1024));
  y += PROG_LINE;
  fbText(bx, y, &font_07x10, true, "TIME   : %d.%d s", (int)(t_ms / 1000), (int)(t_ms % 1000 / 100));
  y += PROG_LINE;
  fbText(bx, y, &font_07x10, true, "%s %.36s", prog.state == PROG_FAIL ? "ERROR  :" : "STATUS :", prog.msg);
  y += 10 + 8;
  if (prog.state == PROG_FAIL)
    fbTextCenter(y, &font_07x10, "press any key");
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

  if (args->argc == 1 && args->isStr(0, "prog"))
  {
    static const char *st_str[]  = {"idle", "run", "done", "fail"};
    static const char  blk_chr[] = {'.', 'e', 'w', '#'};

    cliPrintf("state    : %s (%s)\n", st_str[prog.state], prog.target == BOOT_TARGET_FW ? "app" : "asset");
    cliPrintf("size     : %d B, pos %d, sent %d B\n", (int)prog.size, (int)prog.pos, (int)prog.bytes);
    cliPrintf("count    : erase %d, write %d\n", (int)prog.erase_cnt, (int)prog.write_cnt);
    cliPrintf("msg      : %s\n", prog.msg);
    cliPrintf("map      : ");
    for (uint32_t b = 0; b < prog.blk_cnt; b++)
      cliPrintf("%c", blk_chr[prog.blk[b]]);
    cliPrintf("   (. same  e erased  w writing  # done)\n");
    ret = true;
  }

  // 화면만 시험 — 플래시는 건드리지 않는다. delay() 가 boot 모듈 update 를 돌려 그린다 (43)
  if (args->argc >= 2 && args->isStr(0, "prog") && args->isStr(1, "demo"))
  {
    bool fail  = args->argc >= 3 && args->isStr(2, "fail");
    bool asset = args->argc >= 3 && args->isStr(2, "asset");

    cliPrintf("demo: %s, blocks 1 ~ 2 same%s\n", asset ? "asset 1556 KB" : "app 718 KB", fail ? ", fail at block 7" : "");
    bootProgBegin(asset ? BOOT_TARGET_ASSET : BOOT_TARGET_FW, (asset ? 1556 : 718) * 1024);
    for (uint32_t b = 0; b < prog.blk_cnt && cliKeepLoop(); b++)
    {
      if (b == 1 || b == 2) continue;               // 같은 블록 (건너뜀)
      bootProgErase(b * BOOT_PROG_BLK_SIZE, BOOT_PROG_BLK_SIZE);
      delay(250);
      for (uint32_t c = 0; c < BOOT_PROG_BLK_SIZE / 4096; c++)
      {
        uint32_t ofs = b * BOOT_PROG_BLK_SIZE + c * 4096;
        if (ofs >= prog.size) break;
        if (!asset && b == 0 && c == 0) continue;   // TAG 는 마지막
        if (fail && b == 7 && c == 5)
        {
          bootProgFail("write 0x075000 (demo)");
          cliPrintf("demo: fail\n");
          return;
        }
        bootProgWrite(ofs, 4096);
        delay(20);
      }
    }
    bootProgWrite(0, 4096);
    delay(100);
    bootProgEnd(true, "OK V261219R44 (demo)");
    cliPrintf("demo: done\n");
    ret = true;
  }

  if (!ret)
  {
    cliPrintf("boot info\n");
    cliPrintf("boot jump\n");
    cliPrintf("boot prog [demo [fail|asset]]\n");
  }
}
