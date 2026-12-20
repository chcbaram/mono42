/*
 * core_walnut.c
 *
 *  Walnut-CGB (https://github.com/Mr-PauI/Walnut-CGB, MIT) 코어 연결부
 *  walnut_cgb.h 수정 사항 ([nu40dk-kit] 주석):
 *    - WGB_ROM_READ/16/32 매크로: ROM 읽기를 콜백 대신 포인터 직접 읽기로 바꿀 수 있게 함
 *    - WGB_HOT 속성 자리 (RAM 실행 실험용, 기본 비활성)
 *  사운드: minigb_apu (gb/apu/minigb_apu, MIT), 16kHz int16 스테레오
 *
 *  [mono42] 11_game 에서 가져옴 (56). 코어 상태 (struct gb_s, GBC 면 약 50 KB) 는 정적으로 두지 않고
 *  gbCoreLoad 가 받은 자리 (게임 스레드가 빌려준 Lua SRAM 몫) 에 둔다 — 정적이면 그만큼 Lua 힙 SRAM 몫이 준다.
 */
#include "gb_core.h"

#include <string.h>
#include <stddef.h>


#define ENABLE_SOUND                1
#define ENABLE_LCD                  1
#define WALNUT_GB_12_COLOUR         GB_CGB_SUPPORT
#define WALNUT_FULL_GBC_SUPPORT     GB_CGB_SUPPORT
#define WALNUT_GB_HIGH_LCD_ACCURACY 1

// ROM 은 메모리에 있으므로 (mono42: PSRAM) 콜백 대신 포인터로 직접 읽는다 (Cortex-M33 은 비정렬 접근 지원)
static const uint8_t *rom_base;
#define WGB_ROM_BASE          rom_base      // 명령 가져오기 빠른 경로 (walnut_cgb.h wgb_fetch16)
#define WGB_ROM_READ(g, a)    (rom_base[(a)])
#define WGB_ROM_READ16(g, a)  (*(const uint16_t __attribute__((aligned(1))) *)(rom_base + (a)))
#define WGB_ROM_READ32(g, a)  (*(const uint32_t __attribute__((aligned(1))) *)(rom_base + (a)))

// 사운드: Walnut 이 사운드 레지스터(0xFF10~0xFF3F)를 읽고 쓸 때 minigb_apu 로 넘긴다
#include "minigb_apu.h"
static struct minigb_apu_ctx apu;
uint8_t audio_read(uint16_t addr)               { return minigb_apu_audio_read(&apu, addr); }
void    audio_write(uint16_t addr, uint8_t val) { minigb_apu_audio_write(&apu, addr, val); }

struct gb_s;                      // walnut_cgb.h 의 앞쪽 함수 원형이 구조체 정의보다 먼저 나옴
#include "walnut_cgb.h"


static struct gb_s      *p_gbs = NULL;
#define gb               (*p_gbs)
static gb_core_cfg_t     cfg;
static bool              run_dualfetch = true;
#if GB_CGB_SUPPORT
static uint8_t           cgb_shade[0x40];
static uint8_t           line_buf[160];
#endif




static uint8_t romRead(struct gb_s *p_gb, const uint_fast32_t addr)     { return rom_base[addr]; }
static uint16_t romRead16(struct gb_s *p_gb, const uint_fast32_t addr)  { return WGB_ROM_READ16(p_gb, addr); }
static uint32_t romRead32(struct gb_s *p_gb, const uint_fast32_t addr)  { return WGB_ROM_READ32(p_gb, addr); }

static uint8_t cartRamRead(struct gb_s *p_gb, const uint_fast32_t addr)
{
  return addr < cfg.cart_ram_size ? cfg.p_cart_ram[addr] : 0xFF;
}

static void cartRamWrite(struct gb_s *p_gb, const uint_fast32_t addr, const uint8_t val)
{
  if (addr < cfg.cart_ram_size) cfg.p_cart_ram[addr] = val;
}

static void gbError(struct gb_s *p_gb, const enum gb_error_e err, const uint16_t addr)
{
}

#if GB_CGB_SUPPORT
// [mono42] 색 → 5 단계 (0 흰 · 1 25 % · 2 50 % · 3 75 % · 4 검정). 밝기 L (0 ~ 255, Rec.601) 을 cgb_thr 로 자른다:
//   L >= thr[0] → 0, >= thr[1] → 1, >= thr[2] → 2, >= thr[3] → 3, 나머지 4.
//   11_game 은 같은 폭 4 칸 (16 마다) 이라 중간 밝기를 많이 쓰는 GBC 게임이 어두웠다 (56)
static uint8_t cgb_thr[4] = {GB_CGB_THR_DEF};

static void updateCgbShade(void)
{
  for (int i = 0; i < 0x40; i++)
  {
    uint16_t c = gb.cgb.fixPalette[i];
    uint32_t r = ((c >> 11) & 0x1F) * 255 / 31;
    uint32_t g = ((c >> 5)  & 0x3F) * 255 / 63;
    uint32_t b = ((c >> 0)  & 0x1F) * 255 / 31;
    uint32_t y = (r * 77 + g * 150 + b * 29) >> 8;
    uint8_t  s = 4;

    for (int k = 0; k < 4; k++)
    {
      if (y >= cgb_thr[k])
      {
        s = (uint8_t)k;
        break;
      }
    }
    cgb_shade[i] = s;
  }
}
#endif

static void lcdDrawLine(struct gb_s *p_gb, const uint8_t *pixels, const uint_fast8_t line)
{
#if GB_CGB_SUPPORT
  if (p_gb->cgb.cgbMode)
  {
    if (line == 0) updateCgbShade();
    for (int x = 0; x < 160; x++) line_buf[x] = cgb_shade[pixels[x]];
    cfg.line_cb(line, line_buf);
    return;
  }
#endif
  cfg.line_cb(line, pixels);
}




const char *gbCoreName(void)
{
  return GB_CGB_SUPPORT ? "walnut-cgb (gbc)" : "walnut-cgb (dmg)";
}

bool gbCoreLoad(const gb_core_cfg_t *p_cfg)
{
  cfg      = *p_cfg;
  rom_base = cfg.p_rom;
  if (cfg.p_state == NULL || cfg.state_size < sizeof(struct gb_s))
    return false;
  p_gbs = (struct gb_s *)cfg.p_state;

  if (gb_init(&gb, romRead, romRead16, romRead32, cartRamRead, cartRamWrite, gbError, NULL) != GB_INIT_NO_ERROR)
  {
    return false;
  }
  gb_init_lcd(&gb, lcdDrawLine);
  minigb_apu_audio_init(&apu);
  return true;
}

uint32_t gbCoreAudioGetFrame(int16_t *p_buf)
{
  minigb_apu_audio_callback(&apu, p_buf);
  return AUDIO_SAMPLES_TOTAL;
}

uint32_t gbCoreAudioFrameSamples(void)
{
  return AUDIO_SAMPLES_TOTAL;
}

void gbCoreRunFrame(void)
{
  if (run_dualfetch)
    gb_run_frame_dualfetch(&gb);
  else
    gb_run_frame(&gb);
}

void gbCoreSetJoypad(uint8_t pressed)
{
  gb.direct.joypad = ~pressed;    // Walnut: 0 = 눌림
}

void gbCoreSetFrameSkip(bool enable)
{
  gb.direct.frame_skip = enable;
}

// frame_skip 을 켜 두고 frame_skip_count 를 직접 넣으면 프레임 단위로 렌더링을 정할 수 있다.
//   gb_run_frame() 은 VBlank(LY=144) 에서 끝나고, 그 시점에 frame_skip_count 를 뒤집는다.
//   다음 프레임의 0~143 줄은 실행 직전에 넣은 값으로 렌더링 여부가 정해진다.
void gbCoreSetDrawNext(bool draw)
{
  gb.direct.frame_skip         = true;
  gb.display.frame_skip_count  = draw;
}

void gbCoreSetOption(const char *p_opt)
{
  if (strcmp(p_opt, "single") == 0) run_dualfetch = false;
  if (strcmp(p_opt, "dual") == 0)   run_dualfetch = true;
  if (strcmp(p_opt, "idle") == 0)   wgb_idle_off = false;    // 대기 루프 건너뛰기 (기본)
  if (strcmp(p_opt, "noidle") == 0) wgb_idle_off = true;
}

uint32_t gbCoreGetIdleCycles(void)
{
  return wgb_idle_skips;
}

bool gbCoreIsCgb(void)
{
#if GB_CGB_SUPPORT
  return gb.cgb.cgbMode ? true : false;
#else
  return false;
#endif
}

bool gbCoreIsDoubleSpeed(void)
{
#if GB_CGB_SUPPORT
  return gb.cgb.doubleSpeed ? true : false;
#else
  return false;
#endif
}

void gbCoreSetCgbThr(const uint8_t thr[4])
{
#if GB_CGB_SUPPORT
  memcpy(cgb_thr, thr, 4);
#endif
}

void gbCoreCgbPal(uint8_t luma[64], uint16_t rgb[64])
{
#if GB_CGB_SUPPORT
  for (int i = 0; i < 0x40; i++)
  {
    uint16_t c = gb.cgb.fixPalette[i];
    uint32_t r = ((c >> 11) & 0x1F) * 255 / 31;
    uint32_t g = ((c >> 5)  & 0x3F) * 255 / 63;
    uint32_t b = ((c >> 0)  & 0x1F) * 255 / 31;
    luma[i] = (uint8_t)((r * 77 + g * 150 + b * 29) >> 8);
    rgb[i]  = c;
  }
#endif
}

void gbCoreGetCgbThr(uint8_t thr[4])
{
#if GB_CGB_SUPPORT
  memcpy(thr, cgb_thr, 4);
#endif
}

uint32_t gbCoreStateSize(void)
{
  return sizeof(struct gb_s);
}

uint32_t gbCoreSaveSize(void)
{
  size_t n = 0;

  if (p_gbs == NULL || gb_get_save_size_s(p_gbs, &n) != 0)
    return 0;
  return (uint32_t)n;
}

void gbCoreTitle(char *p_out)                   // 16 자 + 0
{
  gb_get_rom_name(p_gbs, p_out);
}

// ── 상태 저장 (56, V261220R1) ──
//   struct gb_s · APU · 타이밍 정적 변수를 그대로 쓴다 (통째 방식). 그래서 코어 소스 (walnut_cgb.h) 를 고쳐
//   구조체 배치가 바뀌면 옛 상태는 gbCoreSnapTag() 가 달라 거절된다 (게임 자체 저장 .sav 는 상관없다).
//   불러올 때 함수 포인터 · priv 는 지금 펌웨어의 것으로 되돌리고, 속도용 캐시 (대기 루프 · BG 표) 는 비운다.
typedef struct
{
  uint32_t tick_pending;
  uint32_t tick_next;
  uint32_t tick_seq;
} snap_extra_t;

uint32_t gbCoreSnapSize(void)
{
  return sizeof(struct gb_s) + sizeof(struct minigb_apu_ctx) + sizeof(snap_extra_t);
}

uint32_t gbCoreSnapTag(void)                    // 배치 표식: 크기 · 주요 칸 위치 · 빌드 선택
{
  const uint32_t v[] = {sizeof(struct gb_s), sizeof(struct minigb_apu_ctx), sizeof(snap_extra_t),
                        offsetof(struct gb_s, cpu_reg), offsetof(struct gb_s, counter), offsetof(struct gb_s, wram),
                        offsetof(struct gb_s, vram), offsetof(struct gb_s, hram_io), offsetof(struct gb_s, display),
                        offsetof(struct gb_s, direct), GB_CGB_SUPPORT, WALNUT_GB_HIGH_LCD_ACCURACY};
  uint32_t h = 2166136261u;

  for (uint32_t k = 0; k < sizeof(v) / sizeof(v[0]); k++)
    h = (h ^ v[k]) * 16777619u;
  return h;
}

void gbCoreSnapSave(uint8_t *p_out)
{
  snap_extra_t ex = {wgb_tick_pending, wgb_tick_next, wgb_tick_seq};

  memcpy(p_out, p_gbs, sizeof(struct gb_s));
  p_out += sizeof(struct gb_s);
  memcpy(p_out, &apu, sizeof(apu));
  p_out += sizeof(apu);
  memcpy(p_out, &ex, sizeof(ex));
}

bool gbCoreSnapLoad(const uint8_t *p_in, uint32_t len)
{
  struct gb_s *g = p_gbs;
  snap_extra_t ex;

  if (g == NULL || len != gbCoreSnapSize())
    return false;

  // 이 펌웨어의 주소들 (저장한 펌웨어와 다를 수 있다)
  __typeof__(g->gb_rom_read)           rd8   = g->gb_rom_read;
  __typeof__(g->gb_rom_read_16bit)     rd16  = g->gb_rom_read_16bit;
  __typeof__(g->gb_rom_read_32bit)     rd32  = g->gb_rom_read_32bit;
  __typeof__(g->gb_cart_ram_read)      crd   = g->gb_cart_ram_read;
  __typeof__(g->gb_cart_ram_write)     cwr   = g->gb_cart_ram_write;
  __typeof__(g->gb_error)              err   = g->gb_error;
  __typeof__(g->gb_serial_tx)          stx   = g->gb_serial_tx;
  __typeof__(g->gb_serial_rx)          srx   = g->gb_serial_rx;
  __typeof__(g->gb_bootrom_read)       boot  = g->gb_bootrom_read;
  __typeof__(g->display.lcd_draw_line) line  = g->display.lcd_draw_line;
  void                                *priv  = g->direct.priv;

  memcpy(g, p_in, sizeof(struct gb_s));
  p_in += sizeof(struct gb_s);
  memcpy(&apu, p_in, sizeof(apu));
  p_in += sizeof(apu);
  memcpy(&ex, p_in, sizeof(ex));

  g->gb_rom_read           = rd8;
  g->gb_rom_read_16bit     = rd16;
  g->gb_rom_read_32bit     = rd32;
  g->gb_cart_ram_read      = crd;
  g->gb_cart_ram_write     = cwr;
  g->gb_error              = err;
  g->gb_serial_tx          = stx;
  g->gb_serial_rx          = srx;
  g->gb_bootrom_read       = boot;
  g->display.lcd_draw_line = line;
  g->direct.priv           = priv;

  wgb_tick_pending = ex.tick_pending;
  wgb_tick_next    = ex.tick_next;
  wgb_tick_seq     = ex.tick_seq;
  wgb_idle_start   = 0xFFFF;                    // 대기 루프 찾기는 처음부터
  wgb_idle_jr      = 0xFFFF;
  wgb_idle_bank    = 0;
  wgb_idle_cyc     = 0;
  wgb_bg_lut_pal   = 0xFFFFFFFF;                // BG 표를 다시 만든다
  return true;
}
