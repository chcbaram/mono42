#include "fault.h"


#ifdef _USE_HW_FAULT
#include <stdarg.h>
#include "cli.h"
#include "led.h"
#include "reset.h"
#include "hardware/sync.h"
#include "rtos/rtos.h"
#include "hardware/watchdog.h"
#include "hardware/structs/scb.h"


/*
 * 폴트 기록 (23) — xiao fault.c 를 RP2350 · RTOS 없음에 맞췄다.
 *
 *   HardFault        → isr_hardfault (naked) → faultReset("HardFault", 쌓인 레지스터)
 *   SDK panic()      → PICO_PANIC_FUNCTION=faultPanic (src/CMakeLists.txt) → faultReset(메시지)
 *   assert · _exit   → newlib 약한 함수를 덮어 faultReset
 *   다음 부팅        → faultInit() 이 로그로 찍는다. CLI `fault info` 로 다시 본다
 *
 *   faultReset: 인터럽트 끄기 → 기록 → 리셋 원인 FAULT (watchdog scratch) → LED 10 Hz 2 초 → watchdog 리셋
 *
 * 기록은 SRAM 맨 끝 MONO42_FAULT_LOG_ADDR (앱 · 부트로더 링커가 같이 비워 둔다, 53) 에 둔다.
 * 처음 (23) 에는 .uninitialized_data 였는데, 부트로더 (42) 를 지나면 부트로더의 .data 가 덮었다.
 * PC · LR 은 `arm-none-eabi-addr2line -f -e build/src/mono42-fw.elf <PC> <LR>` 로 푼다.
 *
 * task 칸: RTOS 가 없으므로 문맥을 적는다 — "main" 또는 "exc <번호>" (16 이상은 IRQ 번호 + 16).
 */

#define FAULT_MAGIC       0x5555AAAAU
#define FAULT_MAGIC_SEEN  0x5555AAABU     // 찍은 뒤에도 CLI 로 볼 수 있게 남긴다

#define CFSR_MMARVALID    (1U << 7)
#define CFSR_BFARVALID    (1U << 15)


#if CLI_USE(HW_FAULT)
static void cliCmd(cli_args_t *args);
#endif
static void faultCopyStr(volatile char *p_dst, const char *p_src, uint32_t size);
static void faultPrint(void (*p_print)(const char *fmt, ...));

void faultHardFaultC(uint32_t *p_stack);
void faultPanic(const char *fmt, ...);

// SRAM 끝의 비워 둔 자리 (bsp/board/mono42.h). .uninitialized_data 는 리셋 뒤 부트로더의 .data 가 덮는다 (53)
#define fault_log (*(volatile fault_log_t *)MONO42_FAULT_LOG_ADDR)
_Static_assert(sizeof(fault_log_t) <= MONO42_NOINIT_SIZE, "fault_log_t must fit in the noinit area");

static bool is_fault_boot = false;




bool faultInit(void)
{
  if (fault_log.magic_number == FAULT_MAGIC)
  {
    is_fault_boot          = true;
    fault_log.magic_number = FAULT_MAGIC_SEEN;
    faultPrint(logPrintf);
  }
  else if (fault_log.magic_number != FAULT_MAGIC_SEEN)
  {
    // 처음이다 (전원 인가 또는 RAM 이 지워졌다). 횟수를 0 부터
    memset((void *)&fault_log, 0, sizeof(fault_log));
  }

#if CLI_USE(HW_FAULT)
  cliAdd("fault", cliCmd);
#endif
  return true;
}

bool faultGetLog(fault_log_t *p_log)
{
  if (p_log == NULL)
    return false;

  memcpy(p_log, (const void *)&fault_log, sizeof(fault_log_t));
  return is_fault_boot;
}

bool faultIsFaultBoot(void)
{
  return is_fault_boot;
}

uint32_t faultGetPc(void)
{
  return (is_fault_boot && fault_log.is_reg) ? fault_log.REG_PC : 0;
}

void faultRecord(const char *p_msg, uint32_t *p_stack)
{
  uint32_t count = (fault_log.magic_number == FAULT_MAGIC || fault_log.magic_number == FAULT_MAGIC_SEEN) ? fault_log.count : 0;
  uint     exc   = __get_current_exception();
  char     ctx[16];

  fault_log.count     = count + 1;
  fault_log.uptime_ms = millis();
  fault_log.REG_CFSR  = scb_hw->cfsr;
  fault_log.REG_HFSR  = scb_hw->hfsr;
  fault_log.REG_MMFAR = scb_hw->mmfar;
  fault_log.REG_BFAR  = scb_hw->bfar;

  // HardFault 에서 불리면 문맥은 HardFault (3) 자신이다. 그 전 문맥은 쌓인 PSR 의 IPSR 칸에 있다.
  if (p_stack != NULL)
  {
    exc = p_stack[7] & 0x1FF;
  }
  // 문맥 이름 뒤에 코어 번호를 붙인다 (26 SMP). 스케줄러가 돌면 태스크 이름이다.
  if (exc != 0)
    snprintf(ctx, sizeof(ctx), "exc %u@c%u", exc, get_core_num());
  else if (rtosIsRunning())
    snprintf(ctx, sizeof(ctx), "%.10s@c%u", pcTaskGetName(NULL), get_core_num());
  else
    snprintf(ctx, sizeof(ctx), "main@c%u", get_core_num());
  faultCopyStr(fault_log.task, ctx, sizeof(fault_log.task));
  faultCopyStr(fault_log.msg, p_msg, sizeof(fault_log.msg));

  if (p_stack != NULL)
  {
    fault_log.is_reg  = true;
    fault_log.REG_R0  = p_stack[0];
    fault_log.REG_R1  = p_stack[1];
    fault_log.REG_R2  = p_stack[2];
    fault_log.REG_R3  = p_stack[3];
    fault_log.REG_R12 = p_stack[4];
    fault_log.REG_LR  = p_stack[5];
    fault_log.REG_PC  = p_stack[6];
    fault_log.REG_PSR = p_stack[7];
  }
  else
  {
    fault_log.is_reg = false;
  }

  fault_log.magic_number = FAULT_MAGIC;
#ifdef _USE_HW_RESET
  resetMarkReason(RESET_BIT_FAULT);
  resetIncFaultCount();
#endif
}

bool faultReset(const char *p_msg, uint32_t *p_stack)
{
  (void)save_and_disable_interrupts();
  faultRecord(p_msg, p_stack);

  // 콘솔이 없어도 보이게 LED 10 Hz 2 초. delay() 는 USB 를 돌리므로 쓰지 않는다.
#ifdef _USE_HW_LED
  for (int i=0; i<40; i++)
  {
    ledToggle(_DEF_LED1);
    busy_wait_ms(50);
  }
#endif
  watchdog_reboot(0, 0, 0);
  while (1);
  return true;
}


//-- 폴트 입구
//
// 쌓인 레지스터 (R0~R3 · R12 · LR · PC · PSR) 의 시작을 R0 로 넘긴다.
// RTOS 가 없어 늘 MSP 지만, 나중을 위해 EXC_RETURN 의 SPSEL 비트로 고른다.
__attribute__((naked)) void isr_hardfault(void)
{
  __asm volatile(
    "tst   lr, #4             \n"
    "ite   eq                 \n"
    "mrseq r0, msp            \n"
    "mrsne r0, psp            \n"
    "b     faultHardFaultC    \n");
}

void faultHardFaultC(uint32_t *p_stack)
{
  faultReset("HardFault", p_stack);
}

// pico-sdk panic() — hard_assert · 자원 고갈 (알람 · DMA 채널 부족 등) 이 여기로 온다
void faultPanic(const char *fmt, ...)
{
  char    msg[32];
  va_list args;

  va_start(args, fmt);
  vsnprintf(msg, sizeof(msg), fmt != NULL ? fmt : "panic", args);
  va_end(args);

  faultReset(msg, NULL);
  while (1);
}

// assert() — Release 빌드는 NDEBUG 라 불리지 않는다. Debug 빌드 대비
void __assert_func(const char *file, int line, const char *func, const char *failedexpr)
{
  char msg[32];

  (void)file;
  (void)failedexpr;
  snprintf(msg, sizeof(msg), "assert %s:%d", func != NULL ? func : "?", line);
  faultReset(msg, NULL);
  while (1);
}

// abort() · exit() 의 끝. SDK 기본은 bkpt 로 멈춘다 — 디버거가 없으니 기록하고 리셋
void _exit(int status)
{
  char msg[32];

  snprintf(msg, sizeof(msg), "exit %d", status);
  faultReset(msg, NULL);
  while (1);
}


void faultPrint(void (*p_print)(const char *fmt, ...))
{
  p_print("Fault Message\n");
  p_print("  Msg    : %s\n", fault_log.msg);
  p_print("  Ctx    : %s\n", fault_log.task);
  p_print("  Count  : %d\n", (int)fault_log.count);
  p_print("  Uptime : %d ms\n", (int)fault_log.uptime_ms);
  if (fault_log.is_reg == true)
  {
    p_print("  PC     : 0x%08X\n", (int)fault_log.REG_PC);
    p_print("  LR     : 0x%08X\n", (int)fault_log.REG_LR);
    p_print("  PSR    : 0x%08X\n", (int)fault_log.REG_PSR);
    p_print("  R0-R3  : 0x%08X 0x%08X 0x%08X 0x%08X\n", (int)fault_log.REG_R0, (int)fault_log.REG_R1,
            (int)fault_log.REG_R2, (int)fault_log.REG_R3);
    p_print("  R12    : 0x%08X\n", (int)fault_log.REG_R12);
  }
  p_print("  CFSR   : 0x%08X  HFSR 0x%08X\n", (int)fault_log.REG_CFSR, (int)fault_log.REG_HFSR);
  if (fault_log.REG_CFSR & CFSR_MMARVALID) p_print("  MMFAR  : 0x%08X\n", (int)fault_log.REG_MMFAR);
  if (fault_log.REG_CFSR & CFSR_BFARVALID) p_print("  BFAR   : 0x%08X\n", (int)fault_log.REG_BFAR);
}

void faultCopyStr(volatile char *p_dst, const char *p_src, uint32_t size)
{
  uint32_t i = 0;

  if (p_src != NULL)
  {
    for (; i < size - 1 && p_src[i] != 0; i++)
      p_dst[i] = p_src[i];
  }
  for (; i < size; i++)
    p_dst[i] = 0;
}


#if CLI_USE(HW_FAULT)
static void faultCliPrint(const char *fmt, ...)
{
  char buf[128];
  va_list args;

  va_start(args, fmt);
  vsnprintf(buf, sizeof(buf), fmt, args);
  va_end(args);
  cliPrintf("%s", buf);
}

static void __attribute__((noinline)) faultTestFunc(void)
{
  // 없는 명령 (UDF) → UsageFault. 따로 켜지 않았으므로 HardFault 로 올라간다
  __asm volatile("udf #0");
}

void cliCmd(cli_args_t *args)
{
  bool ret = false;


  if (args->argc == 1 && args->isStr(0, "info"))
  {
    if (fault_log.magic_number == FAULT_MAGIC || fault_log.magic_number == FAULT_MAGIC_SEEN)
    {
      cliPrintf("last fault (%s)\n", is_fault_boot ? "reported this boot" : "from earlier boot");
      cliPrintf("fault boot : %d, pc 0x%08X\n", faultIsFaultBoot(), (int)faultGetPc());
      faultPrint(faultCliPrint);
    }
    else
    {
      cliPrintf("no fault record\n");
    }
    cliPrintf("record at 0x%08X, %d B\n", (int)&fault_log, (int)sizeof(fault_log));
    ret = true;
  }

  if (args->argc == 1 && args->isStr(0, "clear"))
  {
    memset((void *)&fault_log, 0, sizeof(fault_log));
    cliPrintf("cleared\n");
    ret = true;
  }

  if (args->argc == 2 && args->isStr(0, "test") && args->isStr(1, "udf"))
  {
    cliPrintf("UDF...\n");
    delay(100);
    faultTestFunc();
    ret = true;
  }

  if (args->argc == 2 && args->isStr(0, "test") && args->isStr(1, "panic"))
  {
    cliPrintf("panic()...\n");
    delay(100);
    panic("CliTest %d", 42);
    ret = true;
  }

  if (ret == false)
  {
    cliPrintf("fault info\n");
    cliPrintf("fault clear\n");
    cliPrintf("fault test udf\n");
    cliPrintf("fault test panic\n");
  }
}
#endif

#endif
