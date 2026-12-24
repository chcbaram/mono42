#ifndef ICON_H_
#define ICON_H_

#include "ui/gfx/gfx.h"

// 런처 상단 바 · 설정 창이 같이 쓰는 그림. scale 배로 그린다
#define ICON_SPEAKER_W    12                      // 높이 11
#define ICON_ANTENNA_W    21                      // 높이 13

void iconSpeaker(uint8_t *fb, int x, int y, int scale, gfx_color_t c, int vol);        // 물결 0 ~ 2 개, vol 0 이면 x
void iconAntenna(uint8_t *fb, int x, int y, int scale, gfx_color_t c, int bars);       // 삼각 안테나 + 막대 4 칸 (0 = 바닥 점만)

#endif
