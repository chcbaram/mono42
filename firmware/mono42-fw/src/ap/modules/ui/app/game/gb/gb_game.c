#include "gb_game.h"
#include "gb_core.h"
#include "mem.h"
#include "ui/gfx/gfx.h"
#include "service/storage/storage.h"
#include "ff.h"
#include <string.h>
#include <stdio.h>


/*
 * gb_game — 게임보이 · 컬러 한 판 (56). 설명은 gb_game.h
 */


#define AUDIO_BUF_MAX   640                                  // 스테레오 표본 (16 kHz 한 프레임 = 534)
#define ALIGN8(x)       (((x) + 7u) & ~7u)
#define STATE_MAGIC     0x3153344Du                          // "M4S1" — 상태 저장 파일 (<이름>.st1)
#define STATE_VER       1


static bool      is_open   = false;
static uint8_t  *p_rom     = NULL;                           // PSRAM
static uint8_t  *p_fb      = NULL;                           // 받은 자리
static uint8_t  *p_cart    = NULL;                           // 받은 자리
static uint32_t  save_size = 0;
static bool      can_save  = false;
static bool      is_cgb    = false;                       // 컬러로 돈다 (onLine 이 5 단계)
static uint32_t  save_hash = 0;                              // 마지막으로 읽었거나 쓴 카트 RAM
static char      save_path[STORAGE_PATH_MAX];
static int16_t   audio_buf[AUDIO_BUF_MAX];
static uint32_t  audio_n   = 0;
static uint8_t   dither[2][256];                             // 4 화소 (2 비트씩, 왼쪽이 위 비트) → 위 · 아래 줄 1 바이트
static gb_game_info_t info;
static char      state_path[STORAGE_PATH_MAX];
static uint32_t  rom_hash  = 0;                              // 0 = 아직 안 셈 (상태 저장 때 한 번)

// 상태 저장 파일 머리 (56, V261220R1). 뒤에 코어 상태 (gbCoreSnapSize) + 카트 RAM (cart_size)
typedef struct
{
  uint32_t magic;
  uint16_t ver;
  uint16_t hdr_size;
  uint32_t core_tag;                                         // 코어 배치 표식 — 다르면 거절
  uint32_t core_size;
  uint32_t cart_size;
  uint32_t rom_size;                                         // 롬 크기 · 해시 — 다른 게임이면 거절
  uint32_t rom_hash;
  uint32_t data_hash;                                        // 머리 뒤 전부 (FNV-1a) — 깨졌으면 거절
  uint8_t  year, month, day, hour, min, sec;                 // 저장한 시각 (year 0 = 모름)
  uint8_t  rsv[2];
} state_hdr_t;




static uint32_t hashMem(const uint8_t *p, uint32_t n)       // FNV-1a
{
  uint32_t h = 2166136261u;

  for (uint32_t k = 0; k < n; k++)
    h = (h ^ p[k]) * 16777619u;
  return h;
}

static void makeDither(void)
{
  // shade 별 2x2 무늬 (1 = 검정): [shade][줄] 2 비트 (왼쪽, 오른쪽). 11_game 과 같다
  static const uint8_t pat[4][2] = {{0x0, 0x0}, {0x2, 0x0}, {0x2, 0x1}, {0x3, 0x3}};

  for (int v = 0; v < 256; v++)
  {
    for (int row = 0; row < 2; row++)
    {
      uint8_t b = 0;
      for (int p = 0; p < 4; p++)
        b |= pat[(v >> (6 - p * 2)) & 3][row] << (6 - p * 2);
      dither[row][v] = b;
    }
  }
}

// 한 줄 (160 화소) → fb 두 줄. DMG: shade = pixels[x] & 3 (4 단계 표). CGB: 0 ~ 4 (5 단계, 화소마다)
static void onLine(uint8_t line, const uint8_t *pixels)
{
  uint8_t *d0 = &p_fb[(GB_SCR_Y + line * 2) * GFX_STRIDE + GB_SCR_X / 8];
  uint8_t *d1 = d0 + GFX_STRIDE;

  if (is_cgb)
  {
    // 2x2 무늬 (1 = 검정): [단계][줄] 2 비트 (왼쪽, 오른쪽) — 0 · 25 · 50 · 75 · 100 %
    static const uint8_t pat5[5][2] = {{0x0, 0x0}, {0x2, 0x0}, {0x2, 0x1}, {0x3, 0x1}, {0x3, 0x3}};

    for (int x = 0; x < GB_LCD_WIDTH / 4; x++, pixels += 4)
    {
      uint8_t a = 0, b = 0;
      for (int p = 0; p < 4; p++)
      {
        uint8_t v = pixels[p] > 4 ? 4 : pixels[p];
        a |= pat5[v][0] << (6 - p * 2);
        b |= pat5[v][1] << (6 - p * 2);
      }
      d0[x] = a;
      d1[x] = b;
    }
    return;
  }

  for (int x = 0; x < GB_LCD_WIDTH / 4; x++, pixels += 4)
  {
    uint8_t v = (uint8_t)(((pixels[0] & 3) << 6) | ((pixels[1] & 3) << 4) | ((pixels[2] & 3) << 2) | (pixels[3] & 3));
    d0[x] = dither[0][v];
    d1[x] = dither[1][v];
  }
}

static void pathExt(const char *rom_path, const char *ext, char *out, uint32_t n)
{
  const char *dot   = strrchr(rom_path, '.');
  const char *slash = strrchr(rom_path, '/');
  int         len   = (dot != NULL && (slash == NULL || dot > slash)) ? (int)(dot - rom_path) : (int)strlen(rom_path);

  snprintf(out, n, "%.*s%s", len, rom_path, ext);
}

void gbGameSavePath(const char *rom_path, char *out, uint32_t n)
{
  pathExt(rom_path, ".sav", out, n);
}

void gbGameStatePath(const char *rom_path, char *out, uint32_t n)
{
  pathExt(rom_path, ".st1", out, n);
}

uint32_t gbGameStateSize(void)
{
  return gbCoreStateSize();
}

bool gbGameOpen(const char *path, bool save, void *p_mem, uint32_t mem_size, char *err, uint32_t err_len)
{
  FILINFO        fi;
  uint32_t       len, t0 = millis();
  uint8_t       *p     = (uint8_t *)p_mem;
  uint32_t       state = ALIGN8(gbCoreStateSize());
  gb_core_cfg_t  cfg;

  gbGameClose();
  memset(&info, 0, sizeof(info));
  if (dither[1][0xFF] == 0)
    makeDither();

  if (f_stat(path, &fi) != FR_OK || fi.fsize < 0x150 || fi.fsize > 8u * 1024 * 1024)
  {
    snprintf(err, err_len, "rom: %s", path);
    return false;
  }
  if ((p_rom = memMalloc((uint32_t)fi.fsize)) == NULL)
  {
    snprintf(err, err_len, "rom %d KB: no psram", (int)(fi.fsize / 1024));
    return false;
  }
  if (!storageLoad(path, p_rom, (uint32_t)fi.fsize, &len) || len != fi.fsize)
  {
    snprintf(err, err_len, "rom read: %s", path);
    gbGameClose();
    return false;
  }
  info.rom_size = len;
  info.load_ms  = millis() - t0;

  // 받은 자리: [코어 상태][화면][카트 RAM]
  if (mem_size < state + GFX_FB_SIZE + GB_CART_RAM_MAX)
  {
    snprintf(err, err_len, "mem %d < %d", (int)mem_size, (int)(state + GFX_FB_SIZE + GB_CART_RAM_MAX));
    gbGameClose();
    return false;
  }
  p_fb   = p + state;
  p_cart = p_fb + ALIGN8(GFX_FB_SIZE);
  memset(p_fb, 0, GFX_FB_SIZE);
  memset(p_cart, 0xFF, GB_CART_RAM_MAX);
  gfxRect(p_fb, GB_SCR_X - 3, GB_SCR_Y - 3, GB_LCD_WIDTH * 2 + 6, GB_LCD_HEIGHT * 2 + 6, 1, GFX_BLACK);

  memset(&cfg, 0, sizeof(cfg));
  cfg.p_rom         = p_rom;
  cfg.p_state       = p;
  cfg.state_size    = mem_size;
  cfg.p_cart_ram    = p_cart;
  cfg.cart_ram_size = GB_CART_RAM_MAX;
  cfg.line_cb       = onLine;
  if (!gbCoreLoad(&cfg))
  {
    snprintf(err, err_len, "core: bad rom header");
    gbGameClose();
    return false;
  }
  if (gbCoreAudioFrameSamples() > AUDIO_BUF_MAX)
  {
    snprintf(err, err_len, "audio %d > %d", (int)gbCoreAudioFrameSamples(), AUDIO_BUF_MAX);
    gbGameClose();
    return false;
  }

  save_size = gbCoreSaveSize();
  if (save_size > GB_CART_RAM_MAX)
    save_size = GB_CART_RAM_MAX;
  gbGameSavePath(path, save_path, sizeof(save_path));
  gbGameStatePath(path, state_path, sizeof(state_path));
  rom_hash = 0;
  if (save_size > 0 && storageLoad(save_path, p_cart, save_size, &len) && len != save_size)
    memset(p_cart, 0xFF, GB_CART_RAM_MAX);                   // 크기가 다르면 버린다 (다른 롬의 것)
  save_hash = hashMem(p_cart, save_size);
  can_save  = save;

  gbCoreTitle(info.title);
  info.is_cgb     = gbCoreIsCgb();
  is_cgb          = info.is_cgb;
  info.save_size  = save_size;
  info.state_size = gbCoreStateSize();
  info.mem_used   = state + ALIGN8(GFX_FB_SIZE) + GB_CART_RAM_MAX;
  is_open         = true;
  return true;
}

bool gbGameIsOpen(void)
{
  return is_open;
}

bool gbGameSaveFlush(void)
{
  uint32_t h;

  if (!is_open || save_size == 0 || !can_save)
    return true;
  h = hashMem(p_cart, save_size);
  if (h == save_hash)
    return true;
  if (!storageSave(save_path, p_cart, save_size))
    return false;
  save_hash = h;
  return true;
}

void gbGameClose(void)
{
  if (is_open && !gbGameSaveFlush())
    logPrintf("[E_] gb save %s\n", save_path);
  is_open = false;
  is_cgb  = false;
  if (p_rom != NULL)
  {
    memFree(p_rom);
    p_rom = NULL;
  }
  p_fb      = NULL;
  p_cart    = NULL;
  save_size = 0;
}

void gbGameSetKeys(uint32_t m)
{
  uint8_t j = 0;

  if (m & (1 << BTN_A))      j |= GB_JOY_A;
  if (m & (1 << BTN_B))      j |= GB_JOY_B;
  if (m & (1 << BTN_SELECT)) j |= GB_JOY_SELECT;
  if (m & (1 << BTN_START))  j |= GB_JOY_START;
  if (m & (1 << BTN_RIGHT))  j |= GB_JOY_RIGHT;
  if (m & (1 << BTN_LEFT))   j |= GB_JOY_LEFT;
  if (m & (1 << BTN_UP))     j |= GB_JOY_UP;
  if (m & (1 << BTN_DOWN))   j |= GB_JOY_DOWN;
  gbCoreSetJoypad(j);
}

uint32_t gbGameFrame(bool draw)
{
  uint32_t t0 = micros();

  gbCoreSetDrawNext(draw);
  gbCoreRunFrame();
  audio_n = gbCoreAudioGetFrame(audio_buf);
  return micros() - t0;
}

uint32_t gbGameAudio(const int16_t **pp)
{
  *pp = audio_buf;
  return audio_n;
}

const uint8_t *gbGameFb(void)
{
  return p_fb;
}

void gbGameSetOption(const char *p_opt)
{
  gbCoreSetOption(p_opt);
}

void gbGameSetCgbThr(const uint8_t thr[4])
{
  gbCoreSetCgbThr(thr);
}

bool gbGameCgbPal(uint8_t luma[64], uint16_t rgb[64])
{
  if (!is_open || !is_cgb)
    return false;
  gbCoreCgbPal(luma, rgb);
  return true;
}

void gbGameGetCgbThr(uint8_t thr[4])
{
  gbCoreGetCgbThr(thr);
}

void gbGameCover(uint8_t *dst, int dst_stride)
{
  for (int y = 0; y < GFX_H / 2; y++)
  {
    const uint8_t *s0 = &p_fb[y * 2 * GFX_STRIDE];
    const uint8_t *s1 = s0 + GFX_STRIDE;
    uint8_t       *d  = &dst[y * dst_stride];

    memset(d, 0, dst_stride);
    for (int x = 0; x < GFX_W / 2; x++)
    {
      int sx  = x * 2;
      int cnt = ((s0[sx >> 3] >> (7 - (sx & 7))) & 1) + ((s0[sx >> 3] >> (6 - (sx & 7))) & 1) +
                ((s1[sx >> 3] >> (7 - (sx & 7))) & 1) + ((s1[sx >> 3] >> (6 - (sx & 7))) & 1);
      if (cnt >= 2)
        d[x >> 3] |= 0x80 >> (x & 7);
    }
  }
}

void gbGameGetInfo(gb_game_info_t *p)
{
  *p = info;
}

// ── 상태 저장 (56, V261220R1) ──
//   <이름>.st1 = 머리 + 코어 상태 (통째) + 카트 RAM. 칸은 하나. 쓰기는 storageSave (중간에 꺼져도 앞의 것이 남는다).
//   불러오면 카트 RAM 도 그 시점으로 돌아가고, 다음 gbGameSaveFlush 때 .sav 에도 쓴다 (다른 에뮬레이터와 같다).

static uint32_t romHash(void)
{
  if (rom_hash == 0)
  {
    rom_hash = hashMem(p_rom, info.rom_size);
    if (rom_hash == 0)
      rom_hash = 1;
  }
  return rom_hash;
}

bool gbGameStateSave(char *err, uint32_t n)
{
  uint32_t     core  = gbCoreSnapSize();
  uint32_t     total = sizeof(state_hdr_t) + core + save_size;
  uint8_t     *buf;
  state_hdr_t *h;
  bool         ok;

  if (!is_open)
  {
    snprintf(err, n, "not open");
    return false;
  }
  if ((buf = memMalloc(total)) == NULL)
  {
    snprintf(err, n, "no mem %d KB", (int)(total / 1024));
    return false;
  }
  h = (state_hdr_t *)buf;
  memset(h, 0, sizeof(*h));
  h->magic     = STATE_MAGIC;
  h->ver       = STATE_VER;
  h->hdr_size  = sizeof(*h);
  h->core_tag  = gbCoreSnapTag();
  h->core_size = core;
  h->cart_size = save_size;
  h->rom_size  = info.rom_size;
  h->rom_hash  = romHash();
  gbCoreSnapSave(buf + sizeof(*h));
  memcpy(buf + sizeof(*h) + core, p_cart, save_size);
  h->data_hash = hashMem(buf + sizeof(*h), core + save_size);
#ifdef _USE_HW_RTC
  rtc_info_t t;
  if (rtcIsTimeSet() && rtcGetInfo(&t))
  {
    h->year = t.date.year; h->month = t.date.month; h->day = t.date.day;
    h->hour = t.time.hours; h->min = t.time.minutes; h->sec = t.time.seconds;
  }
#endif
  ok = storageSave(state_path, buf, total);
  memFree(buf);
  if (!ok)
    snprintf(err, n, "sd write");
  return ok;
}

bool gbGameStateLoad(char *err, uint32_t n)
{
  uint32_t     core = gbCoreSnapSize();
  uint32_t     max  = sizeof(state_hdr_t) + core + GB_CART_RAM_MAX;
  uint32_t     len  = 0;
  uint8_t     *buf;
  state_hdr_t *h;
  bool         ok = false;

  if (!is_open)
  {
    snprintf(err, n, "not open");
    return false;
  }
  if ((buf = memMalloc(max)) == NULL)
  {
    snprintf(err, n, "no mem %d KB", (int)(max / 1024));
    return false;
  }
  h = (state_hdr_t *)buf;
  if (!storageLoad(state_path, buf, max, &len))
    snprintf(err, n, "no state");
  else if (len < sizeof(*h) || h->magic != STATE_MAGIC || h->ver != STATE_VER || h->hdr_size != sizeof(*h))
    snprintf(err, n, "bad file");
  else if (h->rom_size != info.rom_size || h->rom_hash != romHash())
    snprintf(err, n, "other game");
  else if (h->core_tag != gbCoreSnapTag() || h->core_size != core)
    snprintf(err, n, "old core");
  else if (h->cart_size != save_size || len != sizeof(*h) + core + save_size)
    snprintf(err, n, "bad size");
  else if (h->data_hash != hashMem(buf + sizeof(*h), core + save_size))
    snprintf(err, n, "broken");
  else if (!gbCoreSnapLoad(buf + sizeof(*h), core))
    snprintf(err, n, "core load");
  else
  {
    memcpy(p_cart, buf + sizeof(*h) + core, save_size);
    ok = true;
  }
  memFree(buf);
  return ok;
}

bool gbGameStateInfo(gb_state_info_t *p)
{
  FIL         f;
  UINT        br = 0;
  state_hdr_t h;

  memset(p, 0, sizeof(*p));
  if (!is_open || f_open(&f, state_path, FA_READ) != FR_OK)
    return false;
  if (f_read(&f, &h, sizeof(h), &br) == FR_OK && br == sizeof(h) && h.magic == STATE_MAGIC)
  {
    p->exists = true;
    p->size   = (uint32_t)f_size(&f);
    p->usable = h.ver == STATE_VER && h.hdr_size == sizeof(h) && h.rom_size == info.rom_size &&
                h.core_tag == gbCoreSnapTag() && h.core_size == gbCoreSnapSize() && h.cart_size == save_size;
    p->year = h.year; p->month = h.month; p->day = h.day;
    p->hour = h.hour; p->min = h.min; p->sec = h.sec;
  }
  f_close(&f);
  return p->exists;
}
