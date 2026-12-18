#ifndef ASSET_H_
#define ASSET_H_

#ifdef __cplusplus
extern "C" {
#endif

#include "ap_def.h"


/*
 * asset — 플래시 자산 영역 (40, 2026-12-18)
 *
 * 글꼴처럼 크고 거의 바뀌지 않는 것을 펌웨어와 따로 플래시 고정 자리 (MONO42_FLASH_ASSET_OFS) 에 둔다.
 * tools/mkasset.py 가 만들고 (build/asset.uf2), 기기의 crc 와 다를 때만 굽는다 (tools/asset_sync.py).
 * XIP 로 바로 읽는다 (복사 없음).
 *
 *   머리 48 B : magic "M42A" · fmt · count · size (머리 포함 전체) · crc (머리 뒤 전부의 CRC32) · ver · tag[24]
 *   표 count × 32 B : name[24] · ofs (영역 처음부터) · len
 *   데이터 : 4 B 정렬
 */

#define ASSET_FMT         1
#define ASSET_NAME_MAX    24

typedef struct
{
  uint32_t magic;
  uint32_t fmt;
  uint32_t count;
  uint32_t size;
  uint32_t crc;
  uint32_t ver;                                // YYMMDDhhmm 를 줄인 값 (mkasset.py)
  char     tag[24];                            // 사람이 읽는 판 이름
} asset_head_t;

typedef struct
{
  char     name[ASSET_NAME_MAX];
  uint32_t ofs;
  uint32_t len;
} asset_entry_t;


bool                assetIsValid(void);                              // 머리 · 표가 맞다 (CRC 는 assetCheck)
const uint8_t      *assetFind(const char *name, uint32_t *p_len);   // 없으면 NULL
const asset_head_t *assetGetHead(void);                             // 맞지 않으면 NULL
bool                assetCheck(uint32_t *p_crc);                    // 전체 CRC 를 다시 센다 (약 50 ms)


#ifdef __cplusplus
}
#endif

#endif
