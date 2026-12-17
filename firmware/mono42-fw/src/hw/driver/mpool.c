/*
 * mpool.c — 두 단계 메모리 풀: SRAM 먼저 → PSRAM (30)
 *
 * TLSF (lib/tlsf) 인스턴스 두 개. 관리 구조는 둘 다 SRAM (할당마다 보는 표).
 *   받기    : SRAM 몫 → 안 되면 PSRAM 몫 (spill)
 *   돌려주기: 주소로 어느 몫인지 가린다
 *   늘리기  : 그 몫 안에서 (TLSF 가 제자리 · 옮기기 판단) → SRAM 이 모자라면 PSRAM 으로 옮긴다 (move).
 *             PSRAM 블록을 SRAM 으로 되돌리지는 않는다.
 *
 * `mpool bench` — Lua 와 비슷한 할당 패턴을 SRAM 만 · PSRAM 만 · 섞음으로 돌려 잰다 (docs/30-psram.md).
 */
#include "mpool.h"


#ifdef _USE_HW_MPOOL
#include "cli.h"
#include "mem.h"
#include "tlsf.h"
#include <stdlib.h>
#include <string.h>


#if CLI_USE(HW_MPOOL)
static void cliCmd(cli_args_t *args);
#endif


static inline bool inSram(mpool_t *p, void *ptr)
{
  return (uint32_t)ptr - p->sram_addr < p->sram_size;
}

static inline void updatePeak(mpool_t *p)
{
  uint32_t s  = p->sram  ? tlsf_used_size(p->sram)  : 0;
  uint32_t ps = p->psram ? tlsf_used_size(p->psram) : 0;

  if (s  > p->sram_peak)       p->sram_peak  = s;
  if (ps > p->psram_peak)      p->psram_peak = ps;
  if (s + ps > p->total_peak)  p->total_peak = s + ps;
}




bool mpoolInit(void)
{
#if CLI_USE(HW_MPOOL)
  cliAdd("mpool", cliCmd);
#endif
  return true;
}

uint32_t mpoolSramBufSize(uint32_t sram_size)
{
  return tlsf_size() + sram_size;
}

bool mpoolCreate(mpool_t *p, uint32_t sram_size, uint32_t psram_size)
{
  void *buf = NULL;

  if (sram_size > 0 && (buf = malloc(mpoolSramBufSize(sram_size))) == NULL)
  {
    memset(p, 0, sizeof(mpool_t));
    return false;
  }
  if (!mpoolCreateWith(p, buf, sram_size, psram_size))
  {
    free(buf);
    return false;
  }
  p->is_sram_ext = false;
  return true;
}

bool mpoolCreateWith(mpool_t *p, void *sram_buf, uint32_t sram_size, uint32_t psram_size)
{
  memset(p, 0, sizeof(mpool_t));
  p->is_sram_ext = true;                      // 실패해 mpoolDestroy 할 때도 남의 버퍼는 돌려주지 않는다

  if (sram_size > 0)
  {
    p->p_sram_buf = sram_buf;
    if (p->p_sram_buf == NULL) goto fail;
    p->sram      = tlsf_create(p->p_sram_buf);
    p->sram_addr = (uint32_t)p->p_sram_buf + tlsf_size();
    p->sram_size = sram_size;
    tlsf_add_pool(p->sram, (void *)p->sram_addr, sram_size);
  }

  if (psram_size > 0)
  {
    p->p_psram_ctrl = malloc(tlsf_size());
    p->p_psram_buf  = memMalloc(psram_size);
    if (p->p_psram_ctrl == NULL || p->p_psram_buf == NULL) goto fail;
    p->psram      = tlsf_create(p->p_psram_ctrl);
    p->psram_addr = (uint32_t)p->p_psram_buf;
    p->psram_size = psram_size;
    tlsf_add_pool(p->psram, p->p_psram_buf, psram_size);
  }
  return true;

fail:
  mpoolDestroy(p);
  return false;
}

void mpoolDestroy(mpool_t *p)
{
  if (!p->is_sram_ext)
    free(p->p_sram_buf);
  free(p->p_psram_ctrl);
  memFree(p->p_psram_buf);
  memset(p, 0, sizeof(mpool_t));
}

void *mpoolMalloc(mpool_t *p, size_t size)
{
  void *ret = NULL;

  if (p->sram != NULL)
  {
    ret = tlsf_malloc(p->sram, size);
  }
  if (ret == NULL && p->psram != NULL)
  {
    ret = tlsf_malloc(p->psram, size);
    if (ret != NULL && p->sram != NULL) p->spill_cnt++;
  }

  if (ret != NULL) { p->alloc_cnt++; updatePeak(p); }
  else             { p->fail_cnt++; }
  return ret;
}

void mpoolFree(mpool_t *p, void *ptr)
{
  if (ptr == NULL) return;
  if (inSram(p, ptr)) tlsf_free(p->sram, ptr);
  else                tlsf_free(p->psram, ptr);
}

void *mpoolRealloc(mpool_t *p, void *ptr, size_t size)
{
  void *ret;

  if (ptr == NULL) return mpoolMalloc(p, size);
  if (size == 0)
  {
    mpoolFree(p, ptr);
    return NULL;
  }

  if (!inSram(p, ptr))
  {
    ret = tlsf_realloc(p->psram, ptr, size);
  }
  else
  {
    // SRAM 안에서 되면 그대로. TLSF 는 실패하면 원래 블록을 건드리지 않는다.
    ret = tlsf_realloc(p->sram, ptr, size);
    if (ret == NULL && p->psram != NULL)
    {
      size_t old = tlsf_block_size(ptr);

      ret = tlsf_malloc(p->psram, size);
      if (ret != NULL)
      {
        memcpy(ret, ptr, old < size ? old : size);
        tlsf_free(p->sram, ptr);
        p->move_cnt++;
      }
    }
  }

  if (ret != NULL) { p->alloc_cnt++; updatePeak(p); }
  else             { p->fail_cnt++; }
  return ret;
}

uint32_t mpoolGetSramUsed(mpool_t *p)
{
  return p->sram ? tlsf_used_size(p->sram) : 0;
}

uint32_t mpoolGetPsramUsed(mpool_t *p)
{
  return p->psram ? tlsf_used_size(p->psram) : 0;
}




#if CLI_USE(HW_MPOOL)

#define BENCH_SLOT    2048

typedef struct
{
  void     **slot;
  uint16_t  *len;
  uint32_t   err;
} bench_t;

static inline uint32_t rnd(uint32_t *x)
{
  *x ^= *x << 13; *x ^= *x >> 17; *x ^= *x << 5;
  return *x;
}

// Lua 비슷한 크기: 70 % 16 ~ 48 B (표 노드 · 짧은 문자열), 25 % ~ 256 B, 5 % ~ 2 KB
static inline uint32_t benchSize(uint32_t r)
{
  uint32_t k = r % 100;

  if (k < 70) return 16 + (r >> 8) % 33;
  if (k < 95) return 49 + (r >> 8) % 208;
  return 257 + (r >> 8) % 1792;
}

static void benchFill(uint8_t *ptr, uint32_t len, uint32_t s)
{
  for (uint32_t k = 0; k < len; k++) ptr[k] = (uint8_t)(s + k);
}

static bool benchCheck(uint8_t *ptr, uint32_t len, uint32_t s)
{
  for (uint32_t k = 0; k < len; k++)
  {
    if (ptr[k] != (uint8_t)(s + k)) return false;
  }
  return true;
}

// 한 번 = 칸 하나를 받거나 · 돌려주거나 · 늘리고 (10 %), 살아 있는 블록 4 개를 흩어 읽는다
static uint32_t benchRun(mpool_t *p, bench_t *b, uint32_t loops)
{
  uint32_t x = 0x12345678;
  uint32_t sum = 0;

  memset(b->slot, 0, BENCH_SLOT * sizeof(void *));
  b->err = 0;

  for (uint32_t i = 0; i < loops; i++)
  {
    uint32_t r = rnd(&x);
    uint32_t s = r % BENCH_SLOT;
    uint8_t *ptr = b->slot[s];

    if (ptr == NULL)
    {
      uint32_t len = benchSize(rnd(&x));
      ptr = mpoolMalloc(p, len);
      if (ptr != NULL)
      {
        benchFill(ptr, len, s);
        b->slot[s] = ptr;
        b->len[s]  = len;
      }
    }
    else if ((r >> 24) < 26)                // 약 10 % — 표가 커지듯 늘린다
    {
      uint32_t len = b->len[s] + benchSize(rnd(&x));
      if (len > 4096) len = 4096;
      uint8_t *q = mpoolRealloc(p, ptr, len);
      if (q != NULL)
      {
        if (!benchCheck(q, b->len[s], s)) b->err++;
        benchFill(q, len, s);
        b->slot[s] = q;
        b->len[s]  = len;
      }
    }
    else
    {
      if (!benchCheck(ptr, b->len[s], s)) b->err++;
      mpoolFree(p, ptr);
      b->slot[s] = NULL;
    }

    // 흩어진 읽기 (포인터를 따라가는 Lua 처럼)
    for (int k = 0; k < 4; k++)
    {
      uint8_t *q = b->slot[rnd(&x) % BENCH_SLOT];
      if (q != NULL) sum += q[0] + q[8];
    }
  }

  for (int s = 0; s < BENCH_SLOT; s++)
  {
    if (b->slot[s] != NULL)
    {
      if (!benchCheck(b->slot[s], b->len[s], s)) b->err++;
      mpoolFree(p, b->slot[s]);
    }
  }
  return sum;
}

static void benchOne(bench_t *b, const char *p_name, uint32_t sram_kb, uint32_t psram_kb, uint32_t loops)
{
  mpool_t  pool;
  uint32_t t;

  if (!mpoolCreate(&pool, sram_kb * 1024, psram_kb * 1024))
  {
    cliPrintf("%-6s : create fail (sram %d KB, psram %d KB)\n", p_name, (int)sram_kb, (int)psram_kb);
    return;
  }

  t = micros();
  benchRun(&pool, b, loops);
  t = micros() - t;

  cliPrintf("%-6s : %5d ms, %4d ns/op | peak sram %3d KB psram %4d KB | spill %d move %d fail %d | err %d, left %d B\n",
            p_name, (int)(t / 1000), (int)((uint64_t)t * 1000 / loops),
            (int)(pool.sram_peak / 1024), (int)(pool.psram_peak / 1024),
            (int)pool.spill_cnt, (int)pool.move_cnt, (int)pool.fail_cnt,
            (int)b->err, (int)(mpoolGetSramUsed(&pool) + mpoolGetPsramUsed(&pool)));
  mpoolDestroy(&pool);
}

void cliCmd(cli_args_t *args)
{
  bool ret = false;


  if (args->argc >= 1 && args->isStr(0, "bench"))
  {
    uint32_t loops = (args->argc >= 2) ? args->getData(1) : 200000;
    bench_t  b;

    b.slot = malloc(BENCH_SLOT * sizeof(void *));
    b.len  = malloc(BENCH_SLOT * sizeof(uint16_t));
    if (b.slot == NULL || b.len == NULL)
    {
      free(b.slot); free(b.len);
      cliPrintf("no sram\n");
      return;
    }

    cliPrintf("mpool bench : %d loops, %d slots, sys %d MHz\n", (int)loops, BENCH_SLOT,
              (int)(clock_get_hz(clk_sys) / 1000000));
    benchOne(&b, "sram",  HW_MPOOL_BENCH_SRAM_KB, 0,    loops);
    benchOne(&b, "psram", 0,                      2048, loops);
    benchOne(&b, "mixed", 64,                     2048, loops);

    free(b.slot);
    free(b.len);
    ret = true;
  }

  if (ret == false)
  {
    cliPrintf("mpool bench [loops]\n");
  }
}
#endif

#endif
