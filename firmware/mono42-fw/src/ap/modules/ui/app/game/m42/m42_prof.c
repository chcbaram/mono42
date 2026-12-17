/*
 * m42_prof — 코어 1 표본 프로파일러 (55)
 *
 * 타이머 1 알람이 코어 1 에 일정 간격 (기본 10 kHz) 인터럽트를 걸고, 그때 멈춘 자리 (스택에 쌓인 PC) 를 PSRAM 에 적는다.
 * 기기에는 심볼이 없어 PC 를 모아 내보내고, PC 의 tools/prof.py 가 elf 로 함수 이름을 붙여 더한다.
 *
 *   PC 의 비트 0 (Thumb 라 늘 0) 에 "m42_vm_frame 안" 을 적는다 — 프레임 밖 (TE 기다림 · 표지 · 쉼) 과 나눈다
 *   인터럽트는 켠 코어에만 걸린다 → 게임 스레드가 m42Frame 에서 m42ProfPoll() 로 켜고 끈다
 *   타이머 1 은 아무도 쓰지 않는다 (SDK 알람 · m42_alarm 은 타이머 0)
 */
#include "m42_host.h"
#include "hardware/timer.h"
#include "hardware/irq.h"
#include "hardware/sync.h"
#include <stdlib.h>


#define PROF_ALARM      0
#define PROF_IRQ        TIMER1_IRQ_0
#define PROF_MAX_DEF    200000                // 10 kHz 에서 20 초, PSRAM 800 KB

volatile bool     m42_prof_in_frame = false;

static uint32_t  *p_buf     = NULL;
static uint32_t   buf_max   = 0;
static volatile uint32_t cnt     = 0;
static volatile uint32_t lost    = 0;         // 버퍼가 차서 버린 표본
static uint32_t   period_us = 100;
static volatile bool want_on = false;         // CLI 가 바라는 상태
static volatile bool is_on   = false;         // 코어 1 에서 켜져 있다
static bool       is_claimed = false;
static uint32_t   start_ms, stop_ms;


void m42ProfSample(uint32_t *frame)
{
  timer1_hw->intr = 1u << PROF_ALARM;
  if (!want_on)                                  // 끄기는 인터럽트가 직접 (프레임이 더 돌지 않아도 꺼진다)
  {
    timer1_hw->inte &= ~(1u << PROF_ALARM);
    irq_set_enabled(PROF_IRQ, false);
    stop_ms = to_ms_since_boot(get_absolute_time());
    is_on   = false;
    return;
  }
  timer1_hw->alarm[PROF_ALARM] = timer1_hw->timerawl + period_us;

  uint32_t pc = frame[6] & ~1u;                // 예외 스택 틀: r0 r1 r2 r3 r12 lr pc xpsr
  if (m42_prof_in_frame)
    pc |= 1u;
  if (cnt < buf_max)
    p_buf[cnt++] = pc;
  else
    lost++;
}

// 들어올 때 쓰던 스택 (스레드 = PSP, 다른 인터럽트 안 = MSP) 의 틀을 넘긴다. naked 라 그 사이 아무것도 쌓지 않는다
static void __attribute__((naked)) profIsr(void)
{
  __asm volatile(
    "tst   lr, #4      \n"
    "ite   eq          \n"
    "mrseq r0, msp     \n"
    "mrsne r0, psp     \n"
    "b     m42ProfSample\n");
}

// 게임 스레드 (코어 1) 가 프레임마다 부른다. 켜기만 한다 (끄기는 인터럽트가)
void m42ProfPoll(void)
{
  if (!want_on || is_on || get_core_num() != M42_CORE)
    return;
  {
    if (!is_claimed)
    {
      timer_hardware_alarm_claim(timer1_hw, PROF_ALARM);
      irq_set_exclusive_handler(PROF_IRQ, profIsr);
      is_claimed = true;
    }
    irq_set_priority(PROF_IRQ, 0x40);          // FreeRTOS 임계 구역 (BASEPRI) 안도 보려면 더 높여야 하지만 그건 보지 않는다
    timer1_hw->inte |= 1u << PROF_ALARM;
    irq_set_enabled(PROF_IRQ, true);
    timer1_hw->alarm[PROF_ALARM] = timer1_hw->timerawl + period_us;
    is_on = true;
  }
}

static int cmpU32(const void *a, const void *b)
{
  uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
  return x < y ? -1 : x > y;
}

bool m42ProfCli(cli_args_t *args)
{
  if (args->argc < 1 || !args->isStr(0, "prof"))
    return false;

  if (args->argc >= 2 && args->isStr(1, "start"))
  {
    uint32_t hz = args->argc >= 3 ? constrain(args->getData(2), 100, 50000) : 10000;

    if (want_on || is_on)
    {
      cliPrintf("prof: running\n");
      return true;
    }
    if (p_buf == NULL)
    {
      p_buf = memMalloc(PROF_MAX_DEF * sizeof(uint32_t));
      if (p_buf == NULL)
      {
        cliPrintf("prof: no memory\n");
        return true;
      }
      buf_max = PROF_MAX_DEF;
    }
    period_us = 1000000 / hz;
    cnt       = 0;
    lost      = 0;
    start_ms  = millis();
    want_on   = true;
    cliPrintf("prof: start %d Hz, max %d samples (needs a game frame on core %d)\n", (int)hz, (int)buf_max, M42_CORE);
    return true;
  }
  if (args->argc >= 2 && args->isStr(1, "stop"))
  {
    want_on = false;
    for (int t = 0; t < 200 && is_on; t++)
      delay(5);
    cliPrintf("prof: %s, %d samples, lost %d, %d ms\n", is_on ? "stop pending (no frame)" : "stopped",
              (int)cnt, (int)lost, (int)((is_on ? millis() : stop_ms) - start_ms));
    return true;
  }
  if (args->argc >= 2 && args->isStr(1, "dump"))
  {
    uint32_t n = cnt, in = 0;

    if (is_on || p_buf == NULL)
    {
      cliPrintf("prof: stop first\n");
      return true;
    }
    qsort(p_buf, n, sizeof(uint32_t), cmpU32);
    for (uint32_t k = 0; k < n; k++)
      in += p_buf[k] & 1u;
    cliPrintf("prof samples %d in_frame %d period_us %d\n", (int)n, (int)in, (int)period_us);
    for (uint32_t k = 0; k < n;)
    {
      uint32_t j = k;
      while (j < n && p_buf[j] == p_buf[k]) j++;
      cliPrintf("%08X %d\n", (unsigned)p_buf[k], (int)(j - k));
      k = j;
    }
    cliPrintf("prof end\n");
    return true;
  }
  cliPrintf("prof: %s, %d samples, lost %d\n", is_on ? "on" : "off", (int)cnt, (int)lost);
  return true;
}

void m42ProfHelp(void)
{
  cliPrintf("m42 prof start [hz]|stop|dump : core %d PC sampler (tools/prof.py)\n", M42_CORE);
}
