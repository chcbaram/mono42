#ifndef MPOOL_H_
#define MPOOL_H_

#ifdef __cplusplus
extern "C" {
#endif

#include "hw_def.h"


#ifdef _USE_HW_MPOOL

// 두 단계 메모리 풀 (30). 이 보드 전용 — 공용 헤더가 아니다.
//
//   SRAM 몫에서 먼저 받고, 모자라면 PSRAM 몫에서 받는다. 블록이 어느 몫 것인지는 주소로 가린다.
//   PSRAM 은 캐시를 놓치면 SRAM 보다 10 ~ 14 배 느리다 (docs/30-psram.md) — 작은 게임은 SRAM 안에서,
//   큰 게임도 돈다. 50 의 Lua 할당기 (M42_REALLOC) 가 쓴다.
//
//   SRAM 몫은 malloc, PSRAM 몫은 memMalloc 으로 만들 때 받고 지울 때 돌려준다 — 게임이 끝나면 통째로.
//   크기 0 이면 그 단계가 없다.
//
//   ★ 잠금이 없다. 풀 하나는 스레드 하나만 쓴다 (Lua 는 한 스레드).
//
typedef struct
{
  void     *sram;               // tlsf_t (NULL = 없음)
  void     *psram;
  void     *p_sram_buf;         // 관리 구조 + 풀 (malloc)
  void     *p_psram_ctrl;       // PSRAM 몫의 관리 구조는 SRAM 에 (malloc)
  void     *p_psram_buf;        // 풀 (memMalloc)
  bool      is_sram_ext;        // SRAM 몫을 부른 쪽이 준 버퍼로 만들었다 (지울 때 돌려주지 않는다)
  uint32_t  sram_addr,  sram_size;
  uint32_t  psram_addr, psram_size;

  uint32_t  sram_peak;          // 몫마다 최고 사용량
  uint32_t  psram_peak;
  uint32_t  total_peak;
  uint32_t  alloc_cnt;          // 받은 횟수 (realloc 으로 새로 받은 것 포함)
  uint32_t  spill_cnt;          // SRAM 이 모자라 PSRAM 에서 받은 횟수
  uint32_t  move_cnt;           // realloc 이 SRAM → PSRAM 으로 옮긴 횟수
  uint32_t  fail_cnt;
} mpool_t;

bool     mpoolInit(void);
bool     mpoolCreate(mpool_t *p, uint32_t sram_size, uint32_t psram_size);
// SRAM 몫을 부른 쪽의 버퍼 (관리 구조 포함, 길이 = mpoolSramBufSize(sram_size)) 로. 게임처럼 되풀이해 만들 때
// SRAM 이 쪼개져 큰 덩어리를 못 받는 일을 막는다 (50)
bool     mpoolCreateWith(mpool_t *p, void *sram_buf, uint32_t sram_size, uint32_t psram_size);
uint32_t mpoolSramBufSize(uint32_t sram_size);
void     mpoolDestroy(mpool_t *p);
void    *mpoolMalloc(mpool_t *p, size_t size);
void     mpoolFree(mpool_t *p, void *ptr);
void    *mpoolRealloc(mpool_t *p, void *ptr, size_t size);   // lua_Alloc 과 같은 뜻: ptr NULL = 받기, size 0 = 돌려주기
uint32_t mpoolGetSramUsed(mpool_t *p);
uint32_t mpoolGetPsramUsed(mpool_t *p);

#endif

#ifdef __cplusplus
}
#endif

#endif
