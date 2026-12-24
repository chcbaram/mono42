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
#define M42_STRIP_LOCALS  1                   // 불러온 Lua 의 지역 변수 · 업밸류 이름을 버린다 (studio 8469bbf, 55). 오류의 파일:줄은 남는다

void *m42PoolRealloc(void *ptr, size_t size);
void  m42PoolFree(void *ptr);
#define M42_REALLOC(p, n) m42PoolRealloc(p, n)
#define M42_FREE(p)       m42PoolFree(p)

#ifdef M42_SPR_PSRAM
#define M42_SPR_POOL_ATTR __attribute__((section(".psram_bss"), aligned(32)))
#endif

// 런타임 정적 버퍼 (studio 280cd9d 훅, 55). 차가운 것을 PSRAM 에 두면 그만큼 Lua 힙 SRAM 몫이 는다.
// fog 표는 점마다 읽어 SRAM 에 둔다 (M42_FOG_ATTR 비움)
#ifdef M42_COLD_PSRAM
#define M42_LOG_ATTR         __attribute__((section(".psram_bss")))   // log() 때만
#define M42_SPR_TABLE_ATTR   __attribute__((section(".psram_bss")))   // spr 번호 · 이름 표
#endif
#define M42_NET_ATTR         __attribute__((section(".psram_bss")))   // 2인용 버퍼 4.2 KB — 프레임에 몇 바이트만 만진다 (68)
#ifdef M42_SAVE_PSRAM
#define M42_SCREEN_SAVE_ATTR __attribute__((section(".psram_bss")))   // screen_save · load (프레임마다 memcpy)
#endif

#endif
