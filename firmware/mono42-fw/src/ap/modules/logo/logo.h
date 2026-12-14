#ifndef LOGO_H_
#define LOGO_H_

#ifdef __cplusplus
extern "C" {
#endif

#include "ap_def.h"


// 부팅 로고 (31). logo_img.c 는 tools/logo/gif2logo.py 가 만든다.
typedef struct
{
  uint16_t       width;         // 8 의 배수
  uint16_t       height;
  uint16_t       frames;
  uint16_t       delay_ms;      // 프레임 간격
  uint8_t        bg;            // 바탕 바이트 (0x00 흰색, 0xFF 검정)
  uint32_t       size;
  const uint8_t *p_data;        // 프레임 XOR 차이, 토큰 압축 (gif2logo.py)
} logo_img_t;

extern const logo_img_t logo_img;

bool logoPlay(void);
bool logoIsPlaying(void);


#ifdef __cplusplus
}
#endif

#endif
