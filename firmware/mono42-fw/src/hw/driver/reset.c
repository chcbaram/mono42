/*
 * reset.c — 리셋 원인과 BOOTSEL 진입 (RP2350)
 *
 * 헤더 (common/hw/include/reset.h) 는 xiao-stm32c5 의 것을 그대로 쓴다. 구현만 RP2350 판이다.
 *
 *   원인     POWMAN_CHIP_RESET 의 HAD_* (qmk-link 와 같다) + 우리가 남긴 원인 (scratch)
 *   남기기   watchdog scratch[0..1]. watchdog_reboot() 은 넘기지만 전원은 못 넘긴다
 *   uf2      RP2350 BOOTROM 의 UF2 (BOOTSEL). 언제나 살아 있다
 *   boot     우리 부트로더 (mono42-boot, 42~). [1] 의 부트 모드 MODE_BIT_BOOT 를 세우고 리셋하면
 *            부트로더가 main() 처음에 이것을 보고 앱으로 넘어가지 않고 머문다 (부트로더 boot.c bootUp)
 *
 * scratch 배치 — ★ [0] [1] 만 쓴다 (실기 2026-12-14)
 *   [2] [3] 은 BOOTROM 재부팅 (rom_reboot 의 p0 · p1) 이, [4]~[7] 은 watchdog_reboot() 이 쓴다.
 *   처음에 [2]~[5] 에 두었더니 UF2 굽기 뒤 부트 모드가 0x10000000, 횟수가 217 로 깨져 있었다.
 *
 *   [0] 매직 (상위 16비트 "M4") | 부팅 횟수 (하위 16비트)
 *   [1] 남긴 원인 (bit 0~7) | 부트 모드 (8~15) | 확인 전 점프 횟수 (16~23) | 폴트 횟수 (24~31)
 *
 * POWMAN 의 HAD_POR 은 소프트 리셋 · UF2 재부팅 뒤에도 서 있었다 (실기). scratch 는 전원을 넣으면
 * 지워지므로, 매직이 살아 있으면 전원 인가가 아니다 → POWER 를 지운다.
 */
#include "reset.h"


#ifdef _USE_HW_RESET
#include "cli.h"
#include "log.h"
#include "pico/bootrom.h"
#include "hardware/watchdog.h"
#include "hardware/structs/powman.h"
#include "hardware/structs/watchdog.h"


#define SCRATCH_MAGIC       0x4D340000u   // "M4"
#define SCRATCH_MAGIC_MASK  0xFFFF0000u

#define SCR0                (watchdog_hw->scratch[0])
#define SCR1                (watchdog_hw->scratch[1])

// [1] 의 바이트 하나를 읽고 쓴다
#define SCR1_GET(sh)        ((SCR1 >> (sh)) & 0xFF)
#define SCR1_SET(sh, v)     (SCR1 = (SCR1 & ~(0xFFu << (sh))) | (((uint32_t)(v) & 0xFF) << (sh)))
#define SH_REASON           0
#define SH_MODE             8
#define SH_BOOT_TRY         16
#define SH_FAULT            24


#if CLI_USE(HW_RESET)
static void cliCmd(cli_args_t *args);
#endif

static bool     is_init    = false;
static uint32_t reset_bits = 0;
static uint32_t chip_reset = 0;
static uint32_t boot_mode  = 0;

static const char *reset_bit_str[RESET_BIT_MAX] =
{
  "POWER",
  "PIN",
  "WDG",
  "SOFT",
  "ETC",
  "FAULT",
  "JUMP",
};




bool resetInit(void)
{
  // HAD_* 는 읽기 전용이다. 여러 개가 같이 설 수 있다.
  chip_reset = powman_hw->chip_reset;

  if (chip_reset & POWMAN_CHIP_RESET_HAD_RUN_LOW_BITS)
  {
    reset_bits |= (1 << RESET_BIT_PIN);
  }
  if (chip_reset & (POWMAN_CHIP_RESET_HAD_WATCHDOG_RESET_SWCORE_BITS |
                    POWMAN_CHIP_RESET_HAD_WATCHDOG_RESET_PSM_BITS |
                    POWMAN_CHIP_RESET_HAD_WATCHDOG_RESET_POWMAN_BITS))
  {
    reset_bits |= (1 << RESET_BIT_WDG);
  }
  if (chip_reset & POWMAN_CHIP_RESET_HAD_HZD_SYS_RESET_REQ_BITS)
  {
    reset_bits |= (1 << RESET_BIT_SOFT);
  }
  if (chip_reset & (POWMAN_CHIP_RESET_HAD_POR_BITS | POWMAN_CHIP_RESET_HAD_BOR_BITS))
  {
    reset_bits |= (1 << RESET_BIT_POWER);
  }
  if (chip_reset & (POWMAN_CHIP_RESET_HAD_GLITCH_DETECT_BITS |
                    POWMAN_CHIP_RESET_HAD_RESCUE_BITS |
                    POWMAN_CHIP_RESET_HAD_DP_RESET_REQ_BITS |
                    POWMAN_CHIP_RESET_HAD_SWCORE_PD_BITS))
  {
    reset_bits |= (1 << RESET_BIT_ETC);
  }

  // scratch 가 우리 것이면 남긴 원인 · 모드를 읽고 지운다. 아니면 (전원 인가) 새로 시작한다.
  if ((SCR0 & SCRATCH_MAGIC_MASK) == SCRATCH_MAGIC)
  {
    reset_bits &= ~(1 << RESET_BIT_POWER);    // 위 주석: HAD_POR 이 남아 있어도 전원 인가가 아니다
    reset_bits |= SCR1_GET(SH_REASON);
    boot_mode   = SCR1_GET(SH_MODE);
    SCR0        = SCRATCH_MAGIC | ((SCR0 + 1) & 0xFFFF);
  }
  else
  {
    SCR0 = SCRATCH_MAGIC | 1;
    SCR1 = 0;
  }
  SCR1_SET(SH_REASON, 0);
  SCR1_SET(SH_MODE, 0);

  is_init = true;

#if CLI_USE(HW_RESET)
  cliAdd("reset", cliCmd);
#endif
  return is_init;
}

void resetLog(void)
{
  logPrintf("Reset    \t\t: 0x%08X, count %d\n", (int)chip_reset, (int)resetGetCount());
  for (int i = 0; i < RESET_BIT_MAX; i++)
  {
    if (reset_bits & (1 << i))
    {
      logPrintf("         \t\t  %s\n", reset_bit_str[i]);
    }
  }
}

void resetToBoot(void)
{
  resetSetBootMode(1 << MODE_BIT_BOOT);
  resetToResetBy(RESET_BIT_SOFT);
}

void resetToUpdate(void)
{
  resetSetBootMode(1 << MODE_BIT_UPDATE);
  resetToResetBy(RESET_BIT_SOFT);
}

void resetToReset(void)
{
  resetToResetBy(RESET_BIT_SOFT);
}

void resetToUf2(void)
{
  // RP2350 BOOTROM 의 UF2 (RP2350 드라이브). 돌아오지 않는다.
  reset_usb_boot(0, 0);
}

void resetToResetBy(uint32_t reset_bit)
{
  resetMarkReason(reset_bit);
  watchdog_reboot(0, 0, 10);
  while (1);
}

void resetMarkReason(uint32_t reset_bit)
{
  if (reset_bit < RESET_BIT_MAX)
  {
    SCR1_SET(SH_REASON, SCR1_GET(SH_REASON) | (1 << reset_bit));
  }
}

uint32_t resetGetBits(void)
{
  return reset_bits;
}

void resetSetBits(uint32_t data)
{
  reset_bits = data;
}

void resetSetBootMode(uint32_t data)
{
  SCR1_SET(SH_MODE, data);
}

uint32_t resetGetBootMode(void)
{
  return boot_mode;
}

uint32_t resetGetCount(void)
{
  return SCR0 & 0xFFFF;
}

uint32_t resetGetBootTry(void)
{
  return SCR1_GET(SH_BOOT_TRY);
}

void resetSetBootTry(uint32_t count)
{
  SCR1_SET(SH_BOOT_TRY, count > 0xFF ? 0xFF : count);
}

uint32_t resetGetFaultCount(void)
{
  return SCR1_GET(SH_FAULT);
}

void resetIncFaultCount(void)
{
  if (SCR1_GET(SH_FAULT) < 0xFF) SCR1_SET(SH_FAULT, SCR1_GET(SH_FAULT) + 1);
}

void resetConfirmBoot(void)
{
  SCR1_SET(SH_BOOT_TRY, 0);
  SCR1_SET(SH_FAULT, 0);
}


#if CLI_USE(HW_RESET)
void cliCmd(cli_args_t *args)
{
  bool ret = false;


  if (args->argc == 1 && args->isStr(0, "info"))
  {
    cliPrintf("CHIP_RESET : 0x%08X\n", (int)chip_reset);
    cliPrintf("count      : %d\n", (int)resetGetCount());
    cliPrintf("boot mode  : 0x%X\n", (int)boot_mode);
    for (int i = 0; i < RESET_BIT_MAX; i++)
    {
      if (reset_bits & (1 << i))
      {
        cliPrintf("             %s\n", reset_bit_str[i]);
      }
    }
    ret = true;
  }

  if (args->argc == 1 && args->isStr(0, "boot"))
  {
    cliPrintf("reboot to bootloader...\n");
    delay(100);
    resetToBoot();
    ret = true;
  }

  if (args->argc == 1 && args->isStr(0, "uf2"))
  {
    cliPrintf("reboot to BOOTSEL (UF2)...\n");
    delay(100);
    resetToUf2();
    ret = true;
  }

  if (args->argc == 1 && args->isStr(0, "reset"))
  {
    cliPrintf("reboot...\n");
    delay(100);
    resetToReset();
    ret = true;
  }

  if (ret == false)
  {
    cliPrintf("reset info\n");
    cliPrintf("reset boot\n");
    cliPrintf("reset uf2\n");
    cliPrintf("reset reset\n");
  }
}
#endif

#endif
