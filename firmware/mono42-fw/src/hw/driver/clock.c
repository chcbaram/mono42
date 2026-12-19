/*
 * clock.c — 시스템 클럭 · 오버클럭 (25)
 *
 * 바꾸는 차례 (clockSetSys):
 *   올릴 때  : 전압 ↑ → 플래시 분주 (새 클럭 기준) → clk_sys ↑ → clk_peri
 *   내릴 때  : clk_sys ↓ → clk_peri → 플래시 분주 → 전압 ↓
 *   플래시 분주 · RXDELAY 는 clk_sys 주기 단위라 "새 클럭에 맞는 값" 은 더 느린 클럭에서도 안전하다
 *   (SCK 만 느려진다). 그래서 올릴 때는 분주를 먼저, 내릴 때는 나중에 바꾼다.
 *
 * 전압 표는 보수적으로 잡았다 (docs/25-clock.md). 1.30 V 를 넘기려면 vreg_disable_voltage_limit()
 * 이 필요하고 칩 수명에 영향이 있어 쓰지 않는다.
 *
 * 플래시 (W25Q128JV, 데이터시트 133 MHz) 는 SCK ≤ HW_CLOCK_FLASH_MAX_HZ 로 둔다.
 * RXDELAY 는 SDK 의 PSRAM 규칙 (hardware_psram/psram.c) 을 따른다: 분주와 같게, SCK 가 100 MHz 를
 * 넘으면 +1.
 *
 * QMI 타이밍은 XIP 가 그 레지스터로 플래시를 읽는 중에 바꾸므로 RAM 에서 인터럽트를 끄고 바꾼다.
 * SMP (26) 에서는 다른 코어도 플래시에서 코드를 읽고 있으므로, 바꾸는 차례 전체를
 * flash_safe_execute() 안에서 돈다 (다른 코어를 RAM 에 세워 두고 이 코어 인터럽트를 끈다).
 *
 * PSRAM (QMI 창 1, 30): 타이밍 (분주 · RXDELAY · MAX_SELECT · MIN_DESELECT) 이 clk_sys 주기 단위라
 * 클럭을 바꿀 때 같이 바꾼다. 계산은 SDK psram_configure_params() 와 같은 식 (새 클럭 기준).
 * 바꾸는 동안에는 두 클럭 모두에서 안전한 값 (빠른 쪽 분주, MAX_SELECT 작은 쪽, MIN_DESELECT 큰 쪽)
 * 을 먼저 넣고, 끝난 뒤 새 값으로. psram_set_params() 로 SDK 에도 알려 플래시 쓰기 뒤 다시 켤 때
 * (flash_start_xip → CS1 setup) 같은 값이 들어가게 한다.
 *
 * 부팅 클럭 (2026-12-15): clockInit() 이 HW_CLOCK_BOOT_MHZ 로 맞춘다 (hwInit 앞쪽, uart · usb 전).
 */
#include "clock.h"


#ifdef _USE_HW_CLOCK
#include "cli.h"
#include "hardware/clocks.h"
#include "hardware/vreg.h"
#include "hardware/adc.h"
#include "hardware/sync.h"
#include "hardware/structs/qmi.h"
#include "pico/flash.h"
#include "hardware/psram.h"
#include <stdlib.h>
#include <string.h>


typedef struct
{
  uint32_t          mhz_max;
  enum vreg_voltage vreg;
  const char       *p_str;
} clock_vreg_t;

static const clock_vreg_t vreg_tbl[] =
{
  { 150, VREG_VOLTAGE_1_10, "1.10" },     // 기본 (전원 인가 값)
  { 200, VREG_VOLTAGE_1_15, "1.15" },
  { 266, VREG_VOLTAGE_1_20, "1.20" },
  { 300, VREG_VOLTAGE_1_30, "1.30" },
};
#define VREG_TBL_MAX    (sizeof(vreg_tbl)/sizeof(vreg_tbl[0]))


#if CLI_USE(HW_CLOCK)
static void cliCmd(cli_args_t *args);
#endif
static const clock_vreg_t *clockFindVreg(uint32_t mhz);
static void clockCalcFlash(uint32_t sys_hz, uint32_t *p_div, uint32_t *p_rxdelay);
static void clockSetFlash(uint32_t div, uint32_t rxdelay);
static void clockSetPeri(uint32_t sys_hz);

typedef struct
{
  uint32_t div;
  uint32_t rxdelay;
  uint32_t max_select;
  uint32_t min_deselect;
} clock_psram_t;

static void clockCalcPsram(uint32_t sys_hz, clock_psram_t *p);
static void clockGetPsram(clock_psram_t *p);
static void clockSetPsram(const clock_psram_t *p);


static bool is_init = false;




bool clockInit(void)
{
  adc_init();
  adc_set_temp_sensor_enabled(true);

  // 부팅 때는 clk_peri = clk_sys (SDK runtime_init). clockSetSys() 를 거치면 같은 규칙으로 다시 잡는다.
  is_init = true;

  // 부팅 클럭 — 한 번 맞추고 실행 중에는 바꾸지 않는다 (clock set 은 시험용, docs/25-clock.md)
  bool boot_ok = clockSetSys(HW_CLOCK_BOOT_MHZ);
  if (boot_ok != true)
  {
    logPrintf("[E_] clockSetSys(%d) fail\n", HW_CLOCK_BOOT_MHZ);
  }

  logPrintf("[OK] clockInit()\n");
  logPrintf("     sys %d MHz, peri %d MHz, flash div %d\n",
            (int)(clock_get_hz(clk_sys)/1000000),
            (int)(clock_get_hz(clk_peri)/1000000),
            (int)((qmi_hw->m[0].timing & QMI_M0_TIMING_CLKDIV_BITS) >> QMI_M0_TIMING_CLKDIV_LSB));

#if CLI_USE(HW_CLOCK)
  cliAdd("clock", cliCmd);
#endif
  return is_init;
}

uint32_t clockGetSysMhz(void)
{
  return clock_get_hz(clk_sys) / 1000000;
}

const clock_vreg_t *clockFindVreg(uint32_t mhz)
{
  for (uint32_t i=0; i<VREG_TBL_MAX; i++)
  {
    if (mhz <= vreg_tbl[i].mhz_max)
      return &vreg_tbl[i];
  }
  return NULL;
}

void clockCalcFlash(uint32_t sys_hz, uint32_t *p_div, uint32_t *p_rxdelay)
{
  uint32_t div = (sys_hz + HW_CLOCK_FLASH_MAX_HZ - 1) / HW_CLOCK_FLASH_MAX_HZ;

  if (div < 2) div = 2;                     // 부팅 값 (PICO_FLASH_SPI_CLKDIV 2) 보다 빠르게 하지 않는다
  *p_div     = div;
  *p_rxdelay = div + ((sys_hz / div) > 100000000 ? 1 : 0);
  if (*p_rxdelay > 7) *p_rxdelay = 7;
}

// XIP 가 쓰는 QMI 창 0 의 타이밍을 바꾼다. 이 함수가 도는 동안 플래시를 읽으면 안 된다.
void __no_inline_not_in_flash_func(clockSetFlash)(uint32_t div, uint32_t rxdelay)
{
  uint32_t irq = save_and_disable_interrupts();
  uint32_t timing;

  // 진행 중인 XIP 접근이 끝나기를 기다린다
  while (qmi_hw->direct_csr & QMI_DIRECT_CSR_BUSY_BITS) { }

  timing  = qmi_hw->m[0].timing;
  timing &= ~(QMI_M0_TIMING_CLKDIV_BITS | QMI_M0_TIMING_RXDELAY_BITS);
  timing |= (div << QMI_M0_TIMING_CLKDIV_LSB) & QMI_M0_TIMING_CLKDIV_BITS;
  timing |= (rxdelay << QMI_M0_TIMING_RXDELAY_LSB) & QMI_M0_TIMING_RXDELAY_BITS;
  qmi_hw->m[0].timing = timing;

  __dsb();
  __isb();
  restore_interrupts(irq);
}

// SDK psram_configure_params() 와 같은 식. sys_hz 는 새 클럭.
void clockCalcPsram(uint32_t sys_hz, clock_psram_t *p)
{
  uint32_t div = (sys_hz + PICO_DEFAULT_PSRAM_MAX_FREQ - 1) / PICO_DEFAULT_PSRAM_MAX_FREQ;
  uint32_t period_fs;
  int32_t  min_desel;

  if (div == 1 && sys_hz > 100000000) div = 2;
  p->div     = div;
  p->rxdelay = div + ((sys_hz / div) > 100000000 ? 1 : 0);

  period_fs     = (uint32_t)(1000000000000000ull / sys_hz);
  p->max_select = (uint32_t)(((uint64_t)PICO_DEFAULT_PSRAM_MAX_SELECT * 1000000ull) / (64ull * period_fs));
  min_desel     = (int32_t)((PICO_DEFAULT_PSRAM_MIN_DESELECT * 1000000 + (period_fs - 1)) / period_fs) - (int32_t)((div + 1) / 2);
  p->min_deselect = min_desel > 0 ? (uint32_t)min_desel : 0;
}

void clockGetPsram(clock_psram_t *p)
{
  uint32_t t = qmi_hw->m[1].timing;

  p->div          = (t & QMI_M1_TIMING_CLKDIV_BITS) >> QMI_M1_TIMING_CLKDIV_LSB;
  p->rxdelay      = (t & QMI_M1_TIMING_RXDELAY_BITS) >> QMI_M1_TIMING_RXDELAY_LSB;
  p->max_select   = (t & QMI_M1_TIMING_MAX_SELECT_BITS) >> QMI_M1_TIMING_MAX_SELECT_LSB;
  p->min_deselect = (t & QMI_M1_TIMING_MIN_DESELECT_BITS) >> QMI_M1_TIMING_MIN_DESELECT_LSB;
}

// QMI 창 1 타이밍만 바꾼다 (COOLDOWN · PAGEBREAK 는 SDK 가 넣은 값 그대로)
void __no_inline_not_in_flash_func(clockSetPsram)(const clock_psram_t *p)
{
  uint32_t irq = save_and_disable_interrupts();
  uint32_t t;

  while (qmi_hw->direct_csr & QMI_DIRECT_CSR_BUSY_BITS) { }

  t  = qmi_hw->m[1].timing;
  t &= ~(QMI_M1_TIMING_CLKDIV_BITS | QMI_M1_TIMING_RXDELAY_BITS |
         QMI_M1_TIMING_MAX_SELECT_BITS | QMI_M1_TIMING_MIN_DESELECT_BITS);
  t |= (p->div          << QMI_M1_TIMING_CLKDIV_LSB)       & QMI_M1_TIMING_CLKDIV_BITS;
  t |= (p->rxdelay      << QMI_M1_TIMING_RXDELAY_LSB)      & QMI_M1_TIMING_RXDELAY_BITS;
  t |= (p->max_select   << QMI_M1_TIMING_MAX_SELECT_LSB)   & QMI_M1_TIMING_MAX_SELECT_BITS;
  t |= (p->min_deselect << QMI_M1_TIMING_MIN_DESELECT_LSB) & QMI_M1_TIMING_MIN_DESELECT_BITS;
  qmi_hw->m[1].timing = t;

  __dsb();
  __isb();
  restore_interrupts(irq);
}

void clockSetPeri(uint32_t sys_hz)
{
  uint32_t peri_hz = sys_hz;

  // clk_peri 분주는 정수 1 · 2 · 3 (RP2350 CLK_PERI_DIV)
  for (uint32_t div=1; div<=3; div++)
  {
    peri_hz = sys_hz / div;
    if (peri_hz <= HW_CLOCK_PERI_MAX_HZ) break;
  }
  clock_configure(clk_peri, 0, CLOCKS_CLK_PERI_CTRL_AUXSRC_VALUE_CLKSRC_PLL_SYS, sys_hz, peri_hz);
}

typedef struct
{
  const clock_vreg_t *p_vreg;
  uint32_t mhz;
  uint32_t cur_mhz;
  uint32_t new_hz;
  uint32_t div;
  uint32_t rxdelay;
  uint     vco, pd1, pd2;
} clock_req_t;

static void clockApplySys(void *param);


bool clockSetSys(uint32_t mhz)
{
  clock_req_t req;

  req.p_vreg  = clockFindVreg(mhz);
  req.mhz     = mhz;
  req.cur_mhz = clockGetSysMhz();
  req.new_hz  = mhz * 1000000;

  if (is_init != true || req.p_vreg == NULL || mhz < 48)
    return false;
  if (check_sys_clock_hz(req.new_hz, &req.vco, &req.pd1, &req.pd2) != true)
    return false;                           // PLL 로 정확히 만들 수 없는 값

  clockCalcFlash(req.new_hz, &req.div, &req.rxdelay);

  // 다른 코어를 세워 두고 바꾼다 (SMP). 전압 1 ms 기다림을 포함해 수 ms.
  return flash_safe_execute(clockApplySys, &req, 100) == PICO_OK;
}

void clockApplySys(void *param)
{
  clock_req_t *p = (clock_req_t *)param;
  const clock_vreg_t *p_vreg = p->p_vreg;
  uint32_t mhz = p->mhz, cur_mhz = p->cur_mhz, new_hz = p->new_hz;
  uint32_t div = p->div, rxdelay = p->rxdelay;
  uint     vco = p->vco, pd1 = p->pd1, pd2 = p->pd2;

  bool          is_psram = psram_is_available();
  clock_psram_t ps_old, ps_new, ps_mid;

  if (is_psram)
  {
    clockGetPsram(&ps_old);
    clockCalcPsram(new_hz, &ps_new);

    // 바꾸는 동안 두 클럭 모두에서 안전한 값: 분주 · RXDELAY 는 빠른 클럭 쪽 (느린 클럭에서는 SCK 만
    // 느려진다), MAX_SELECT 는 작은 쪽 (CS 를 오래 잡지 않게), MIN_DESELECT 는 큰 쪽.
    ps_mid = (mhz >= cur_mhz) ? ps_new : ps_old;
    ps_mid.max_select   = MIN(ps_old.max_select, ps_new.max_select);
    ps_mid.min_deselect = MAX(ps_old.min_deselect, ps_new.min_deselect);
    clockSetPsram(&ps_mid);
  }

  if (mhz >= cur_mhz)
  {
    vreg_set_voltage(p_vreg->vreg);
    busy_wait_us(1000);                     // 전압이 자리 잡을 때까지 (SDK 기본 1 ms)
    clockSetFlash(div, rxdelay);
    set_sys_clock_pll(vco, pd1, pd2);
    clockSetPeri(new_hz);
  }
  else
  {
    set_sys_clock_pll(vco, pd1, pd2);
    clockSetPeri(new_hz);
    clockSetFlash(div, rxdelay);
    vreg_set_voltage(p_vreg->vreg);
  }

  if (is_psram)
  {
    clockSetPsram(&ps_new);
    psram_set_params(ps_new.div, ps_new.rxdelay, ps_new.max_select, ps_new.min_deselect);
  }
}

float clockGetTemp(void)
{
  uint16_t raw;
  float    volt;

  adc_select_input(ADC_TEMPERATURE_CHANNEL_NUM);
  raw  = adc_read();
  volt = raw * 3.3f / 4096.0f;

  return 27.0f - (volt - 0.706f) / 0.001721f;   // 데이터시트 식 (보정 안 함, ±수 ℃)
}




#if CLI_USE(HW_CLOCK)

static const char *clockVregStr(enum vreg_voltage v)
{
  for (uint32_t i=0; i<VREG_TBL_MAX; i++)
  {
    if (vreg_tbl[i].vreg == v) return vreg_tbl[i].p_str;
  }
  return "?";
}

// CPU 일 — RAM 버퍼 CRC32 (소프트웨어). 코드는 플래시 XIP 에서 돈다 (캐시에 올라간 뒤).
static uint32_t benchCrc(const uint8_t *p, uint32_t len, uint32_t crc)
{
  crc = ~crc;
  for (uint32_t i=0; i<len; i++)
  {
    crc ^= p[i];
    for (int k=0; k<8; k++)
      crc = (crc >> 1) ^ (0xEDB88320U & (0U - (crc & 1)));
  }
  return ~crc;
}

// 플래시 읽기 — 캐시를 거치지 않는 창 (XIP_NOCACHE_NOALLOC) 으로 읽어 더한다.
// 같은 플래시 내용이므로 클럭이 바뀌어도 합이 같아야 한다 → 다르면 플래시 타이밍이 틀렸다.
static uint32_t benchFlash(uint32_t len)
{
  const volatile uint32_t *p = (const volatile uint32_t *)XIP_NOCACHE_NOALLOC_BASE;
  uint32_t sum = 0;

  for (uint32_t i=0; i<len/4; i++)
  {
    sum = (sum << 1 | sum >> 31) ^ p[i];
  }
  return sum;
}

typedef struct
{
  uint32_t cpu_us;
  uint32_t cpu_crc;
  uint32_t flash_us;
  uint32_t flash_sum;
} bench_t;

#define BENCH_RAM_SIZE      (16*1024)
#define BENCH_FLASH_SIZE    (1024*1024)

static void clockBench(bench_t *p_b)
{
  uint8_t *buf = malloc(BENCH_RAM_SIZE);       // SRAM 속도를 잰다 — 늘 잡아 두지 않고 잴 때만 (55, SRAM 비우기)
  uint32_t t;

  if (buf == NULL)
  {
    memset(p_b, 0, sizeof(*p_b));
    return;
  }
  for (int i=0; i<BENCH_RAM_SIZE; i++) buf[i] = (uint8_t)(i * 7 + (i >> 8));

  t = micros();
  p_b->cpu_crc = benchCrc(buf, BENCH_RAM_SIZE, 0);
  p_b->cpu_us  = micros() - t;
  free(buf);

  t = micros();
  p_b->flash_sum = benchFlash(BENCH_FLASH_SIZE);
  p_b->flash_us  = micros() - t;
}

static void clockPrintInfo(void)
{
  uint32_t timing = qmi_hw->m[0].timing;
  uint32_t div    = (timing & QMI_M0_TIMING_CLKDIV_BITS) >> QMI_M0_TIMING_CLKDIV_LSB;
  uint32_t rxd    = (timing & QMI_M0_TIMING_RXDELAY_BITS) >> QMI_M0_TIMING_RXDELAY_LSB;

  cliPrintf("clk_sys    : %d MHz\n", (int)(clock_get_hz(clk_sys)/1000000));
  cliPrintf("clk_peri   : %d MHz\n", (int)(clock_get_hz(clk_peri)/1000000));
  cliPrintf("clk_usb    : %d MHz\n", (int)(clock_get_hz(clk_usb)/1000000));
  cliPrintf("clk_ref    : %d MHz\n", (int)(clock_get_hz(clk_ref)/1000000));
  cliPrintf("vreg       : %s V\n", clockVregStr(vreg_get_voltage()));
  cliPrintf("flash      : div %d, rxdelay %d, sck %d MHz (timing 0x%08X)\n",
            (int)div, (int)rxd, (int)(clock_get_hz(clk_sys)/1000000/(div ? div : 1)), (int)timing);
  if (psram_is_available())
  {
    clock_psram_t ps;

    clockGetPsram(&ps);
    cliPrintf("psram      : div %d, rxdelay %d, sck %d MHz, max_sel %d, min_desel %d (timing 0x%08X)\n",
              (int)ps.div, (int)ps.rxdelay, (int)(clock_get_hz(clk_sys)/1000000/(ps.div ? ps.div : 1)),
              (int)ps.max_select, (int)ps.min_deselect, (int)qmi_hw->m[1].timing);
  }
  cliPrintf("temp       : %d.%d C\n", (int)clockGetTemp(), (int)(clockGetTemp()*10) % 10);
}

void cliCmd(cli_args_t *args)
{
  bool ret = false;


  if (args->argc == 1 && args->isStr(0, "info"))
  {
    clockPrintInfo();
    ret = true;
  }

  if (args->argc == 2 && args->isStr(0, "set"))
  {
    uint32_t mhz = (uint32_t)args->getData(1);

    cliPrintf("set %d MHz : ", (int)mhz);
    delay(10);                              // 출력이 USB 로 나간 뒤 바꾼다
    cliPrintf("%s\n", clockSetSys(mhz) ? "OK" : "FAIL (48~300, PLL 로 만들 수 있는 값)");
    clockPrintInfo();
    ret = true;
  }

  if (args->argc == 1 && args->isStr(0, "bench"))
  {
    bench_t b;

    clockBench(&b);
    cliPrintf("sys %d MHz\n", (int)clockGetSysMhz());
    cliPrintf("cpu   crc32 16KB : %6d us  crc   0x%08X\n", (int)b.cpu_us, (int)b.cpu_crc);
    cliPrintf("flash read  1MB  : %6d us  sum   0x%08X  %d KB/s\n",
              (int)b.flash_us, (int)b.flash_sum, (int)(BENCH_FLASH_SIZE / 1024 * 1000000ULL / b.flash_us));
    ret = true;
  }

  // 오래 돌리기 — 같은 일을 반복하며 결과가 첫 번째와 같은지, 온도. 아무 키나 누르면 끝.
  if (args->argc == 2 && args->isStr(0, "stress"))
  {
    uint32_t sec   = (uint32_t)args->getData(1);
    uint32_t start = millis();
    uint32_t pre   = start;
    uint32_t loop  = 0;
    uint32_t err   = 0;
    bench_t  ref, b;

    clockBench(&ref);
    cliPrintf("stress %d s at %d MHz, %s V\n", (int)sec, (int)clockGetSysMhz(), clockVregStr(vreg_get_voltage()));

    while (cliKeepLoop() && millis() - start < sec * 1000)
    {
      clockBench(&b);
      loop++;
      if (b.cpu_crc != ref.cpu_crc || b.flash_sum != ref.flash_sum) err++;

      if (millis() - pre >= 5000)
      {
        pre = millis();
        cliPrintf("  %4d s  loop %5d  err %d  temp %d C\n",
                  (int)((pre - start)/1000), (int)loop, (int)err, (int)clockGetTemp());
      }
      delay(1);
    }
    cliPrintf("done  loop %d  err %d  temp %d C\n", (int)loop, (int)err, (int)clockGetTemp());
    ret = true;
  }

  if (ret == false)
  {
    cliPrintf("clock info\n");
    cliPrintf("clock set mhz\n");
    cliPrintf("clock bench\n");
    cliPrintf("clock stress sec\n");
  }
}
#endif

#endif
