/*
 * i2s.c — 소리 내기, 앰프 MAX98357A (33)
 *
 * 공용 i2s.h · mixer.h (11_game 판) 그대로. mixer.c 도 11_game 것이다.
 *
 *   i2sWrite(ch) → 믹서 (채널마다 링 버퍼) → DMA 인터럽트가 4 ms 씩 섞음 → 링 버퍼 → PIO2 → 앰프
 *
 * 데이터는 int16_t 스테레오 {왼쪽, 오른쪽}. 길이 · 빈 자리는 모두 int16_t 개수다 (프레임 수 x 2).
 * 앰프는 좌우를 더해 스피커 하나로 낸다 (SD_MODE 의 1.1 MΩ).
 *
 * 스레드가 아니라 인터럽트가 섞는다 → 화면 그리기 · 게임이 길어져도 소리가 밀리지 않는다.
 * DMA 채널 하나가 링 버퍼 (블록 4 개) 를 끝없이 돈다. 블록 하나를 다 보낼 때마다 인터럽트가 나고
 * 방금 다 보낸 블록을 새로 채운다 → 소리는 블록 3 개 (16 kHz 에서 12 ms) 뒤에 나온다.
 *
 * ★ 내장 플래시를 지우는 동안 (50 ms, 24) 은 인터럽트가 막혀 링 버퍼의 같은 소리가 되풀이된다.
 *   소리가 나는 중에는 nvsSet() 을 부르지 않는다.
 *
 * 앰프는 소리가 있을 때만 켠다. 켠 뒤 블록 몇 개는 빈 소리를 보내 첫 소리가 잘리지 않게 하고,
 * AMP_OFF_MS 동안 소리가 없으면 끈다.
 *
 * 런타임 (54) 은 게임 프레임마다 쌓인 양이 목표에 모자라는 만큼 m42_snd_mix() 로 만들어 좌우에 복사해
 * 넣는다. CLI `i2s stream` 이 같은 일을 흉내 낸다 (docs/33-audio.md).
 */
#include "i2s.h"


#ifdef _USE_HW_I2S
#include "cli.h"
#include "gpio.h"
#include "mixer.h"
#include "nvs.h"
#include "hardware/dma.h"
#include "hardware/pio.h"
#include "i2s_tx.pio.h"
#include <math.h>


#define I2S_PIO             pio2
#define I2S_DMA_IRQ_IDX     3
#define I2S_DMA_IRQ         DMA_IRQ_3         // 혼자 쓴다 (LCD = 1, SD = 2)
#define I2S_CORE            0                 // 인터럽트를 받는 코어. 코어 1 은 게임 몫 (55)

#define I2S_BLOCK_FRAMES    64                // 16 kHz 에서 4 ms
#define I2S_BLOCK_SAMPLES   (I2S_BLOCK_FRAMES * 2)
#define I2S_BLOCK_CNT       4
#define I2S_RING_BITS       10                // 링 버퍼 크기 (바이트) 의 2 의 지수
#define I2S_RATE_DEFAULT    16000             // 런타임 M42_SND_RATE
#define I2S_AMP_OFF_MS      2000
#define I2S_AMP_ON_BLOCKS   4
#define I2S_TONE_PEAK       8000              // 런타임 합성 채널 하나의 최대와 같다

#define I2S_CFG_NAME        "i2s_cfg"
#define I2S_VOLUME_DEFAULT  30

_Static_assert(I2S_BLOCK_CNT * I2S_BLOCK_SAMPLES * 2 == (1 << I2S_RING_BITS), "ring size");


typedef struct
{
  int16_t volume;
} i2s_cfg_t;


#if CLI_USE(HW_I2S)
static void cliI2s(cli_args_t *args);
#endif
static void i2sDmaIsr(void);

static bool              is_init     = false;
static volatile bool     is_started  = false;
static uint32_t          sample_rate = I2S_RATE_DEFAULT;
static volatile uint32_t clk_sys_hz  = 0;             // 분주를 계산했을 때의 clk_sys
static i2s_cfg_t         i2s_cfg     = {.volume = I2S_VOLUME_DEFAULT};

static uint              pio_sm;
static int               dma_ch      = -1;
static mixer_t           mixer;
static int16_t           ring_buf[I2S_BLOCK_CNT][I2S_BLOCK_SAMPLES] __attribute__((aligned(1 << I2S_RING_BITS)));

// 아래는 인터럽트가 쓴다
static uint32_t          ring_wr     = 0;
static uint32_t          pre_isr_us  = 0;
static uint32_t          idle_blocks = 0;
static uint32_t          amp_wait    = 0;
static volatile bool     is_amp_on   = false;
static volatile uint32_t isr_cnt     = 0;
static volatile uint32_t late_cnt    = 0;             // 인터럽트가 늦어 같은 소리가 되풀이된 횟수
static volatile uint32_t isr_max_us  = 0;




static void i2sSetClock(void)
{
  clk_sys_hz = clock_get_hz(clk_sys);
  pio_sm_set_clkdiv(I2S_PIO, pio_sm, (float)clk_sys_hz / (sample_rate * 64));
}

static bool i2sHwInit(void)
{
  const uint64_t clk_pins = (1ull << MONO42_I2S_BCLK_PIN) | (1ull << MONO42_I2S_LRCLK_PIN);
  const uint64_t all_pins = clk_pins | (1ull << MONO42_I2S_DIN_PIN);
  pio_sm_config  c;
  int            offset;
  int            sm;

  _Static_assert(MONO42_I2S_LRCLK_PIN == MONO42_I2S_BCLK_PIN + 1, "side-set needs BCLK, LRCLK in a row");

  // 핀이 45 · 46 이라 이 PIO 블록은 GPIO 16 ~ 47 을 본다 (DIN 26 도 들어간다)
  if (pio_set_gpio_base(I2S_PIO, 16) != PICO_OK)
    return false;
  sm     = pio_claim_unused_sm(I2S_PIO, false);
  offset = pio_add_program(I2S_PIO, &i2s_tx_program);
  dma_ch = dma_claim_unused_channel(false);
  if (sm < 0 || offset < 0 || dma_ch < 0)
    return false;
  pio_sm = sm;

  pio_gpio_init(I2S_PIO, MONO42_I2S_BCLK_PIN);
  pio_gpio_init(I2S_PIO, MONO42_I2S_LRCLK_PIN);
  pio_gpio_init(I2S_PIO, MONO42_I2S_DIN_PIN);

  c = i2s_tx_program_get_default_config(offset);
  sm_config_set_out_pins(&c, MONO42_I2S_DIN_PIN, 1);
  sm_config_set_sideset_pins(&c, MONO42_I2S_BCLK_PIN);
  sm_config_set_out_shift(&c, false, true, 32);
  sm_config_set_fifo_join(&c, PIO_FIFO_JOIN_TX);
  pio_sm_init(I2S_PIO, pio_sm, offset, &c);
  pio_sm_set_pins_with_mask64(I2S_PIO, pio_sm, 0, all_pins);
  pio_sm_set_pindirs_with_mask64(I2S_PIO, pio_sm, all_pins, all_pins);
  pio_sm_exec(I2S_PIO, pio_sm, pio_encode_jmp(offset + i2s_tx_offset_entry_point));
  i2sSetClock();

  dma_channel_config d = dma_channel_get_default_config(dma_ch);
  channel_config_set_transfer_data_size(&d, DMA_SIZE_32);
  channel_config_set_read_increment(&d, true);
  channel_config_set_write_increment(&d, false);
  channel_config_set_ring(&d, false, I2S_RING_BITS);
  channel_config_set_dreq(&d, pio_get_dreq(I2S_PIO, pio_sm, true));
  channel_config_set_high_priority(&d, true);
  dma_channel_configure(dma_ch, &d, &I2S_PIO->txf[pio_sm], ring_buf,
                        dma_encode_transfer_count_with_self_trigger(I2S_BLOCK_FRAMES), false);

  // 처리기는 켠 코어에서 돈다
  UBaseType_t affinity = vTaskCoreAffinityGet(NULL);
  vTaskCoreAffinitySet(NULL, 1 << I2S_CORE);
  while (get_core_num() != I2S_CORE)
    taskYIELD();
  dma_irqn_set_channel_enabled(I2S_DMA_IRQ_IDX, dma_ch, true);
  irq_set_exclusive_handler(I2S_DMA_IRQ, i2sDmaIsr);
  irq_set_enabled(I2S_DMA_IRQ, true);
  vTaskCoreAffinitySet(NULL, affinity);

  pre_isr_us = micros();
  dma_channel_start(dma_ch);
  pio_sm_set_enabled(I2S_PIO, pio_sm, true);
  return true;
}

bool i2sInit(void)
{
  mixerInit(&mixer);
  i2sCfgLoad();

  is_init    = i2sHwInit();
  is_started = is_init;

  logPrintf("[%s] i2sInit()\n", is_init ? "OK" : "E_");
  logPrintf("     %d Hz, volume %d, dma %d\n", (int)sample_rate, i2s_cfg.volume, dma_ch);

#if CLI_USE(HW_I2S)
  cliAdd("i2s", cliI2s);
#endif
  return is_init;
}

static void i2sSetAmp(bool enable)
{
  gpioPinWrite(AMP_SD_MODE, enable ? _DEF_HIGH : _DEF_LOW);
  is_amp_on = enable;
}

// 블록 하나를 채운다 (인터럽트)
static void i2sFillBlock(int16_t *p_block)
{
  bool is_sound = mixerAvailable(&mixer) > 0;

  if (!is_started)
  {
    for (int i = 0; i < MIXER_MAX_CH; i++)            // 남은 소리를 버린다
      mixer.buf[i].out = mixer.buf[i].in;
    is_sound    = false;
    idle_blocks = UINT32_MAX / 2;
  }

  if (is_sound)
  {
    idle_blocks = 0;
    if (!is_amp_on)
    {
      i2sSetAmp(true);
      amp_wait = I2S_AMP_ON_BLOCKS;
    }
    if (amp_wait == 0)
    {
      mixerRead(&mixer, p_block, I2S_BLOCK_SAMPLES);
      return;
    }
    amp_wait--;
  }
  else if (is_amp_on && ++idle_blocks > I2S_AMP_OFF_MS * (sample_rate / 1000) / I2S_BLOCK_FRAMES)
  {
    i2sSetAmp(false);
  }
  memset(p_block, 0, I2S_BLOCK_SAMPLES * sizeof(int16_t));
}

static void i2sDmaIsr(void)
{
  uint32_t now_us = micros();
  uint32_t play;

  dma_irqn_acknowledge_channel(I2S_DMA_IRQ_IDX, dma_ch);

  if (now_us - pre_isr_us > (I2S_BLOCK_CNT - 1) * I2S_BLOCK_FRAMES * 1000 / (sample_rate / 1000))
    late_cnt++;
  pre_isr_us = now_us;
  isr_cnt++;

  if (clk_sys_hz != clock_get_hz(clk_sys))            // `clock set` (25)
    i2sSetClock();

  play = (dma_hw->ch[dma_ch].read_addr - (uint32_t)ring_buf) / sizeof(ring_buf[0]) % I2S_BLOCK_CNT;
  while (ring_wr != play)
  {
    i2sFillBlock(ring_buf[ring_wr]);
    ring_wr = (ring_wr + 1) % I2S_BLOCK_CNT;
  }

  now_us = micros() - now_us;
  if (now_us > isr_max_us) isr_max_us = now_us;
}

bool i2sIsInit(void)
{
  return is_init;
}

bool i2sStart(void)
{
  if (is_init)
    is_started = true;
  return is_started;
}

// 쌓인 소리를 버리고 앰프를 끈다
bool i2sStop(void)
{
  is_started = false;
  if (is_init)
    delay(2 * I2S_BLOCK_FRAMES * 1000 / sample_rate + 1);
  return true;
}

bool i2sIsBusy(void)
{
  return mixerAvailable(&mixer) > 0;
}

bool i2sCfgLoad(void)
{
  bool ret = nvsGet(I2S_CFG_NAME, &i2s_cfg, sizeof(i2s_cfg));

  if (!ret)
    i2s_cfg.volume = I2S_VOLUME_DEFAULT;
  i2sSetVolume(i2s_cfg.volume);
  return ret;
}

// ★ 플래시에 쓴다. 설정 화면을 닫을 때처럼 소리가 없을 때 부른다
bool i2sCfgSave(void)
{
  return nvsSet(I2S_CFG_NAME, &i2s_cfg, sizeof(i2s_cfg));
}

int16_t i2sGetVolume(void)
{
  return i2s_cfg.volume;
}

bool i2sSetVolume(int16_t volume)
{
  i2s_cfg.volume = constrain(volume, 0, 100);
  return mixerSetVolume(&mixer, i2s_cfg.volume);
}

// 쌓여 있던 소리는 새 속도로 나간다. 깨끗이 바꾸려면 먼저 i2sStop()
bool i2sSetSampleRate(uint32_t freq)
{
  if (!is_init || freq < 8000 || freq > 48000)
    return false;

  sample_rate = freq;
  i2sSetClock();
  return true;
}

uint32_t i2sGetSampleRate(void)
{
  return sample_rate;
}

// 빈 채널. HW_I2S_CH_GAME 은 게임 소리 전용이라 주지 않는다 (54) — 게임이 잠깐 멈춰 비었을 때
// 메뉴 소리가 그 채널을 잡으면 두 쪽이 한 링 버퍼에 같이 쓰게 된다
int8_t i2sGetEmptyChannel(void)
{
  for (int8_t ch = 0; ch < MIXER_MAX_CH; ch++)
  {
#ifdef HW_I2S_CH_GAME
    if (ch == HW_I2S_CH_GAME)
      continue;
#endif
    if (mixerIsEmpty(&mixer, ch))
      return ch;
  }
  return -1;
}

uint32_t i2sGetFrameSize(void)
{
  return I2S_BLOCK_SAMPLES;
}

uint32_t i2sAvailableForWrite(uint8_t ch)
{
  return mixerAvailableForWrite(&mixer, ch);
}

bool i2sWrite(uint8_t ch, int16_t *p_data, uint32_t length)
{
  return mixerWrite(&mixer, ch, p_data, length);
}

uint32_t i2sWriteTimeout(uint8_t ch, int16_t *p_data, uint32_t length, uint32_t timeout)
{
  uint32_t pre_time = millis();
  uint32_t index    = 0;

  while (index < length && is_started)
  {
    uint32_t wr_len = cmin(mixerAvailableForWrite(&mixer, ch), length - index);

    wr_len &= ~1u;                                    // 좌우가 어긋나지 않게
    if (wr_len > 0)
    {
      mixerWrite(&mixer, ch, &p_data[index], wr_len);
      index += wr_len;
      continue;
    }
    if (millis() - pre_time >= timeout)
      break;
    delay(1);
  }
  return index;
}

// 사인파 한 조각. 이어 부르면 이어진다
static void i2sToneFill(int16_t *p_data, uint32_t frames, float *p_phase, float freq_hz, float peak)
{
  float step = 2.0f * (float)M_PI * freq_hz / sample_rate;

  for (uint32_t i = 0; i < frames; i++)
  {
    int16_t value = (int16_t)(sinf(*p_phase) * peak);

    p_data[i * 2 + 0] = value;
    p_data[i * 2 + 1] = value;
    *p_phase += step;
    if (*p_phase > 2.0f * (float)M_PI) *p_phase -= 2.0f * (float)M_PI;
  }
}

// 소리가 끝날 때까지 기다린다. volume 0 ~ 100 은 전체 음량과 따로다
bool i2sPlayBeep(uint32_t freq_hz, uint16_t volume, uint32_t time_ms)
{
  int8_t   ch    = i2sGetEmptyChannel();
  uint32_t total = sample_rate * time_ms / 1000;
  uint32_t fade  = cmin(sample_rate * 3 / 1000, total / 2);       // 딸깍 소리를 막는다
  float    peak  = (float)I2S_TONE_PEAK * cmin(volume, 100) / 100;
  float    phase = 0;
  int16_t  buf[I2S_BLOCK_SAMPLES];

  if (!is_started || ch < 0)
    return false;

  for (uint32_t pos = 0; pos < total;)
  {
    uint32_t n = cmin(total - pos, I2S_BLOCK_FRAMES);

    i2sToneFill(buf, n, &phase, (float)freq_hz, freq_hz > 0 ? peak : 0);
    for (uint32_t i = 0; i < n; i++)
    {
      uint32_t edge = cmin(pos + i, total - 1 - (pos + i));

      if (edge < fade)
      {
        buf[i * 2 + 0] = buf[i * 2 + 0] * (int32_t)edge / (int32_t)fade;
        buf[i * 2 + 1] = buf[i * 2 + 0];
      }
    }
    if (i2sWriteTimeout(ch, buf, n * 2, 500) != n * 2)
      return false;
    pos += n;
  }
  while (is_started && !mixerIsEmpty(&mixer, ch))
    delay(1);
  return true;
}

// octave 1 ~ 8, note 1 ~ 12 (1 = 도, 10 = 라). 4 옥타브 라 = 440 Hz
bool i2sPlayNote(int8_t octave, int8_t note, uint16_t volume, uint32_t time_ms)
{
  octave = constrain(octave, 1, 8);
  note   = constrain(note, 1, 12);
  return i2sPlayBeep((uint32_t)(55.0f * powf(2.0f, (octave - 1) + (note - 10) / 12.0f) + 0.5f), volume, time_ms);
}




#if CLI_USE(HW_I2S)
#ifdef _USE_HW_FATFS
#include "ff.h"

static uint16_t getLe16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t getLe32(const uint8_t *p) { return (uint32_t)getLe16(p) | (uint32_t)getLe16(p + 2) << 16; }

// SD 의 WAV (PCM 16비트, 모노 · 스테레오, 8 ~ 48 kHz)
static void i2sPlayWav(const char *p_path)
{
  static FIL     file;
  static int16_t rd_buf[512];
  static int16_t wr_buf[1024];
  uint8_t        head[16];
  uint32_t       ch_cnt   = 0;
  uint32_t       rate     = 0;
  uint32_t       bits     = 0;
  uint32_t       format   = 0;
  uint32_t       data_len = 0;
  uint32_t       old_rate = sample_rate;
  uint32_t       empty    = 0;
  uint32_t       rd_max   = 0;
  int8_t         ch       = i2sGetEmptyChannel();
  UINT           len;
  FRESULT        res;

  res = f_open(&file, p_path, FA_READ);
  if (res != FR_OK)
  {
    cliPrintf("open fail (%d)\n", res);
    return;
  }

  if (f_read(&file, head, 12, &len) == FR_OK && len == 12 && memcmp(head, "RIFF", 4) == 0 && memcmp(&head[8], "WAVE", 4) == 0)
  {
    while (f_read(&file, head, 8, &len) == FR_OK && len == 8)
    {
      uint32_t size = getLe32(&head[4]);
      FSIZE_t  next = f_tell(&file) + size + (size & 1);

      if (memcmp(head, "data", 4) == 0)
      {
        data_len = size;
        break;
      }
      if (memcmp(head, "fmt ", 4) == 0 && f_read(&file, head, 16, &len) == FR_OK && len == 16)
      {
        format = getLe16(&head[0]);
        ch_cnt = getLe16(&head[2]);
        rate   = getLe32(&head[4]);
        bits   = getLe16(&head[14]);
      }
      if (f_lseek(&file, next) != FR_OK)
        break;
    }
  }
  cliPrintf("%d Hz, %d ch, %d bit, %d KB\n", (int)rate, (int)ch_cnt, (int)bits, (int)(data_len / 1024));

  if (ch < 0 || data_len == 0 || format != 1 || bits != 16 || ch_cnt < 1 || ch_cnt > 2 || !i2sSetSampleRate(rate))
  {
    cliPrintf("not supported\n");
    f_close(&file);
    return;
  }

  for (bool is_first = true; data_len > 0 && cliKeepLoop(); is_first = false)
  {
    uint32_t pre_us = micros();
    uint32_t cnt;

    if (f_read(&file, rd_buf, cmin(data_len, sizeof(rd_buf)), &len) != FR_OK || len == 0)
      break;
    pre_us = micros() - pre_us;
    if (pre_us > rd_max) rd_max = pre_us;
    data_len -= len;
    cnt       = len / 2;

    if (!is_first && mixerIsEmpty(&mixer, ch))
      empty++;
    if (ch_cnt == 1)
    {
      for (uint32_t i = 0; i < cnt; i++)
        wr_buf[i * 2 + 0] = wr_buf[i * 2 + 1] = rd_buf[i];
      i2sWriteTimeout(ch, wr_buf, cnt * 2, 1000);
    }
    else
    {
      i2sWriteTimeout(ch, rd_buf, cnt, 1000);
    }
  }
  f_close(&file);

  if (data_len > 0)
    i2sStop();                                        // 키를 눌러 멈췄다
  while (i2sIsBusy() && is_started)
    delay(1);
  delay(20);                                          // 링 버퍼에 남은 것까지 나간 뒤에 속도를 되돌린다
  i2sSetSampleRate(old_rate);
  i2sStart();
  cliPrintf("empty %d, sd read max %d us\n", (int)empty, (int)rd_max);
}
#endif

// 런타임 (54) 이 할 일을 흉내 낸다: 27 fps 프레임마다 쌓인 양이 목표에 모자라는 만큼 16 kHz 모노를 만들어 넣는다.
// stall_ms 를 주면 10 프레임마다 그만큼 더 늦는다 (게임이 느려질 때)
static void i2sStream(uint32_t time_sec, uint32_t stall_ms)
{
  const uint32_t frame_us  = 1000000 / 27;
  const uint32_t target    = sample_rate * 100 / 1000 * 2;        // 100 ms
  const uint16_t note_hz[] = {262, 330, 392, 523, 392, 330};
  static int16_t buf[I2S_BLOCK_SAMPLES];
  int8_t         ch        = i2sGetEmptyChannel();
  float          phase     = 0;
  uint32_t       frame     = 0;
  uint32_t       made      = 0;
  uint32_t       empty     = 0;
  uint32_t       min_fill  = UINT32_MAX;
  uint32_t       pre_late  = late_cnt;
  uint32_t       begin_us  = micros();
  uint32_t       next_us   = begin_us;

  if (ch < 0)
  {
    cliPrintf("no channel\n");
    return;
  }

  while (micros() - begin_us < time_sec * 1000000 && cliKeepLoop())
  {
    uint32_t fill = MIXER_MAX_BUF_LEN - 1 - i2sAvailableForWrite(ch);

    if (frame > 0)
    {
      if (fill < min_fill) min_fill = fill;
      if (fill < 2) empty++;
    }
    while (fill < target)
    {
      i2sToneFill(buf, I2S_BLOCK_FRAMES, &phase, note_hz[(made / 4096) % 6], I2S_TONE_PEAK);
      i2sWrite(ch, buf, I2S_BLOCK_SAMPLES);
      fill += I2S_BLOCK_SAMPLES;
      made += I2S_BLOCK_FRAMES;
    }

    frame++;
    next_us += frame_us + ((frame % 10 == 0) ? stall_ms * 1000 : 0);
    if ((int32_t)(next_us - micros()) > 0)
      delay((next_us - micros()) / 1000);
  }
  cliPrintf("frames %d, made %d Hz, min fill %d ms, empty %d, late %d\n", (int)frame,
            (int)((uint64_t)made * 1000000 / (micros() - begin_us)), (int)(min_fill / 2 * 1000 / sample_rate),
            (int)empty, (int)(late_cnt - pre_late));
}

void cliI2s(cli_args_t *args)
{
  bool ret = false;

  if (args->argc == 1 && args->isStr(0, "info"))
  {
    uint32_t pre_cnt = isr_cnt;
    uint32_t pre_us  = micros();

    delay(200);
    pre_us  = micros() - pre_us;
    pre_cnt = isr_cnt - pre_cnt;

    cliPrintf("init    : %d, started %d, amp %s\n", is_init, is_started, is_amp_on ? "on" : "off");
    cliPrintf("rate    : %d Hz (measured %d)\n", (int)sample_rate,
              (int)((uint64_t)pre_cnt * I2S_BLOCK_FRAMES * 1000000 / pre_us));
    cliPrintf("volume  : %d\n", i2s_cfg.volume);
    cliPrintf("latency : %d ms\n", (int)((I2S_BLOCK_CNT - 1) * I2S_BLOCK_FRAMES * 1000 / sample_rate));
    cliPrintf("isr     : max %d us, late %d\n", (int)isr_max_us, (int)late_cnt);
    ret = true;
  }

  if ((args->argc == 1 || args->argc == 2) && args->isStr(0, "volume"))
  {
    if (args->argc == 2)
    {
      i2sSetVolume(args->getData(1));
      cliPrintf("save    : %s\n", i2sCfgSave() ? "OK" : "FAIL");
    }
    cliPrintf("volume  : %d\n", i2sGetVolume());
    ret = true;
  }

  if (args->argc == 3 && args->isStr(0, "beep"))
  {
    if (!i2sPlayBeep(args->getData(1), 100, args->getData(2)))
      cliPrintf("fail\n");
    ret = true;
  }

  if (args->argc == 1 && args->isStr(0, "melody"))
  {
    const uint16_t hz[] = {262, 196, 196, 220, 196, 0, 247, 262};
    const uint16_t ms[] = {250, 125, 125, 250, 250, 250, 250, 250};

    for (int i = 0; i < 8 && cliKeepLoop(); i++)
    {
      i2sPlayBeep(hz[i], 100, ms[i]);
      delay(ms[i] * 3 / 10);
    }
    ret = true;
  }

  if ((args->argc == 2 || args->argc == 3) && args->isStr(0, "stream"))
  {
    i2sStream(args->getData(1), args->argc == 3 ? args->getData(2) : 0);
    ret = true;
  }

#ifdef _USE_HW_FATFS
  if (args->argc == 2 && args->isStr(0, "wav"))
  {
    i2sPlayWav(args->getStr(1));
    ret = true;
  }
#endif

  if (!ret)
  {
    cliPrintf("i2s info\n");
    cliPrintf("i2s volume [0~100]          (saved)\n");
    cliPrintf("i2s beep hz ms\n");
    cliPrintf("i2s melody\n");
    cliPrintf("i2s wav /file.wav\n");
    cliPrintf("i2s stream sec [stall_ms]   (27 fps game host)\n");
  }
}
#endif

#endif
