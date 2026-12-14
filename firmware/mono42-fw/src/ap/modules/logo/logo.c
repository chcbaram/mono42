#include "logo.h"
#include "module.h"
#include <stdlib.h>
#include <string.h>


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
  return true;
}

bool logoIsPlaying(void)
{
  return is_playing;
}

void logoModuleUpdate(void const *arg)
{
  (void)arg;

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

  if (!ret)
  {
    cliPrintf("logo info\n");
    cliPrintf("logo play\n");
  }
}
#endif

#endif
