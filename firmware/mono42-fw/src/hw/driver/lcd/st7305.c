/*
 * st7305.c — 4.2" RLCD ST7305 (400x300 1비트) 저수준 드라이버 (31)
 *
 * 핀   : SPI1 SCK · MOSI, CS · DC · RST · TE (보드 헤더 MONO42_LCD_*)
 * 초기화 값: 제조사 예제 (st7305InitPanel 위). 03 시험 펌웨어에서 뜬 값은 회색 무늬가 깜빡여 바꿨다 (31-lcd.md)
 *
 * 화면 방향
 *   패널은 원래 가로 300 화소 x 400 줄. 우리 화면 (x, y) → 패널 (px = y, py = 399 - x) (03 의 회전 2).
 *
 * 패널 1비트 형식
 *   주소 하나 = 가로 12 화소 x 2 줄 = 3 바이트. 한 줄 쌍 = 75 바이트, 200 쌍 = 15000 바이트.
 *   바이트 하나 = 가로 4 화소 x 2 줄: bit7 = (px0, 윗줄), bit6 = (px0, 아랫줄), bit5 = (px1, 윗줄) ...
 *
 * 묶기 (st7305Pack)
 *   패널 바이트 하나는 fb 의 같은 바이트 열, 이웃한 두 열 (x 짝수 · 홀수) 의 4 줄에서 온다.
 *   fb 4 줄의 같은 바이트 열을 32비트로 모아 이웃 비트를 맞바꾼 뒤 2비트씩 꺼내면 패널 바이트 4개가 나온다.
 *   화소 하나씩 돌리던 03 시험 (11.5 ~ 12.6 ms) 대신 바이트 단위. SRAM 에서 돈다.
 *   `st7305 check` 가 화소 단위 기준 변환과 비교한다.
 *
 * 전송
 *   패널 버퍼 (SRAM 15000 B) → SPI1 TX DMA. 끝나면 DMA_IRQ_1 (공유 처리기) 에서 SPI 가 다 밀어낼 때까지
 *   기다렸다가 CS 를 올린다. 전송 중에 명령을 보내지 않도록 API 는 모두 앞 전송을 기다린다.
 *
 * TE (GPIO35)
 *   0x35 0x00 = V-blank 에만 TE. 올라가는 에지를 센다 (raw 처리기라 다른 GPIO 인터럽트와 같이 산다).
 *   TE 동기를 켜면 보내기 전에 다음 TE 를 기다린다 — 패널이 화면을 다시 그리는 중에 쓰지 않게.
 *
 * SPI 속도는 clk_peri 에서 나눈다. `clock set` 으로 clk_peri 가 바뀌면 다음 st7305Write() 에서 다시 맞춘다.
 */
#include "st7305.h"


#ifdef _USE_HW_ST7305
#include "cli.h"
#include "log.h"
#include "mem.h"
#include "hardware/spi.h"
#include "hardware/dma.h"
#include "hardware/gpio.h"
#include "hardware/irq.h"
#include "hardware/clocks.h"
#include "hardware/xip_cache.h"
#include "hardware/sync.h"
#include <stdlib.h>
#include <string.h>


#if CLI_USE(HW_ST7305)
static void cliCmd(cli_args_t *args);
#endif

#define LCD_SPI           spi1
#define PNL_W             300                 // 패널 원래 방향 가로 화소
#define PNL_H             400                 // 줄
#define PNL_PAIR_BYTES    (PNL_W / 4)         // 줄 쌍 하나 = 75 바이트
#define PNL_BYTES         (PNL_PAIR_BYTES * PNL_H / 2)
#define PNL_COL_START     0x12                // 25 주소 x 12 = 300 화소 → 0x12 ~ 0x2A (03 실측)
#define TE_TIMEOUT_US     50000               // TE 약 27 Hz (37 ms) — 그보다 길게

static bool     is_init    = false;
static bool     te_sync    = true;
static bool     is_invert  = false;
static int      dma_ch     = -1;
static uint32_t spi_hz     = HW_ST7305_SPI_HZ;
static uint32_t spi_peri   = 0;               // 속도를 맞출 때의 clk_peri

static volatile bool     tx_busy  = false;
static volatile uint32_t tx_begin = 0;
static volatile uint32_t tx_us    = 0;        // 마지막 전송 시간
static volatile uint32_t te_count = 0;
static volatile uint32_t te_last  = 0;        // 마지막 TE 시각 (us)
static volatile uint32_t te_period = 0;       // TE 간격 (us)

static uint32_t pack_us    = 0;
static uint32_t wait_us    = 0;               // TE 를 기다린 시간
static uint32_t frame_cnt  = 0;
static volatile uint32_t pack_seq = 0;
static uint32_t fps        = 0;
static uint32_t fps_cnt    = 0;               // 지금 1 초 창에서 센 프레임
static uint32_t fps_ms     = 0;

static uint8_t  pnl_buf[PNL_BYTES] __attribute__((aligned(4)));

// Present 줄 (56): 게임 스레드 (코어 1) 가 묶어 두면 TE 인터럽트 (코어 0) 가 보내기를 시작한다
enum { Q_IDLE = 0, Q_PACKING, Q_READY };
static volatile uint8_t  q_state   = Q_IDLE;
static spin_lock_t      *q_lock    = NULL;
static volatile uint32_t q_sent    = 0;     // TE 인터럽트가 시작한 수
static uint32_t          q_present = 0;
static uint32_t          q_replace = 0;     // 보내기 전에 새 화면으로 바뀐 수

static uint8_t *volatile mir_buf     = NULL;  // 미러 복사 자리 (받는 쪽이 준다)
static volatile bool     mir_lock    = false;
static volatile uint32_t mir_seq     = 0;     // 홀수 = 복사 중
static volatile uint32_t mir_frames  = 0;     // 복사한 프레임 수
static uint32_t          mir_skip    = 0;     // 잠겨 있어 건너뛴 수
static uint32_t          mir_copy_us = 0;
static int               mir_dma     = -1;    // SRAM fb → PSRAM (캐시를 거치지 않는 주소) 복사
static bool              mir_dma_on  = false;

static void st7305Cmd(uint8_t cmd, const uint8_t *p_data, uint32_t len);
static void st7305Pack(const uint8_t *p_fb, uint8_t *p_out);
static void st7305ApplySpeed(void);
static void st7305DmaIsr(void);
static void st7305TeIsr(void);

#define CMD(c, ...)                                         \
  do {                                                      \
    static const uint8_t d_[] = {__VA_ARGS__};              \
    st7305Cmd(c, d_, sizeof(d_));                           \
  } while (0)
#define CMD0(c)   st7305Cmd(c, NULL, 0)




// 제조사 예제 (osptek display-rlcd-4.2inch-300x400, esp32s3-4.2-st7305-bringup) 의 값 · 순서.
// 다른 곳 둘 (31-lcd.md):
//   B2h 53 → 26.5 Hz : 53 Hz 에서는 검정이 흐려진다
//   C0h VGH 12h → 11h : 데이터시트 표의 끝이 11h (16.5 V)
static void st7305InitPanel(void)
{
  gpio_put(MONO42_LCD_RST_PIN, 0);
  delay(10);
  gpio_put(MONO42_LCD_RST_PIN, 1);
  delay(10);

  CMD(0xD6, 0x13, 0x02);              // NVM load
  CMD(0xD1, 0x01);                    // booster on
  CMD(0xC0, 0x11, 0x0A);              // gate  VGH 16.5 V, VGL -10 V
  CMD(0xC1, 0x73, 0x3E, 0x3C, 0x3C);  // VSHP  6.0 V  (C9h = 0 이라 첫 값을 쓴다)
  CMD(0xC2, 0x00, 0x21, 0x23, 0x23);  // VSLP  0 V
  CMD(0xC4, 0x32, 0x5C, 0x5A, 0x5A);  // VSHN -3.5 V
  CMD(0xC5, 0x32, 0x35, 0x37, 0x37);  // VSLN  0 V
  CMD(0xD8, 0x80, 0xE9);              // OSC
  CMD(0xB2, 0x02);                    // frame rate : HPM 26.5 Hz
  CMD(0xB3, 0xE5, 0xF6, 0x17, 0x77, 0x77, 0x77, 0x77, 0x77, 0x77, 0x71);  // HPM gate waveform
  CMD(0xB4, 0x05, 0x46, 0x77, 0x77, 0x77, 0x77, 0x76, 0x45);              // LPM gate waveform
  CMD(0x62, 0x32, 0x03, 0x1F);        // gate timing
  CMD(0xB7, 0x13);                    // source EQ
  CMD(0xB0, 0x64);                    // gate 수
  CMD0(0x11);                         // sleep out
  delay(120);
  CMD(0xC9, 0x00);                    // source voltage select
  CMD(0x36, 0x48);                    // MADCTL
  CMD(0x3A, 0x11);                    // data format
  CMD(0xB9, 0x20);                    // mono
  CMD(0xB8, 0x29);                    // panel setting (1-dot inversion)
  CMD(0x35, 0x00);                    // TE on (V-blank)
  CMD(0xD0, 0xFF);                    // auto power down
  CMD0(0x38);                         // high power mode
  CMD0(0x20);                         // normal
}

bool st7305Init(void)
{
  spi_init(LCD_SPI, spi_hz);
  spi_set_format(LCD_SPI, 8, SPI_CPOL_0, SPI_CPHA_0, SPI_MSB_FIRST);
  spi_peri = clock_get_hz(clk_peri);
  gpio_set_function(MONO42_LCD_SCK_PIN,  GPIO_FUNC_SPI);
  gpio_set_function(MONO42_LCD_MOSI_PIN, GPIO_FUNC_SPI);

  const uint outs[] = {MONO42_LCD_CS_PIN, MONO42_LCD_DC_PIN, MONO42_LCD_RST_PIN};
  for (uint32_t i = 0; i < 3; i++)
  {
    gpio_init(outs[i]);
    gpio_put(outs[i], 1);
    gpio_set_dir(outs[i], GPIO_OUT);
  }

  gpio_init(MONO42_LCD_TE_PIN);
  gpio_set_dir(MONO42_LCD_TE_PIN, GPIO_IN);
  q_lock = spin_lock_init(spin_lock_claim_unused(true));
  gpio_add_raw_irq_handler(MONO42_LCD_TE_PIN, st7305TeIsr);
  gpio_set_irq_enabled(MONO42_LCD_TE_PIN, GPIO_IRQ_EDGE_RISE, true);
  irq_set_enabled(IO_IRQ_BANK0, true);

  dma_ch = dma_claim_unused_channel(false);
  if (dma_ch >= 0)
  {
    dma_channel_config c = dma_channel_get_default_config(dma_ch);
    channel_config_set_transfer_data_size(&c, DMA_SIZE_8);
    channel_config_set_read_increment(&c, true);
    channel_config_set_write_increment(&c, false);
    channel_config_set_dreq(&c, spi_get_dreq(LCD_SPI, true));
    dma_channel_configure(dma_ch, &c, &spi_get_hw(LCD_SPI)->dr, pnl_buf, PNL_BYTES, false);

    dma_channel_set_irq1_enabled(dma_ch, true);
    irq_add_shared_handler(DMA_IRQ_1, st7305DmaIsr, PICO_SHARED_IRQ_HANDLER_DEFAULT_ORDER_PRIORITY);
    irq_set_enabled(DMA_IRQ_1, true);
  }

  st7305InitPanel();

  // 켜기 전에 흰 화면을 써 둔다 (RAM 에 남은 쓰레기가 보이지 않게)
  is_init = (dma_ch >= 0);
  if (is_init)
  {
    bool sync = te_sync;
    te_sync = false;
    memset(pnl_buf, 0x00, sizeof(pnl_buf));
    st7305Write(NULL);
    st7305WaitDone(100);
    te_sync = sync;
  }
  CMD0(0x29);                         // display on

  logPrintf("[%s] st7305Init()\n", is_init ? "OK" : "E_");
  logPrintf("     %dx%d, spi %d Hz, dma %d\n", ST7305_WIDTH, ST7305_HEIGHT,
            (int)spi_get_baudrate(LCD_SPI), dma_ch);

#if CLI_USE(HW_ST7305)
  cliAdd("st7305", cliCmd);
#endif
  return is_init;
}

bool st7305IsInit(void)
{
  return is_init;
}

// p_fb == NULL 이면 패널 버퍼를 그대로 보낸다 (안에서만 쓴다)
static void queueSet(uint8_t state)
{
  uint32_t save = spin_lock_blocking(q_lock);
  q_state = state;
  spin_unlock(q_lock, save);
}

// 묶기 + 미러 복사 시작 (Write · Present 같이)
static void fbPrepare(const uint8_t *p_fb)
{
  if (p_fb != NULL)
  {
    uint32_t t0 = time_us_32();
    pack_seq++;                             // 홀수 = 쓰는 중 (`st7305 shot` 이 본다)
    __dmb();
    st7305Pack(p_fb, pnl_buf);
    __dmb();
    pack_seq++;
    pack_us = time_us_32() - t0;

    uint8_t *p_mir = mir_buf;
    if (p_mir != NULL)                      // 미러: Lock 과 서로 보는 순서 (seq 를 먼저 올리고 lock 을 본다)
    {
      mir_seq++;
      __dmb();
      if (!mir_lock)
      {
        uintptr_t a = (uintptr_t)p_fb;

        t0 = time_us_32();
        if (mir_dma >= 0 && a >= SRAM_BASE && a < SRAM_END && (a & 3) == 0)
        {
          // 게임 fb (SRAM): DMA 로. 게임 스레드도 XIP 캐시도 쓰지 않는다 — 아래 끝에서 기다린다 (보통 이미 끝)
          dma_channel_config c = dma_channel_get_default_config(mir_dma);
          channel_config_set_transfer_data_size(&c, DMA_SIZE_32);
          channel_config_set_read_increment(&c, true);
          channel_config_set_write_increment(&c, true);
          dma_channel_configure(mir_dma, &c, p_mir, p_fb, ST7305_FB_SIZE / 4, true);
          mir_dma_on = true;
        }
        else
        {
          memcpy(p_mir, p_fb, ST7305_FB_SIZE);    // 런처 fb (PSRAM) — 느리지만 런처는 바쁘지 않다
          mir_copy_us = time_us_32() - t0;
          mir_frames++;
          __dmb();
          mir_seq++;
        }
      }
      else
      {
        mir_skip++;
        __dmb();
        mir_seq++;
      }
    }
  }

}

static void mirrorFinish(void)
{
  if (mir_dma_on)                             // fb 를 돌려주기 전에 미러 복사가 끝나야 한다
  {
    dma_channel_wait_for_finish_blocking(mir_dma);
    mir_dma_on  = false;
    mir_copy_us = time_us_32() - tx_begin;      // SPI 시작부터 잰 것 (TE 기다림 뒤) — 보통 0 가까이
    mir_frames++;
    __dmb();
    mir_seq++;
  }

}

static void fpsCount(void)
{
  uint32_t now = millis();
  fps_cnt++;
  if (now - fps_ms >= 1000)
  {
    fps     = (now - fps_ms < 2000) ? fps_cnt : 0;
    fps_cnt = 0;
    fps_ms  = now;
  }
}

// 앞 전송이 끝나기를 기다린다 (줄 선 화면은 보지 않는다)
static bool st7305WaitTx(uint32_t timeout_ms)
{
  uint32_t t0 = millis();
  while (tx_busy)
  {
    if (millis() - t0 >= timeout_ms)
      return false;
  }
  return true;
}

// RAM 에서 도는 명령 보내기 — TE 인터럽트에서도 부른다 (인라인 SDK 함수만)
static void __not_in_flash_func(pnlCmdRaw)(uint8_t cmd, const uint8_t *p_data, uint32_t len)
{
  spi_hw_t *hw = spi_get_hw(LCD_SPI);

  gpio_put(MONO42_LCD_CS_PIN, 0);
  gpio_put(MONO42_LCD_DC_PIN, 0);
  while (!spi_is_writable(LCD_SPI)) {}
  hw->dr = cmd;
  while (spi_is_busy(LCD_SPI)) {}
  if (len > 0)
  {
    gpio_put(MONO42_LCD_DC_PIN, 1);
    for (uint32_t i = 0; i < len; i++)
    {
      while (!spi_is_writable(LCD_SPI)) {}
      hw->dr = p_data[i];
    }
    while (spi_is_busy(LCD_SPI)) {}
  }
  while (spi_is_readable(LCD_SPI))
    (void)hw->dr;
  gpio_put(MONO42_LCD_CS_PIN, 1);
}

// 창 · 쓰기 명령을 보내고 DMA 를 시작한다. 끝은 st7305DmaIsr
static void __not_in_flash_func(st7305StartTx)(void)
{
  static const uint8_t col[2] = {PNL_COL_START, PNL_COL_START + PNL_W / 12 - 1};
  static const uint8_t row[2] = {0x00, PNL_H / 2 - 1};

  pnlCmdRaw(0x2A, col, 2);
  pnlCmdRaw(0x2B, row, 2);

  gpio_put(MONO42_LCD_CS_PIN, 0);
  gpio_put(MONO42_LCD_DC_PIN, 0);
  while (!spi_is_writable(LCD_SPI)) {}
  spi_get_hw(LCD_SPI)->dr = 0x2C;
  while (spi_is_busy(LCD_SPI)) {}
  while (spi_is_readable(LCD_SPI))
    (void)spi_get_hw(LCD_SPI)->dr;
  gpio_put(MONO42_LCD_DC_PIN, 1);

  tx_busy  = true;
  tx_begin = time_us_32();
  dma_channel_transfer_from_buffer_now(dma_ch, pnl_buf, PNL_BYTES);
}

bool st7305Write(const uint8_t *p_fb)
{
  if (!is_init)
    return false;

  queueSet(Q_IDLE);                           // Present 로 줄 서 있던 화면은 버린다 (이 화면이 더 새것)
  if (!st7305WaitDone(100))
    return false;

  fbPrepare(p_fb);
  st7305ApplySpeed();

  if (te_sync)
  {
    uint32_t t0  = time_us_32();
    uint32_t cnt = te_count;
    while (cnt == te_count && time_us_32() - t0 < TE_TIMEOUT_US)
    {
    }
    wait_us = time_us_32() - t0;
  }
  else
  {
    wait_us = 0;
  }

  st7305StartTx();
  frame_cnt++;
  mirrorFinish();
  fpsCount();
  return true;
}

// TE 를 기다리지 않는 보내기 (56). 묶어서 줄 세워 두면 다음 TE 인터럽트가 보내기를 시작한다.
// 줄 서 있던 화면이 있으면 새 화면으로 바꾼다. 앞 전송 (TE 뒤 약 5.7 ms) 이 끝나지 않았으면 그것만 기다린다
bool st7305Present(const uint8_t *p_fb)
{
  uint32_t save;

  if (!is_init || p_fb == NULL)
    return false;

  save = spin_lock_blocking(q_lock);
  if (q_state == Q_READY)
    q_replace++;
  q_state = Q_PACKING;                        // 이 동안 TE 인터럽트는 시작하지 않는다
  spin_unlock(q_lock, save);

  if (!st7305WaitTx(100))
  {
    queueSet(Q_IDLE);
    return false;
  }
  st7305ApplySpeed();
  fbPrepare(p_fb);
  mirrorFinish();
  fpsCount();
  frame_cnt++;
  q_present++;

  if (!te_sync || time_us_32() - te_last > TE_TIMEOUT_US)    // TE 를 쓰지 않거나 TE 가 멈췄다 — 바로
  {
    queueSet(Q_IDLE);
    st7305StartTx();
  }
  else
  {
    queueSet(Q_READY);
  }
  return true;
}

bool st7305IsQueued(void)
{
  return q_state == Q_READY;
}

bool st7305IsBusy(void)
{
  return tx_busy;
}

bool st7305WaitDone(uint32_t timeout_ms)
{
  uint32_t t0 = millis();
  while (tx_busy || q_state != Q_IDLE)        // 줄 선 화면 (Present) 이 나갈 때까지
  {
    if (millis() - t0 >= timeout_ms)
      return false;
  }
  return true;
}

void st7305SetTeSync(bool enable)
{
  te_sync = enable;
}

bool st7305GetTeSync(void)
{
  return te_sync;
}

uint32_t st7305GetFps(void)
{
  // 2 초 넘게 보내지 않았으면 0
  return (millis() - fps_ms < 2000) ? fps : 0;
}

uint32_t st7305GetTeHz(void)
{
  uint32_t period = te_period;

  if (period == 0 || time_us_32() - te_last > 1000000)
    return 0;
  return (1000000 + period / 2) / period;
}

void st7305SetInvert(bool enable)
{
  st7305WaitDone(100);
  is_invert = enable;
  CMD0(enable ? 0x21 : 0x20);
}

bool st7305GetInvert(void)
{
  return is_invert;
}

uint8_t *st7305MirrorSet(uint8_t *p_buf)
{
  uint8_t  *p_nc = NULL;
  uintptr_t a    = (uintptr_t)p_buf;

  if (mir_dma < 0)
    mir_dma = dma_claim_unused_channel(false);
  if (p_buf != NULL && a >= XIP_BASE && a < XIP_NOCACHE_NOALLOC_BASE)
  {
    // PSRAM 은 캐시를 거치지 않는 주소로만 쓴다 — 미러 복사가 게임이 쓰는 XIP 캐시 (16 KB) 를 밀어내지 않게.
    // 앞서 캐시에 남은 줄이 나중에 덮어쓰지 않게 먼저 내보내고 비운다 (줄 8 B 단위)
    uintptr_t off = (a - XIP_BASE) & ~(uintptr_t)(XIP_CACHE_LINE_SIZE - 1);
    uintptr_t len = ((a - XIP_BASE + ST7305_FB_SIZE + XIP_CACHE_LINE_SIZE - 1) & ~(uintptr_t)(XIP_CACHE_LINE_SIZE - 1)) - off;
    xip_cache_clean_range(off, len);
    xip_cache_invalidate_range(off, len);
    p_nc = (uint8_t *)(a - XIP_BASE + XIP_NOCACHE_NOALLOC_BASE);
  }
  else
  {
    p_nc = p_buf;
  }
  st7305MirrorLock();                         // 복사 중이 아닐 때 바꾼다
  mir_buf = p_nc;
  st7305MirrorUnlock();
  return p_nc;
}

uint32_t st7305MirrorLock(void)
{
  uint32_t t0 = millis();

  mir_lock = true;
  __dmb();
  while ((mir_seq & 1) && !(mir_dma_on && !dma_channel_is_busy(mir_dma)) && millis() - t0 < 10)   // 복사는 1 ms 안팎
  {
  }
  __dmb();
  return mir_frames;
}

void st7305MirrorUnlock(void)
{
  __dmb();
  mir_lock = false;
}

void st7305MirrorInfo(uint32_t *p_skip, uint32_t *p_copy_us)
{
  *p_skip    = mir_skip;
  *p_copy_us = mir_copy_us;
}

void st7305DisplayOn(bool enable)
{
  st7305WaitDone(100);
  CMD0(enable ? 0x29 : 0x28);
}

uint32_t st7305SetSpeed(uint32_t hz)
{
  st7305WaitDone(100);
  spi_hz   = hz;
  spi_peri = 0;
  st7305ApplySpeed();
  return spi_get_baudrate(LCD_SPI);
}

uint32_t st7305GetSpeed(void)
{
  return spi_get_baudrate(LCD_SPI);
}

static void st7305ApplySpeed(void)
{
  uint32_t peri = clock_get_hz(clk_peri);

  if (peri != spi_peri)
  {
    spi_set_baudrate(LCD_SPI, spi_hz);
    spi_peri = peri;
  }
}

static void st7305Cmd(uint8_t cmd, const uint8_t *p_data, uint32_t len)
{
  gpio_put(MONO42_LCD_CS_PIN, 0);
  gpio_put(MONO42_LCD_DC_PIN, 0);
  spi_write_blocking(LCD_SPI, &cmd, 1);
  if (len > 0)
  {
    gpio_put(MONO42_LCD_DC_PIN, 1);
    spi_write_blocking(LCD_SPI, p_data, len);
  }
  gpio_put(MONO42_LCD_CS_PIN, 1);
}

static void __not_in_flash_func(st7305Pack)(const uint8_t *p_fb, uint8_t *p_out)
{
  // fb 바이트 열 c (x = 8c ~ 8c+7) 의 화소 쌍 j (x = 8c+2j 짝수 · 8c+2j+1 홀수)
  //   → 패널 줄 쌍 r = 199 - 4c - j (윗줄 = 홀수 x, 아랫줄 = 짝수 x)
  // fb 줄 4개 (y = 4b ~ 4b+3) → 패널 바이트 열 b
  for (uint32_t c = 0; c < ST7305_FB_STRIDE; c++)
  {
    uint8_t       *p_row = &p_out[(PNL_H / 2 - 1 - 4 * c) * PNL_PAIR_BYTES];
    const uint8_t *p_src = &p_fb[c];

    for (uint32_t b = 0; b < PNL_PAIR_BYTES; b++)
    {
      uint32_t w = ((uint32_t)p_src[0] << 24) |
                   ((uint32_t)p_src[ST7305_FB_STRIDE] << 16) |
                   ((uint32_t)p_src[ST7305_FB_STRIDE * 2] << 8) |
                   ((uint32_t)p_src[ST7305_FB_STRIDE * 3]);
      p_src += ST7305_FB_STRIDE * 4;

      // 이웃 비트 맞바꾸기: 홀수 x (윗줄) 가 쌍의 위 비트로
      w = ((w & 0x55555555) << 1) | ((w >> 1) & 0x55555555);

      // 쌍 j 는 바이트마다 bit (7-2j, 6-2j). 줄 k 의 쌍을 bit (7-2k, 6-2k) 로 모은다
      for (uint32_t j = 0; j < 4; j++)
      {
        uint32_t sh = 6 - 2 * j;
        uint32_t v  = (((w >> (24 + sh)) & 3) << 6) |
                      (((w >> (16 + sh)) & 3) << 4) |
                      (((w >> (8 + sh)) & 3) << 2) |
                      ((w >> sh) & 3);
        (p_row - j * PNL_PAIR_BYTES)[b] = (uint8_t)v;
      }
    }
  }
}

static void __not_in_flash_func(st7305DmaIsr)(void)
{
  if (dma_ch < 0 || !dma_channel_get_irq1_status(dma_ch))
    return;
  dma_channel_acknowledge_irq1(dma_ch);

  while (spi_is_busy(LCD_SPI))
  {
  }
  // TX 만 보냈으니 RX FIFO 에 남은 것 · overrun 을 비운다
  while (spi_is_readable(LCD_SPI))
  {
    (void)spi_get_hw(LCD_SPI)->dr;
  }
  spi_get_hw(LCD_SPI)->icr = SPI_SSPICR_RORIC_BITS;

  gpio_put(MONO42_LCD_CS_PIN, 1);
  tx_us   = time_us_32() - tx_begin;
  tx_busy = false;
}

static void __not_in_flash_func(st7305TeIsr)(void)
{
  if (gpio_get_irq_event_mask(MONO42_LCD_TE_PIN) & GPIO_IRQ_EDGE_RISE)
  {
    gpio_acknowledge_irq(MONO42_LCD_TE_PIN, GPIO_IRQ_EDGE_RISE);

    uint32_t now = time_us_32();
    te_period = now - te_last;
    te_last   = now;
    te_count++;

    if (q_state == Q_READY && q_lock != NULL)
    {
      uint32_t save = spin_lock_blocking(q_lock);
      bool     go   = (q_state == Q_READY && !tx_busy);
      if (go)
        q_state = Q_IDLE;
      spin_unlock(q_lock, save);
      if (go)
      {
        st7305StartTx();
        q_sent++;
      }
    }
  }
}




#if CLI_USE(HW_ST7305)
enum { PAT_TEST, PAT_CHECKER, PAT_BLACK, PAT_WHITE, PAT_GRAY, PAT_MAX };
static const char *pat_name[PAT_MAX] = {"test", "checker", "black", "white", "gray"};

static void fbPixel(uint8_t *fb, int x, int y, bool black)
{
  if (x < 0 || y < 0 || x >= ST7305_WIDTH || y >= ST7305_HEIGHT)
    return;
  uint8_t *p = &fb[y * ST7305_FB_STRIDE + (x >> 3)];
  uint8_t  m = 0x80 >> (x & 7);
  if (black) *p |= m;
  else       *p &= ~m;
}

static bool fbGet(const uint8_t *fb, int x, int y)
{
  return (fb[y * ST7305_FB_STRIDE + (x >> 3)] & (0x80 >> (x & 7))) != 0;
}

static void fbRect(uint8_t *fb, int x, int y, int w, int h, bool fill)
{
  for (int j = 0; j < h; j++)
    for (int i = 0; i < w; i++)
      if (fill || i == 0 || j == 0 || i == w - 1 || j == h - 1)
        fbPixel(fb, x + i, y + j, true);
}

static void fbLine(uint8_t *fb, int x0, int y0, int x1, int y1)
{
  int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
  int dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
  int err = dx + dy;
  while (true)
  {
    fbPixel(fb, x0, y0, true);
    if (x0 == x1 && y0 == y1) break;
    int e2 = 2 * err;
    if (e2 >= dy) { err += dy; x0 += sx; }
    if (e2 <= dx) { err += dx; y0 += sy; }
  }
}

static void fbPattern(uint8_t *fb, int pattern)
{
  const int W = ST7305_WIDTH, H = ST7305_HEIGHT;

  memset(fb, (pattern == PAT_BLACK) ? 0xFF : 0x00, ST7305_FB_SIZE);
  if (pattern == PAT_GRAY)                  // 멈춘 2x2 Bayer 0 · 25 · 50 · 75 · 100 %
  {
    static const uint8_t bayer[4] = {0, 2, 3, 1};
    for (int y = 0; y < H; y++)
      for (int x = 0; x < W; x++)
        fbPixel(fb, x, y, bayer[((y & 1) << 1) | (x & 1)] < x / (W / 5));
    return;
  }
  switch (pattern)
  {
    case PAT_TEST:
      // 방향을 알 수 있게 모서리마다 다른 모양 (03 과 같은 무늬)
      fbRect(fb, 0, 0, W, H, false);
      fbRect(fb, 2, 2, W - 4, H - 4, false);
      fbRect(fb, 8, 8, 48, 48, true);              // 왼쪽 위: 꽉 찬 큰 네모
      fbRect(fb, W - 56, 8, 48, 48, false);        // 오른쪽 위: 빈 큰 네모
      fbRect(fb, 8, H - 32, 24, 24, true);         // 왼쪽 아래: 꽉 찬 작은 네모
      fbLine(fb, W / 2, 20, W / 2 - 30, 60);       // 위를 가리키는 화살표
      fbLine(fb, W / 2, 20, W / 2 + 30, 60);
      fbLine(fb, W / 2, 20, W / 2, 120);
      fbLine(fb, 0, 0, W - 1, H - 1);
      for (int i = 0; i < 8; i++)                  // 굵기가 다른 세로줄
        fbRect(fb, 120 + i * 20, H - 60, i + 1, 40, true);
      break;

    case PAT_CHECKER:
      for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++)
          fbPixel(fb, x, y, ((x >> 3) ^ (y >> 3)) & 1);
      break;
  }
}

// 화소 단위 기준 변환 (03 의 회전 2) 과 st7305Pack 비교
static uint32_t checkPack(const uint8_t *fb, uint8_t *out)
{
  uint32_t err = 0;

  st7305Pack(fb, out);
  for (int py = 0; py < PNL_H; py++)
  {
    for (int px = 0; px < PNL_W; px++)
    {
      bool    v   = fbGet(fb, PNL_H - 1 - py, px);
      uint8_t bit = ((py & 1) ? 0x40 : 0x80) >> (2 * (px & 3));
      bool    got = (out[(py / 2) * PNL_PAIR_BYTES + px / 4] & bit) != 0;
      if (v != got)
        err++;
    }
  }
  return err;
}

// 패널 버퍼 (마지막으로 보낸 화면) 를 CLI 로 내보낸다 — tools/lcd_shot.py 가 PNG 로 만든다
//
//   SHOT BEGIN <가로> <세로> raw <바이트> enc <바이트> crc <CRC32> inv <0|1>
//   :<base64 한 줄, 48 바이트씩>
//   SHOT END
//
//   RLE: t < 0x80 은 뒤따르는 t+1 바이트 그대로, t >= 0x80 은 다음 바이트를 t-0x7E (2 ~ 129) 번.
//   fb 가 아니라 패널 버퍼라 돌리기 · 묶기가 틀리면 그대로 보인다. 패널 안의 문제 (SPI 깨짐 등) 는 보이지 않는다.
static uint32_t shotEncode(const uint8_t *p_src, uint32_t len, uint8_t *p_dst)
{
  uint32_t i = 0, n = 0;

  while (i < len)
  {
    uint32_t run = 1;
    while (i + run < len && run < 129 && p_src[i + run] == p_src[i])
      run++;

    if (run >= 2)
    {
      p_dst[n++] = (uint8_t)(0x7E + run);
      p_dst[n++] = p_src[i];
      i += run;
    }
    else
    {
      uint32_t head = n++;
      uint32_t cnt  = 0;
      while (i < len && cnt < 128 && (i + 1 >= len || p_src[i] != p_src[i + 1]))
      {
        p_dst[n++] = p_src[i++];
        cnt++;
      }
      p_dst[head] = (uint8_t)(cnt - 1);
    }
  }
  return n;
}

// 패널 버퍼 → 화면 방향 1 비트 (m42_fb 와 같은 형식). 화면 (x, y) = 패널 (px = y, py = 399 - x) — tools/lcd_shot.py 와 같다.
// 반전 (invert) 은 보이는 대로 (bit != inv). 묶는 중이면 다시 (pack_seq 짝수 · 같음)
bool st7305Snapshot(uint8_t *p_out)
{
  uint8_t *p_raw;
  bool     ok = false;

  if (!is_init || (p_raw = memMalloc(PNL_BYTES)) == NULL)
    return false;
  for (int i = 0; i < 100 && !ok; i++)
  {
    uint32_t seq = pack_seq;
    __dmb();
    memcpy(p_raw, pnl_buf, PNL_BYTES);
    __dmb();
    ok = (seq & 1) == 0 && seq == pack_seq;
    if (!ok)
      delay(1);
  }
  if (ok)
  {
    uint8_t row[ST7305_WIDTH / 8];

    for (int y = 0; y < ST7305_HEIGHT; y++)
    {
      uint8_t sh = 2 * (y & 3);
      int     col = y / 4;

      memset(row, 0, sizeof(row));
      for (int x = 0; x < ST7305_WIDTH; x++)
      {
        int     py  = ST7305_WIDTH - 1 - x;
        uint8_t bit = (uint8_t)(((py & 1) ? 0x40 : 0x80) >> sh);
        bool    blk = ((p_raw[(py / 2) * PNL_PAIR_BYTES + col] & bit) != 0) != is_invert;
        if (blk)
          row[x >> 3] |= (uint8_t)(0x80 >> (x & 7));
      }
      memcpy(&p_out[y * sizeof(row)], row, sizeof(row));
    }
  }
  memFree(p_raw);
  return ok;
}

static void cliShot(void)
{
  static const char b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  const uint32_t    enc_max = PNL_BYTES + PNL_BYTES / 2 + 2;
  // PSRAM 에서 받는다 (37 KB). SRAM 은 게임 스레드가 Lua 힙으로 쥐고 있어 모자란다 (50)
  uint8_t *p_raw = memMalloc(PNL_BYTES);
  uint8_t *p_enc = memMalloc(enc_max);
  bool     ok    = false;

  if (p_raw != NULL && p_enc != NULL)
  {
    // 화면 스레드가 쓰는 중이면 다시 — 앞뒤로 같은 짝수여야 한 장이다
    for (int i = 0; i < 100 && !ok; i++)
    {
      uint32_t seq = pack_seq;
      __dmb();
      memcpy(p_raw, pnl_buf, PNL_BYTES);
      __dmb();
      ok = (seq & 1) == 0 && seq == pack_seq;
      if (!ok)
        delay(1);
    }
  }

  if (ok)
  {
    uint32_t crc = 0xFFFFFFFF;
    for (uint32_t i = 0; i < PNL_BYTES; i++)
    {
      crc ^= p_raw[i];
      for (int k = 0; k < 8; k++)
        crc = (crc >> 1) ^ (0xEDB88320 & (0 - (crc & 1)));
    }
    crc = ~crc;

    uint32_t len = shotEncode(p_raw, PNL_BYTES, p_enc);
    cliPrintf("SHOT BEGIN %d %d raw %d enc %d crc %08X inv %d\n", PNL_W, PNL_H, PNL_BYTES, (int)len,
              (unsigned)crc, is_invert ? 1 : 0);
    for (uint32_t i = 0; i < len; i += 48)
    {
      char     line[68];
      uint32_t n = 0;
      for (uint32_t k = i; k < i + 48 && k < len; k += 3)
      {
        uint32_t left = len - k;
        uint32_t v    = (uint32_t)p_enc[k] << 16;
        if (left > 1) v |= (uint32_t)p_enc[k + 1] << 8;
        if (left > 2) v |= p_enc[k + 2];
        line[n++] = b64[(v >> 18) & 63];
        line[n++] = b64[(v >> 12) & 63];
        line[n++] = left > 1 ? b64[(v >> 6) & 63] : '=';
        line[n++] = left > 2 ? b64[v & 63] : '=';
      }
      line[n] = 0;
      cliPrintf(":%s\n", line);
    }
    cliPrintf("SHOT END\n");
  }
  else
  {
    cliPrintf("SHOT FAIL\n");
  }
  memFree(p_raw);
  memFree(p_enc);
}

static void cliCmd(cli_args_t *args)
{
  bool ret = false;

  if (args->argc == 1 && args->isStr(0, "info"))
  {
    cliPrintf("init     : %s\n", is_init ? "OK" : "Fail");
    cliPrintf("size     : %d x %d (fb %d B)\n", ST7305_WIDTH, ST7305_HEIGHT, ST7305_FB_SIZE);
    cliPrintf("spi      : %d Hz (req %d, peri %d)\n", (int)spi_get_baudrate(LCD_SPI), (int)spi_hz,
              (int)clock_get_hz(clk_peri));
    cliPrintf("te       : %d Hz, count %d, sync %s\n", (int)st7305GetTeHz(), (int)te_count,
              te_sync ? "on" : "off");
    cliPrintf("invert   : %s\n", is_invert ? "on" : "off");
    cliPrintf("frame    : %d, %d fps, pack %d us, wait %d us, send %d us\n",
              (int)frame_cnt, (int)st7305GetFps(), (int)pack_us, (int)wait_us, (int)tx_us);
    cliPrintf("present  : %d, sent by TE %d, replaced %d, queued %d\n", (int)q_present, (int)q_sent, (int)q_replace,
              q_state == Q_READY);
    ret = true;
  }

  if (args->argc >= 1 && args->isStr(0, "pattern") && is_init)
  {
    int pattern = PAT_TEST;
    if (args->argc >= 2)
    {
      for (int i = 0; i < PAT_MAX; i++)
        if (args->isStr(1, pat_name[i]))
          pattern = i;
    }

    uint8_t *fb = malloc(ST7305_FB_SIZE);
    if (fb != NULL)
    {
      fbPattern(fb, pattern);
      st7305Write(fb);
      st7305WaitDone(100);
      free(fb);
      cliPrintf("pattern %s : pack %d us, wait %d us, send %d us\n",
                pat_name[pattern], (int)pack_us, (int)wait_us, (int)tx_us);
    }
    ret = true;
  }

  if (args->argc == 2 && args->isStr(0, "speed"))
  {
    uint32_t real = st7305SetSpeed(args->getData(1) * 1000000);
    cliPrintf("spi %d Hz\n", (int)real);
    ret = true;
  }

  // 화면 박자를 1/1000 Hz 까지 (68-0: 두 보드의 차이)
  if (args->argc >= 2 && args->isStr(0, "te") && args->isStr(1, "rate"))
  {
    uint32_t sec = args->argc >= 3 ? constrain(args->getData(2), 1, 60) : 10;
    uint32_t c[2], t[2];

    for (int i = 0; i < 2; i++)
    {
      do                                          // 두 값을 같은 TE 의 것으로 읽는다
      {
        c[i] = te_count;
        t[i] = te_last;
      } while (c[i] != te_count);
      if (i == 0)
        delay(sec * 1000);
    }
    uint32_t us  = t[1] - t[0];
    uint32_t mhz = us ? (uint32_t)((uint64_t)(c[1] - c[0]) * 1000000000ULL / us) : 0;
    cliPrintf("te rate : %d.%03d Hz (%d in %d us)\n", (int)(mhz / 1000), (int)(mhz % 1000), (int)(c[1] - c[0]), (int)us);
    return;
  }

  if (args->argc == 2 && args->isStr(0, "te"))
  {
    st7305SetTeSync(args->isStr(1, "on"));
    cliPrintf("te sync %s\n", te_sync ? "on" : "off");
    ret = true;
  }

  if (args->argc == 2 && args->isStr(0, "invert"))
  {
    st7305SetInvert(args->isStr(1, "on"));
    cliPrintf("invert %s\n", is_invert ? "on" : "off");
    ret = true;
  }

  if (args->argc == 1 && args->isStr(0, "check"))
  {
    uint8_t *fb  = malloc(ST7305_FB_SIZE);
    uint8_t *out = malloc(PNL_BYTES);
    if (fb != NULL && out != NULL)
    {
      uint32_t err = 0;
      for (int i = 0; i < PAT_MAX; i++)
      {
        fbPattern(fb, i);
        err += checkPack(fb, out);
      }
      srand(time_us_32());
      for (int i = 0; i < 4; i++)
      {
        for (uint32_t k = 0; k < ST7305_FB_SIZE; k++)
          fb[k] = rand();
        err += checkPack(fb, out);
      }
      uint32_t t0 = time_us_32();
      st7305Pack(fb, out);
      cliPrintf("check %s : err %d, pack %d us\n", err == 0 ? "OK" : "Fail", (int)err,
                (int)(time_us_32() - t0));
    }
    free(fb);
    free(out);
    ret = true;
  }

  // 네모를 움직이며 n 프레임 — 걸린 시간 · fps, 찢어짐을 눈으로 본다
  if (args->argc >= 1 && args->isStr(0, "bench") && is_init)
  {
    uint32_t frames = (args->argc >= 2) ? args->getData(1) : 200;
    uint8_t *fb     = malloc(ST7305_FB_SIZE);

    if (fb != NULL)
    {
      uint32_t sum_pack = 0, sum_wait = 0, sum_send = 0;
      uint32_t t0 = millis();
      for (uint32_t i = 0; i < frames; i++)
      {
        int x = (i * 4) % (ST7305_WIDTH * 2 - 160);
        if (x > ST7305_WIDTH - 80)
          x = ST7305_WIDTH * 2 - 160 - x;

        memset(fb, 0, ST7305_FB_SIZE);
        fbRect(fb, 0, 0, ST7305_WIDTH, ST7305_HEIGHT, false);
        fbRect(fb, x, 20, 80, ST7305_HEIGHT - 40, true);
        st7305Write(fb);
        sum_pack += pack_us;
        sum_wait += wait_us;
        st7305WaitDone(100);
        sum_send += tx_us;

        if (cliAvailable())
        {
          frames = i + 1;
          break;
        }
      }
      uint32_t ms = millis() - t0;
      free(fb);

      cliPrintf("bench %d frames, %d ms, %d.%d fps (spi %d Hz, te sync %s)\n", (int)frames, (int)ms,
                (int)(frames * 1000 / ms), (int)(frames * 10000 / ms % 10),
                (int)spi_get_baudrate(LCD_SPI), te_sync ? "on" : "off");
      cliPrintf("  avg pack %d us, wait %d us, send %d us\n", (int)(sum_pack / frames),
                (int)(sum_wait / frames), (int)(sum_send / frames));
    }
    ret = true;
  }

  // 찢어짐 시험 : 가로 막대가 아래로 흐른다. 패널은 화면 x 방향으로 훑으므로 (py = 399 - x) 찢어지면
  // 세로선을 경계로 막대가 어긋난다. TE 동기가 꺼져 있으면 35 ms 간격 — TE 와 조금씩 엇갈리게.
  if (args->argc >= 1 && args->isStr(0, "tear") && is_init)
  {
    uint32_t sec = (args->argc >= 2) ? args->getData(1) : 20;
    uint8_t *fb  = malloc(ST7305_FB_SIZE);

    if (fb != NULL)
    {
      uint32_t n = 0, t0 = millis(), next = time_us_32();
      while (millis() - t0 < sec * 1000 && !cliAvailable())
      {
        for (int y = 0; y < ST7305_HEIGHT; y++)
          memset(&fb[y * ST7305_FB_STRIDE], ((y + 600000 - n * 8) % 100 < 40) ? 0xFF : 0x00, ST7305_FB_STRIDE);
        if (!te_sync)
        {
          while ((int32_t)(time_us_32() - next) < 0)
          {
          }
          next += 35000;
        }
        st7305Write(fb);
        n++;
      }
      uint32_t ms = millis() - t0;
      st7305WaitDone(100);
      free(fb);
      cliPrintf("tear %d frames, %d ms, te sync %s\n", (int)n, (int)ms, te_sync ? "on" : "off");
    }
    ret = true;
  }

  // 극성 반전 배치 (B8h DOTINV, 데이터시트 80 쪽) : 0 = 세로줄, 1 = 1-dot (기본), 2 = 2-dot. 리셋하면 기본으로
  if (args->argc == 2 && args->isStr(0, "dot") && is_init)
  {
    int dot = args->getData(1);
    st7305WaitDone(100);
    if (dot == 0)      CMD(0xB8, 0x09);
    else if (dot == 1) CMD(0xB8, 0x29);
    else if (dot == 2) CMD(0xB8, 0x49);
    cliPrintf("dot inversion %d\n", dot);
    ret = true;
  }

  if (args->argc == 1 && args->isStr(0, "shot") && is_init)
  {
    cliShot();
    ret = true;
  }

  if (!ret)
  {
    cliPrintf("st7305 info\n");
    cliPrintf("st7305 shot\n");
    cliPrintf("st7305 pattern [test|checker|black|white|gray]\n");
    cliPrintf("st7305 speed <MHz>\n");
    cliPrintf("st7305 te on|off | rate [sec]\n");
    cliPrintf("st7305 invert on|off\n");
    cliPrintf("st7305 check\n");
    cliPrintf("st7305 tear [sec]\n");
    cliPrintf("st7305 dot 0|1|2\n");
    cliPrintf("st7305 bench [frames]\n");
  }
}
#endif

#endif
