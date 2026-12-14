#ifndef FT3269_H_
#define FT3269_H_

#ifdef __cplusplus
extern "C" {
#endif

#include "hw_def.h"


#ifdef _USE_HW_TOUCH

// FocalTech FT3269 정전식 터치 (LCD YDP420HT004-V3 에 붙어 있다). 이 보드 전용.
// 좌표는 패널 방향 그대로 (가로 300 x 세로 400). 화면 방향으로 돌리는 것은 touch.c.

#define FT3269_MAX_POINT    5
#define FT3269_WIDTH        300
#define FT3269_HEIGHT       400

typedef struct
{
  uint8_t  event;               // 0 누름, 1 뗌, 2 접촉 중
  uint8_t  id;
  uint16_t x;
  uint16_t y;
} ft3269_point_t;

typedef struct
{
  uint8_t        count;
  ft3269_point_t point[FT3269_MAX_POINT];
} ft3269_info_t;


bool    ft3269Init(void);
bool    ft3269IsInit(void);
bool    ft3269GetInfo(ft3269_info_t *p_info);
uint8_t ft3269GetChipId(void);
uint32_t ft3269GetSkipCount(void);
bool    ft3269ReadReg(uint8_t reg, uint8_t *p_data, uint32_t length);

#endif

#ifdef __cplusplus
}
#endif

#endif
