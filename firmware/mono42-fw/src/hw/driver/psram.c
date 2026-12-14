/*
 * psram.c — APS6404L 8 MB (QMI CS1 = GPIO0) 상태 · 시험 · 속도 (30)
 *
 * 켜기는 SDK hardware_psram 의 runtime_init_setup_psram() 이 main() 전에 한다
 * (보드 헤더 PICO_PSRAM_CS_PIN · PICO_PSRAM_SIZE_BYTES). 그때 클럭은 부팅 150 MHz 라
 * 분주 2 (75 MHz). clockInit() 이 300 MHz 로 올리면서 분주 3 (100 MHz) 으로 같이 바꾼다 (clock.c).
 *
 * 헤더는 공용 psram.h (FRDM-IMXRT1186 판 그대로). psramGetAddr() / psramGetLength() 는 PSRAM 전체
 * (SDK __psram 변수 · PSRAM_BSS 포함). PSRAM_BSS 는 링커 조각 bsp/ldscript/section_extra_post_data.incl.
 *
 * 주소 (RP2350 고정 — 공용 헤더에 두지 않는다):
 *   캐시   0x11000000 — 보통은 이쪽. XIP 캐시 16 KB 를 플래시와 같이 쓴다
 *   비캐시 0x15000000 — 캐시를 거치지 않는다 (시험 · 나중에 DMA 큰 덩어리)
 *
 * ★ 캐시 일관성: 캐시 주소로 쓴 값은 캐시에 dirty 로 남았다가 나중에 PSRAM 에 쓰인다.
 *   비캐시 주소 (또는 DMA) 로 같은 곳을 다루기 전에는 psramCacheSync() 로 캐시를 내보내고 비운다.
 *   안 하면 나중에 내보내진 옛 값이 비캐시로 쓴 값을 덮는다 (2026-12-15 `psram test` err 25 로 봄).
 *
 * 정적 변수 뒤 빈 곳은 전부 mem 힙이다 (memInit). `psram test` · `bench` 는 그 힙에서
 * 받을 수 있는 만큼 받아 시험하고 돌려준다 — 다른 곳이 쓰는 PSRAM 은 건드리지 않는다.
 */
#include "psram.h"


#ifdef _USE_HW_PSRAM
#include "cli.h"
#include "mem.h"
#include "hardware/psram.h"
#include "hardware/xip_cache.h"
#include "hardware/structs/qmi.h"
#include "hardware/clocks.h"
#include <stdlib.h>


#if CLI_USE(HW_PSRAM)
static void cliCmd(cli_args_t *args);
#endif

#define PSRAM_ADDR_CACHED     0x11000000
#define PSRAM_ADDR_NOCACHE    0x15000000

static bool is_init = false;

extern uint32_t __psram_end__[];          // SDK __psram · __uninitialized_psram 끝
extern uint32_t __psram_bss_start__[];
extern uint32_t __psram_bss_end__[];

static uint32_t psramGetFreeBegin(void);
static void     psramCacheSync(void);

// PSRAM_BSS 가 PSRAM 에 놓이고 psramInit() 이 0 으로 채우는지 보는 눈 (`psram info`)
static uint32_t bss_check[8] PSRAM_BSS;




bool psramInit(void)
{
  is_init = psram_is_available();
  if (is_init && (uint32_t)__psram_bss_end__ > PSRAM_ADDR_CACHED + psram_get_size())
  {
    is_init = false;                        // 정적 변수가 칩보다 크다
  }

  if (is_init)
  {
    for (uint32_t *p = __psram_bss_start__; p < __psram_bss_end__; p++)
    {
      *p = 0;
    }
  }

  logPrintf("[%s] psramInit()\n", is_init ? "OK" : "E_");
  if (is_init)
  {
    uint32_t t = qmi_hw->m[1].timing;
    uint32_t div = (t & QMI_M1_TIMING_CLKDIV_BITS) >> QMI_M1_TIMING_CLKDIV_LSB;

    logPrintf("     size %d KB at 0x%08X, sck %d MHz, static %d B\n",
              (int)(psramGetLength() / 1024), (int)psramGetAddr(),
              (int)(clock_get_hz(clk_sys) / 1000000 / (div ? div : 1)),
              (int)(psramGetFreeBegin() - PSRAM_ADDR_CACHED));

#ifdef _USE_HW_MEM
    // 정적 변수 뒤 빈 곳은 전부 mem 힙 (공용 mem.h)
    memInit(psramGetFreeBegin(), psramGetAddr() + psramGetLength() - psramGetFreeBegin());
#endif
  }

#if CLI_USE(HW_PSRAM)
  cliAdd("psram", cliCmd);
#endif
  return is_init;
}

bool psramIsInit(void)
{
  return is_init;
}

uint32_t psramGetAddr(void)
{
  return PSRAM_ADDR_CACHED;
}

uint32_t psramGetLength(void)
{
  return is_init ? (uint32_t)psram_get_size() : 0;
}

// XIP 캐시의 dirty 줄을 PSRAM 에 내보내고 비운다 (RP2350 의 clean_all 은 비우기까지 한다, E11).
// 캐시 16 KB 만 훑으므로 빠르다. 플래시 코드 줄도 비워져 잠깐 느려질 뿐 안전하다.
void psramCacheSync(void)
{
  xip_cache_clean_all();
}

// 정적 변수 (SDK __psram · PSRAM_BSS) 뒤 첫 주소 (4 KB 정렬). 할당기 · 시험이 여기부터 쓴다.
uint32_t psramGetFreeBegin(void)
{
  uint32_t end = MAX((uint32_t)__psram_end__, (uint32_t)__psram_bss_end__);

  end = MAX(end, PSRAM_ADDR_CACHED);
  return (end + 4095) & ~4095u;
}




#if CLI_USE(HW_PSRAM)

// 주소마다 다른 값. 주소선이 붙거나 끊겨도 (같은 칸을 두 번 쓰는 꼴) 드러난다.
static inline uint32_t testPattern(uint32_t i, uint32_t seed)
{
  uint32_t x = i * 0x9E3779B1u + seed;
  x ^= x >> 15;
  return x;
}

// 전체를 쓰고 다시 읽어 맞춰 본다. 비캐시 주소로 해서 칩을 바로 본다.
static bool psramTest(uint32_t begin, uint32_t size, uint32_t seed, uint32_t *p_err, uint32_t *p_w_us, uint32_t *p_r_us)
{
  volatile uint32_t *p = (volatile uint32_t *)(PSRAM_ADDR_NOCACHE + begin);
  uint32_t words = size / 4;
  uint32_t err = 0;
  uint32_t t;

  t = micros();
  for (uint32_t i = 0; i < words; i++)
  {
    p[i] = testPattern(i, seed);
  }
  *p_w_us = micros() - t;

  t = micros();
  for (uint32_t i = 0; i < words; i++)
  {
    if (p[i] != testPattern(i, seed))
    {
      if (err < 4)
      {
        cliPrintf("  err at 0x%08X : 0x%08X != 0x%08X\n",
                  (int)(PSRAM_ADDR_CACHED + begin + i * 4), (int)p[i], (int)testPattern(i, seed));
      }
      err++;
    }
  }
  *p_r_us = micros() - t;

  *p_err = err;
  return err == 0;
}

#define BENCH_SIZE      (256 * 1024)
#define BENCH_RAND_CNT  (64 * 1024)
#define BENCH_SRAM_SIZE (32 * 1024)         // SRAM 기준값. bench 동안만 malloc 으로 받는다

// 순차 쓰기 · 읽기 (워드 단위) — MB/s
static void benchSeq(const char *p_name, volatile uint32_t *p, uint32_t size)
{
  uint32_t words = size / 4;
  uint32_t sum = 0;
  uint32_t t_w, t_r;

  t_w = micros();
  for (uint32_t i = 0; i < words; i++) p[i] = i;
  t_w = micros() - t_w;

  t_r = micros();
  for (uint32_t i = 0; i < words; i++) sum += p[i];
  t_r = micros() - t_r;

  cliPrintf("%-14s %4d KB : write %6d us %5d KB/s, read %6d us %5d KB/s  (sum 0x%08X)\n",
            p_name, (int)(size / 1024),
            (int)t_w, (int)(t_w ? (uint64_t)size * 1000000 / 1024 / t_w : 0),
            (int)t_r, (int)(t_r ? (uint64_t)size * 1000000 / 1024 / t_r : 0),
            (int)sum);
}

// 흩어진 읽기 (Lua 힙 같은 접근) — 한 번에 몇 ns
static void benchRand(const char *p_name, volatile uint32_t *p, uint32_t size)
{
  uint32_t mask = size / 4 - 1;             // size 는 2 의 거듭제곱
  uint32_t x = 12345;
  uint32_t sum = 0;
  uint32_t t;

  t = micros();
  for (uint32_t i = 0; i < BENCH_RAND_CNT; i++)
  {
    x = x * 1664525u + 1013904223u;
    sum += p[(x >> 8) & mask];
  }
  t = micros() - t;

  cliPrintf("%-14s %4d KB : random read %6d us, %4d ns/read  (sum 0x%08X)\n",
            p_name, (int)(size / 1024), (int)t, (int)((uint64_t)t * 1000 / BENCH_RAND_CNT), (int)sum);
}

void cliCmd(cli_args_t *args)
{
  bool ret = false;


  if (args->argc == 1 && args->isStr(0, "info"))
  {
    uint32_t t = qmi_hw->m[1].timing;
    uint32_t div = (t & QMI_M1_TIMING_CLKDIV_BITS) >> QMI_M1_TIMING_CLKDIV_LSB;

    cliPrintf("init       : %s\n", is_init ? "yes" : "no");
    cliPrintf("size       : %d KB\n", (int)(psramGetLength() / 1024));
    cliPrintf("static     : %d B (SDK __psram + PSRAM_BSS), free from 0x%08X\n",
              (int)(psramGetFreeBegin() - PSRAM_ADDR_CACHED), (int)psramGetFreeBegin());
    cliPrintf("addr       : 0x%08X (cached), 0x%08X (no cache)\n", PSRAM_ADDR_CACHED, PSRAM_ADDR_NOCACHE);
    cliPrintf("cs gpio    : %d\n", PICO_PSRAM_CS_PIN);
    {
      uint32_t sum = 0;
      for (int i = 0; i < 8; i++) sum |= bss_check[i];
      cliPrintf("psram_bss  : 0x%08X ~ 0x%08X, check var 0x%08X %s\n",
                (int)__psram_bss_start__, (int)__psram_bss_end__, (int)bss_check,
                sum == 0 ? "zero" : "NOT zero");
    }
    cliPrintf("timing     : 0x%08X (div %d, rxdelay %d, sck %d MHz)\n", (int)t, (int)div,
              (int)((t & QMI_M1_TIMING_RXDELAY_BITS) >> QMI_M1_TIMING_RXDELAY_LSB),
              (int)(clock_get_hz(clk_sys) / 1000000 / (div ? div : 1)));
    cliPrintf("rfmt/rcmd  : 0x%08X / 0x%08X\n", (int)qmi_hw->m[1].rfmt, (int)qmi_hw->m[1].rcmd);
    ret = true;
  }

  if (args->argc >= 1 && args->isStr(0, "test") && is_init)
  {
    uint32_t loops = (args->argc >= 2) ? args->getData(1) : 1;
    uint32_t err_total = 0;
    uint32_t size = psramGetLength();
    void    *p_buf = NULL;

    // mem 힙에서 받을 수 있는 가장 큰 덩어리 (256 KB 씩 줄여 가며)
    while (size >= 256 * 1024 && (p_buf = memMalloc(size)) == NULL) size -= 256 * 1024;
    if (p_buf == NULL)
    {
      cliPrintf("no psram from mem\n");
      return;
    }

    cliPrintf("psram test : 0x%08X ~, %d KB, %d loop (mem heap block)\n", (int)p_buf, (int)(size / 1024), (int)loops);
    for (uint32_t i = 0; i < loops && cliKeepLoop(); i++)
    {
      uint32_t err, w_us, r_us;

      psramCacheSync();                     // 이 블록에 남은 캐시 줄이 비캐시 쓰기를 덮지 않게
      psramTest((uint32_t)p_buf - PSRAM_ADDR_CACHED, size, millis() ^ (i * 0x1234567u), &err, &w_us, &r_us);
      psramCacheSync();
      err_total += err;
      cliPrintf("  %3d : write %d ms, read+verify %d ms, err %d\n",
                (int)i, (int)(w_us / 1000), (int)(r_us / 1000), (int)err);
    }
    memFree(p_buf);
    cliPrintf("%s, err %d\n", err_total == 0 ? "OK" : "FAIL", (int)err_total);
    ret = true;
  }

  if (args->argc == 1 && args->isStr(0, "bench") && is_init)
  {
    uint32_t *p_sram = (uint32_t *)malloc(BENCH_SRAM_SIZE);

    cliPrintf("sys %d MHz\n", (int)(clock_get_hz(clk_sys) / 1000000));
    if (p_sram != NULL)
    {
      benchSeq ("sram",        p_sram, BENCH_SRAM_SIZE);
      benchRand("sram",        p_sram, BENCH_SRAM_SIZE);
      free(p_sram);
    }
    void    *p_buf = memMalloc(1024 * 1024);                   // 다른 곳을 건드리지 않게 mem 에서 받는다
    uint32_t off;

    if (p_buf == NULL)
    {
      cliPrintf("no psram from mem\n");
      return;
    }
    off = (uint32_t)p_buf - PSRAM_ADDR_CACHED;
    psramCacheSync();
    benchSeq ("psram cached",  (volatile uint32_t *)(PSRAM_ADDR_CACHED  + off), BENCH_SIZE);
    psramCacheSync();                       // 캐시로 쓴 것을 내보낸 뒤 비캐시로
    benchSeq ("psram nocache", (volatile uint32_t *)(PSRAM_ADDR_NOCACHE + off), BENCH_SIZE);
    psramCacheSync();
    benchRand("psram cached",  (volatile uint32_t *)(PSRAM_ADDR_CACHED  + off), 8 * 1024);
    benchRand("psram cached",  (volatile uint32_t *)(PSRAM_ADDR_CACHED  + off), 1024 * 1024);
    psramCacheSync();
    benchRand("psram nocache", (volatile uint32_t *)(PSRAM_ADDR_NOCACHE + off), 1024 * 1024);
    memFree(p_buf);
    ret = true;
  }

  if (ret == false)
  {
    cliPrintf("psram info\n");
    cliPrintf("psram test [loops]   (largest block from mem heap)\n");
    cliPrintf("psram bench\n");
  }
}
#endif

#endif
