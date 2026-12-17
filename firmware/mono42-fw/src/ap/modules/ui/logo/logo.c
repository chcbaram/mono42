#include "logo.h"
#include "module.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "mem.h"
#include "ui/app/game/game.h"


#ifdef _USE_HW_ST7305


/*
 * logo — 부팅 로고 애니메이션 (31)
 *
 * 그림은 logo_img.c (tools/logo/gif2logo.py 가 GIF 에서 만든다). 화면 가운데, 바탕은 logo_img.bg (기본 흰색).
 * 스레드 없이 update 로 돈다: 프레임 시각이 되면 그 프레임까지 풀어서 st7305Write().
 * 프레임은 경과 시간으로 고른다 — TE (약 27 Hz) 가 GIF 간격 (30 ms) 보다 느려도 전체 길이는 같다.
 * 끝나면 버퍼를 돌려준다. CLI `logo play` 로 다시 본다.
 */


static bool logoModuleInit(void);
static void logoModuleUpdate(void const *arg);
static bool logoDecode(uint8_t *p_frame, uint32_t *p_index);
#if CLI_USE(HW_ST7305)
static void cliCmd(cli_args_t *args);
#endif

MODULE_DEF(logo)
{
  .name     = "logo",
  .priority = MODULE_PRI_NORMAL,
  .init     = logoModuleInit,
  .update   = logoModuleUpdate,
};

static bool     is_playing = false;
static uint8_t *p_fb       = NULL;
static uint8_t *p_frame    = NULL;
static uint32_t data_index = 0;
static int32_t  frame_cur  = -1;
static uint32_t begin_ms   = 0;
static uint32_t shown_cnt  = 0;

// ── 부팅음 (55) ──
//
// 로고가 BARAM 다섯 글자를 0.3 초 간격으로 찍을 때마다 한 음 (C6 D6 E6 G6 A6, 오음계로 올라감),
// 다 쓰고 나면 두 음 G6 → C7 로 맺는다 — 4 + 2 (MONO42). 멜로디는 사용자 확인 (2026-12-18).
// 소리는 두 판: chip (기본, 사용자가 고름 — 각진 사각파) 과 synth (런타임 신디사이저: epiano + bell, strings, piano 화음).
// 런타임은 게임 스레드에서만 부를 수 있어 gameSynthRequest 로 미리 만들고 (첫 음이 1.26 초라 넉넉), 좌우에 시차를
// 둔 메아리를 더해 update 가 채널에 들어가는 만큼씩 넣는다. 로고 시작부터의 시각에 맞춰 넣는다.
#define BOOT_SND_MS   4200

#define N(at, len, part, key, vel) {at, len, part, key, vel}
static const game_note_t boot_notes[] = {
  N(1260, 260, 0, 84, 100), N(1260, 260, 1, 96, 40),      // B   C6
  N(1260, 2000, 2, 60, 45), N(1260, 2000, 2, 67, 40),     //     strings C4 G4
  N(1560, 260, 0, 86, 100), N(1560, 260, 1, 98, 40),      // A   D6
  N(1860, 260, 0, 88, 100), N(1860, 260, 1, 100, 40),     // R   E6
  N(1860, 1400, 2, 76, 35),                               //     strings E5
  N(2160, 260, 0, 91, 100), N(2160, 260, 1, 103, 40),     // A   G6
  N(2460, 260, 0, 93, 100), N(2460, 260, 1, 105, 40),     // M   A6
  N(2820, 120, 0, 91, 110),                               // 4   G6
  N(2950, 900, 0, 96, 110), N(2950, 1200, 1, 96, 90),     // 2   C7 (epiano + bell)
  N(2950, 900, 3, 72, 60), N(2950, 900, 3, 76, 55), N(2950, 900, 3, 79, 55),   // piano C5 E5 G5
  N(2950, 900, 2, 48, 40),                                //     strings C3
};
#undef N

static game_synth_t boot_synth = {
  .inst     = {"epiano", "bell", "strings", "piano"},
  .notes    = boot_notes,
  .note_cnt = sizeof(boot_notes) / sizeof(boot_notes[0]),
};

// 처음 판 (chip): 같은 멜로디를 홀수 배음만의 사각파 (1비트 느낌) 로, 끝음만 종처럼. 사용자가 이쪽을 골랐다 (기본)
typedef struct
{
  uint16_t at_ms;
  float    hz;
  uint16_t len_ms;
  uint16_t tau_ms;
  bool     bell;
} chip_note_t;

static const chip_note_t chip_notes[] = {
  {1260, 1046.50f,  60,  40, false},         // B   C6
  {1560, 1174.66f,  60,  40, false},         // A   D6
  {1860, 1318.51f,  60,  40, false},         // R   E6
  {2160, 1567.98f,  60,  40, false},         // A   G6
  {2460, 1760.00f,  60,  40, false},         // M   A6
  {2820, 1567.98f, 110,  70, false},         // 4   G6
  {2950, 2093.00f, 750, 300, true},          // 2   C7
};

enum {SND_CHIP, SND_SYNTH};

static int16_t *p_snd     = NULL;             // 모노 (런타임 표본율)
static uint8_t  snd_style = SND_CHIP;
static uint8_t  snd_made  = 0xFF;             // p_snd 에 든 판
static uint32_t snd_len   = 0;
static uint32_t snd_pos   = 0;
static int8_t   snd_ch    = -1;
static bool     snd_on    = true;

static void chipMake(uint32_t rate)
{
  memset(p_snd, 0, snd_len * sizeof(int16_t));
  for (uint32_t k = 0; k < sizeof(chip_notes) / sizeof(chip_notes[0]); k++)
  {
    const chip_note_t *b   = &chip_notes[k];
    uint32_t           at  = rate * b->at_ms / 1000;
    uint32_t           len = rate * b->len_ms / 1000;
    float              w   = 2.0f * 3.14159265f * b->hz / rate;
    float              att = rate * 0.003f;
    float              dec = rate * b->tau_ms / 1000.0f;

    for (uint32_t i = 0; i < len && at + i < snd_len; i++)
    {
      float env  = (i < att ? i / att : 1.0f) * expf(-(float)i / dec);
      float tail = (len - i < att) ? (len - i) / att : 1.0f;
      float x    = w * i;
      float v;

      if (b->bell)
        v = sinf(x) + 0.25f * sinf(2 * x) * expf(-(float)i / (dec * 0.4f));
      else
      {
        v = sinf(x);                                       // 사각파의 홀수 배음, 7 kHz 아래만 (16 kHz 표본)
        for (int h = 3; h * b->hz < 7000.0f; h += 2)
          v += sinf(h * x) / h;
        v *= 0.8f;
      }
      int32_t s = p_snd[at + i] + (int32_t)(6000.0f * v * env * tail);
      p_snd[at + i] = s > 32767 ? 32767 : s < -32768 ? -32768 : (int16_t)s;
    }
  }
  boot_synth.is_done = true;                               // 바로 쓸 수 있다
}

static void bootSndStart(void)
{
  uint32_t rate = i2sGetSampleRate();

  snd_ch = -1;
  if (!snd_on)
    return;
  if (p_snd == NULL)
  {
    snd_len = rate * BOOT_SND_MS / 1000;
    if ((p_snd = memMalloc(snd_len * sizeof(int16_t))) == NULL)
      return;
  }
  if (snd_made != snd_style)
  {
    snd_made = snd_style;
    if (snd_style == SND_CHIP)
    {
      chipMake(rate);
      snd_pos = 0;
      snd_ch  = i2sGetEmptyChannel();
      return;
    }
    boot_synth.out     = p_snd;
    boot_synth.n       = snd_len;
    boot_synth.is_done = false;
    if (!gameSynthRequest(&boot_synth))          // 게임 중이면 소리 없이
    {
      snd_made = 0xFF;
      return;
    }
  }
  snd_pos = 0;
  snd_ch  = i2sGetEmptyChannel();
}

static int16_t clip16(int32_t v)
{
  return v > 32767 ? 32767 : v < -32768 ? -32768 : (int16_t)v;
}

// 들어가는 만큼 넣는다. 왼쪽 170 ms · 오른쪽 230 ms 메아리 (0.22) 를 더해 스테레오로.
// 로고 시작부터의 시각보다 늦게 된 몫은 건너뛴다
static void bootSndFeed(void)
{
  static int16_t st[256];
  uint32_t       rate = i2sGetSampleRate();
  uint32_t       dl   = rate * 170 / 1000, dr = rate * 230 / 1000;

  if (snd_ch < 0 || p_snd == NULL || !boot_synth.is_done)
    return;
  if (snd_pos == 0)
  {
    uint32_t now = (uint32_t)((uint64_t)(millis() - begin_ms) * rate / 1000);
    snd_pos = now < snd_len ? now : snd_len;
  }
  while (snd_pos < snd_len)
  {
    uint32_t room = i2sAvailableForWrite(snd_ch) / 2;
    uint32_t n    = room < 128 ? room : 128;
    if (n > snd_len - snd_pos)
      n = snd_len - snd_pos;
    if (n == 0)
      break;
    for (uint32_t k = 0; k < n; k++)
    {
      uint32_t i = snd_pos + k;
      int32_t  d = p_snd[i];
      int32_t  l = d, r = d;
      if (snd_made == SND_SYNTH)
      {
        l += i >= dl ? p_snd[i - dl] * 22 / 100 : 0;
        r += i >= dr ? p_snd[i - dr] * 22 / 100 : 0;
      }
      st[k * 2 + 0] = clip16(l);
      st[k * 2 + 1] = clip16(r);
    }
    if (!i2sWrite(snd_ch, st, n * 2))
      break;
    snd_pos += n;
  }
  if (snd_pos >= snd_len)
    snd_ch = -1;
}




bool logoModuleInit(void)
{
#if CLI_USE(HW_ST7305)
  cliAdd("logo", cliCmd);
#endif
  return logoPlay();
}

bool logoPlay(void)
{
  uint32_t frame_size = logo_img.width / 8 * logo_img.height;

  if (is_playing || !st7305IsInit())
    return false;

  p_fb    = malloc(ST7305_FB_SIZE);
  p_frame = malloc(frame_size);
  if (p_fb == NULL || p_frame == NULL)
  {
    free(p_fb);
    free(p_frame);
    p_fb = p_frame = NULL;
    return false;
  }

  memset(p_fb, logo_img.bg, ST7305_FB_SIZE);
  memset(p_frame, logo_img.bg, frame_size);
  data_index = 0;
  frame_cur  = -1;
  shown_cnt  = 0;
  begin_ms   = millis();
  is_playing = true;
  bootSndStart();
  return true;
}

bool logoIsPlaying(void)
{
  return is_playing;
}

void logoModuleUpdate(void const *arg)
{
  (void)arg;

  bootSndFeed();                                     // 로고가 끝나도 소리는 끝까지
  if (!is_playing)
    return;

  int32_t target = (millis() - begin_ms) / logo_img.delay_ms;
  if (target >= logo_img.frames)
    target = logo_img.frames - 1;
  if (target <= frame_cur)
    return;

  while (frame_cur < target)
  {
    if (!logoDecode(p_frame, &data_index))
      break;
    frame_cur++;
  }

  // 가운데에 놓는다 (가로는 바이트 단위)
  uint32_t stride = logo_img.width / 8;
  uint32_t ox     = (ST7305_WIDTH - logo_img.width) / 2 / 8;
  uint32_t oy     = (ST7305_HEIGHT - logo_img.height) / 2;
  for (uint32_t y = 0; y < logo_img.height; y++)
  {
    memcpy(&p_fb[(oy + y) * ST7305_FB_STRIDE + ox], &p_frame[y * stride], stride);
  }
  st7305Write(p_fb);
  shown_cnt++;

  if (frame_cur >= logo_img.frames - 1)
  {
    st7305WaitDone(100);
    logPrintf("[OK] logo %d/%d frames, %d ms\n", (int)shown_cnt, logo_img.frames,
              (int)(millis() - begin_ms));
    free(p_fb);
    free(p_frame);
    p_fb = p_frame = NULL;
    is_playing     = false;
  }
}

// 다음 프레임 하나를 p_frame 에 XOR 로 푼다 (gif2logo.py 의 토큰)
bool logoDecode(uint8_t *p_frame, uint32_t *p_index)
{
  uint32_t       frame_size = logo_img.width / 8 * logo_img.height;
  const uint8_t *p_data     = logo_img.p_data;
  uint32_t       i          = *p_index;
  uint32_t       pos        = 0;

  while (pos < frame_size && i < logo_img.size)
  {
    uint8_t t = p_data[i++];
    if (t < 0x80)
    {
      pos += t + 1;
    }
    else
    {
      uint32_t n = t - 0x7F;
      for (uint32_t k = 0; k < n && pos < frame_size && i < logo_img.size; k++)
      {
        p_frame[pos++] ^= p_data[i++];
      }
    }
  }
  *p_index = i;
  return pos == frame_size;
}


#if CLI_USE(HW_ST7305)
void cliCmd(cli_args_t *args)
{
  bool ret = false;

  if (args->argc == 1 && args->isStr(0, "info"))
  {
    cliPrintf("image    : %d x %d, %d frames, %d ms, %d B\n", logo_img.width, logo_img.height,
              logo_img.frames, logo_img.delay_ms, (int)logo_img.size);
    cliPrintf("playing  : %s, frame %d, shown %d\n", is_playing ? "yes" : "no", (int)frame_cur,
              (int)shown_cnt);
    ret = true;
  }

  if (args->argc == 1 && args->isStr(0, "play"))
  {
    cliPrintf("logo play %s\n", logoPlay() ? "OK" : "Fail");
    ret = true;
  }

  if (args->argc >= 1 && args->isStr(0, "sound"))
  {
    if (args->argc == 2 && args->isStr(1, "chip"))  { snd_style = SND_CHIP;  snd_on = true; }
    else if (args->argc == 2 && args->isStr(1, "synth")) { snd_style = SND_SYNTH; snd_on = true; }
    else if (args->argc == 2)
      snd_on = args->isStr(1, "on");
    cliPrintf("boot sound %s, %s, %d ms, ch %d, pos %d/%d (logo play to hear)\n", snd_on ? "on" : "off",
              snd_style == SND_CHIP ? "chip" : "synth", BOOT_SND_MS, (int)snd_ch, (int)snd_pos, (int)snd_len);
    ret = true;
  }

  if (!ret)
  {
    cliPrintf("logo info\n");
    cliPrintf("logo play\n");
    cliPrintf("logo sound [on|off|chip|synth]\n");
  }
}
#endif

#endif
