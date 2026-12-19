#ifndef FACTORY_H_
#define FACTORY_H_

/*
 * factory — 기기 공장 설정 (66). 플래시 맨 끝 4 KB (MONO42_FLASH_FACTORY_OFS)
 *
 * 이미지는 모델과 상관없이 하나다. 생산 · 처음 굽기 때 도구가 모델 · 판 · 일련번호를 여기에 한 번 써 두고,
 * 펌웨어는 부팅 때 읽어 모델을 안다. 앱 · 부트로더 · 자산 · 게임 업데이트와 설정 초기화 (lfs) 는 이 자리를 지우지 않는다.
 * 기록이 없거나 깨졌으면 보드 헤더의 값 (MONO42_MODEL_ID · MONO42_HW_REV) 을 쓴다.
 *
 * 형식은 뒤에 더하기만 한다 (size 가 늘어난다). 칩 전체를 지우면 (BOOTSEL picotool erase) 같이 지워진다.
 */
#include "hw_def.h"


#ifdef _USE_HW_FACTORY

#define FACTORY_MAGIC       0x4632344DU       // "M42F"
#define FACTORY_VER         1
#define FACTORY_SERIAL_MAX  24

typedef struct __attribute__((packed))
{
  uint32_t magic;                             // FACTORY_MAGIC
  uint16_t ver;                               // FACTORY_VER
  uint16_t size;                              // sizeof(factory_t) — crc 는 앞 size - 4 B
  uint16_t model_id;                          // 0 이면 쓰지 않는다
  uint8_t  hw_rev;
  uint8_t  rsv0;
  char     serial[FACTORY_SERIAL_MAX];        // 생산 일련번호 (칩 uid 와 따로). 없으면 ""
  uint32_t made_epoch;                        // 쓴 시각 (UTC), 모르면 0
  uint32_t write_cnt;                         // 몇 번째 기록인가
  uint8_t  rsv[64];                           // 뒤에 더할 자리 (보정값 등)
  uint32_t crc;                               // zlib crc32
} factory_t;                                  // 112 B


bool            factoryInit(void);
bool            factoryIsValid(void);           // 기록이 있고 crc 가 맞다
const factory_t *factoryGet(void);              // 유효하면 기록, 아니면 NULL
uint16_t        factoryGetModelId(void);        // 기록 → 없으면 보드 헤더 값
uint8_t         factoryGetHwRev(void);
bool            factoryWrite(uint16_t model_id, uint8_t hw_rev, const char *serial, uint32_t epoch);
bool            factoryClear(void);             // 기록을 지운다 (보드 헤더 값으로 돌아감)

#endif

#endif
