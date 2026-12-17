#ifndef M42_CONFIG_H_
#define M42_CONFIG_H_

/*
 * m42_config.h — 기기 (MONO42) 용 런타임 설정 (50)
 *
 * runtime/include/m42.h 가 __has_include 로 부른다. 여기 없는 것은 런타임 기본값 (시뮬레이터와 같음).
 *
 *   명령 수 세기 끔  : hook 이 Lua 를 2 배 느리게 한다 (studio 12). 대신 타이머가 m42_vm_interrupt()
 *   Lua 힙          : 두 단계 풀 mpool (SRAM 몫 먼저 → PSRAM, 30). 지금 쓰는 풀은 m42PoolGet() 이 준다
 *   스프라이트 공간  : PSRAM (m42.cmake 의 M42_SPR_PSRAM, 기본 ON). 그리기 시간이 SRAM 과 같다 (50)
 */
#include <stddef.h>


#define M42_COUNT_INSTR   0

void *m42PoolRealloc(void *ptr, size_t size);
void  m42PoolFree(void *ptr);
#define M42_REALLOC(p, n) m42PoolRealloc(p, n)
#define M42_FREE(p)       m42PoolFree(p)

#ifdef M42_SPR_PSRAM
#define M42_SPR_POOL_ATTR __attribute__((section(".psram_bss"), aligned(32)))
#endif

#endif
