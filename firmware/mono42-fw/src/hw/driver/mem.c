/*
 * mem.c — 공용 mem.h 구현: PSRAM 범용 힙 (30)
 *
 * 다른 프로젝트의 mem.c (연결 리스트) 대신 TLSF (lib/tlsf) 로 짰다. 헤더는 공용 그대로.
 *   memInit()   psramInit() 이 PSRAM 의 빈 곳 (정적 변수 뒤 전부) 으로 부른다.
 *   쓰는 곳     큰 버퍼 — 스프라이트 · 소리 · 파일 캐시 · GB ROM, 그리고 mpool 의 PSRAM 몫.
 *
 * TLSF 관리 구조 (약 3 KB) 는 SRAM 에 둔다 (malloc). 할당마다 보는 표라 PSRAM 에 두면 느리다.
 *
 * ★ 잠금은 FreeRTOS 뮤텍스다 (두 코어 · 여러 스레드). 인터럽트에서 부르면 안 된다.
 *   spin lock 이 아닌 까닭: memRealloc 은 큰 블록을 복사할 수 있어 (1 MB ≈ 30 ms) 인터럽트를
 *   그동안 막을 수 없다.
 */
#include "mem.h"


#ifdef _USE_HW_MEM
#include "cli.h"
#include "tlsf.h"
#include "rtos/rtos.h"
#include <stdlib.h>
#include <string.h>


#if CLI_USE(HW_MEM)
static void cliCmd(cli_args_t *args);
#endif

static tlsf_t            tlsf      = NULL;
static SemaphoreHandle_t mutex     = NULL;
static uint32_t          heap_addr = 0;
static uint32_t          heap_len  = 0;
static uint32_t          heap_peak = 0;
static uint32_t          fail_cnt  = 0;


static void memLock(void)
{
  if (mutex != NULL && rtosIsRunning()) xSemaphoreTake(mutex, portMAX_DELAY);
}

static void memUnlock(void)
{
  if (mutex != NULL && rtosIsRunning()) xSemaphoreGive(mutex);
}

static void memUpdatePeak(void *ptr)
{
  if (ptr == NULL)
  {
    fail_cnt++;
    return;
  }
  uint32_t used = tlsf_used_size(tlsf);
  if (used > heap_peak) heap_peak = used;
}




void memInit(uint32_t addr, uint32_t length)
{
  void *p_ctrl;

  if (tlsf != NULL || length < 64 * 1024)
  {
    logPrintf("[E_] memInit() 0x%08X %d B\n", (int)addr, (int)length);
    return;
  }

  p_ctrl = malloc(tlsf_size());
  if (p_ctrl == NULL)
  {
    logPrintf("[E_] memInit() no ctrl\n");
    return;
  }

  mutex     = xSemaphoreCreateMutex();
  tlsf      = tlsf_create(p_ctrl);
  heap_addr = addr;
  heap_len  = length;
  tlsf_add_pool(tlsf, (void *)addr, length);

  logPrintf("[OK] memInit()\n");
  logPrintf("     0x%08X ~ 0x%08X, %d KB (TLSF)\n", (int)addr, (int)(addr + length), (int)(length / 1024));

#if CLI_USE(HW_MEM)
  cliAdd("mem", cliCmd);
#endif
}

void *memMalloc(uint32_t size)
{
  void *ret;

  if (tlsf == NULL) return NULL;
  memLock();
  ret = tlsf_malloc(tlsf, size);
  memUpdatePeak(ret);
  memUnlock();
  return ret;
}

void memFree(void *ptr)
{
  if (tlsf == NULL || ptr == NULL) return;
  memLock();
  tlsf_free(tlsf, ptr);
  memUnlock();
}

void *memCalloc(size_t nmemb, size_t size)
{
  size_t total = nmemb * size;
  void  *ret;

  if (size != 0 && total / size != nmemb) return NULL;   // 넘침
  ret = memMalloc(total);
  if (ret != NULL) memset(ret, 0, total);
  return ret;
}

void *memRealloc(void *ptr, size_t size)
{
  void *ret;

  if (tlsf == NULL) return NULL;
  memLock();
  ret = tlsf_realloc(tlsf, ptr, size);
  if (size != 0) memUpdatePeak(ret);
  memUnlock();
  return ret;
}




#if CLI_USE(HW_MEM)
void cliCmd(cli_args_t *args)
{
  bool ret = false;


  if (args->argc == 1 && args->isStr(0, "info"))
  {
    uint32_t used;
    int      check;

    memLock();
    used  = tlsf ? tlsf_used_size(tlsf) : 0;
    check = tlsf ? tlsf_check(tlsf) : -1;
    memUnlock();

    cliPrintf("heap       : 0x%08X ~ 0x%08X (%d KB, TLSF)\n", (int)heap_addr, (int)(heap_addr + heap_len), (int)(heap_len / 1024));
    cliPrintf("used       : %d B, peak %d B\n", (int)used, (int)heap_peak);
    cliPrintf("fail       : %d\n", (int)fail_cnt);
    cliPrintf("check      : %s\n", check == 0 ? "OK" : "FAIL");
    ret = true;
  }

  // 크기가 제각각인 블록을 받고 돌려주며 내용이 깨지지 않는지
  if (args->argc >= 1 && args->isStr(0, "test"))
  {
    #define MEM_TEST_SLOT  256
    uint32_t  loops = (args->argc >= 2) ? args->getData(1) : 5000;
    void    **slot  = calloc(MEM_TEST_SLOT, sizeof(void *));
    uint32_t *len   = calloc(MEM_TEST_SLOT, sizeof(uint32_t));
    uint32_t  x = millis() | 1, err = 0, fail = 0, t;
    uint32_t  used0 = tlsf_used_size(tlsf);      // 다른 곳이 쓰고 있는 양 — 끝나면 이 값으로 돌아와야 한다

    if (slot == NULL || len == NULL)
    {
      free(slot); free(len);
      cliPrintf("no sram\n");
      return;
    }

    t = millis();
    for (uint32_t i = 0; i < loops; i++)
    {
      x ^= x << 13; x ^= x >> 17; x ^= x << 5;
      uint32_t s = x % MEM_TEST_SLOT;

      if (slot[s] != NULL)
      {
        uint8_t *p = slot[s];
        for (uint32_t k = 0; k < len[s]; k++)
        {
          if (p[k] != (uint8_t)(s + k)) { err++; break; }
        }
        memFree(p);
        slot[s] = NULL;
      }
      else
      {
        len[s]  = (x >> 8) % ((x & 0x100) ? 32768 : 256) + 1;   // 작은 것 · 큰 것 섞음
        slot[s] = memMalloc(len[s]);
        if (slot[s] == NULL) { fail++; continue; }
        uint8_t *p = slot[s];
        for (uint32_t k = 0; k < len[s]; k++) p[k] = (uint8_t)(s + k);
      }
    }
    for (int s = 0; s < MEM_TEST_SLOT; s++) memFree(slot[s]);
    t = millis() - t;
    free(slot); free(len);

    cliPrintf("mem test   : %d loops, %d ms, err %d, fail %d, used %d -> %d B -> %s\n",
              (int)loops, (int)t, (int)err, (int)fail, (int)used0, (int)tlsf_used_size(tlsf),
              (err == 0 && tlsf_used_size(tlsf) == used0 && tlsf_check(tlsf) == 0) ? "OK" : "FAIL");
    ret = true;
  }

  if (ret == false)
  {
    cliPrintf("mem info\n");
    cliPrintf("mem test [loops]\n");
  }
}
#endif

#endif
