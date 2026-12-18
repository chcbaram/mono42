#ifndef GFX_H_
#define GFX_H_

#ifdef __cplusplus
extern "C" {
#endif

#include "ap_def.h"


/*
 * gfx — 보드 전용 1비트 그리기 (52)
 *
 * 화면 버퍼 형식은 LCD · 런타임과 같다: 400 x 300, 한 줄 50 바이트, MSB 가 왼쪽 점, 비트 1 = 검정.
 * 버퍼를 인자로 받는 순수 함수라 어느 스레드에서나 자기 버퍼에 그릴 수 있다 (런처 = 코어 0, 일시정지 메뉴 = 게임 스레드).
 * 글자는 런타임과 같은 .m42f 글꼴 (펌웨어에 박은 것) 을 그대로 읽는다 — UTF-8, 한글.
 */

#define GFX_W         400
#define GFX_H         300
#define GFX_STRIDE    (GFX_W / 8)
#define GFX_FB_SIZE   (GFX_STRIDE * GFX_H)


typedef enum
{
  GFX_WHITE  = 0,
  GFX_BLACK  = 1,
  GFX_INVERT = 2,
} gfx_color_t;

typedef enum
{
  GFX_FONT_SMALL = 0,                           // 갈무리9 (10 px) — 숫자 · 상태줄
  GFX_FONT_TEXT,                                // 갈무리11 (12 px) — 설명 · 안내줄
  GFX_FONT_MENU,                                // 갈무리11 굵게 (12 px) — 영문 제목 (한글은 획이 붙어 뭉친다)
  GFX_FONT_TITLE,                               // neodgm (16 px, 네오둥근모에서 만듦) — 목록 · 메뉴 · 제목. ★ 같은 기호가 없다
  GFX_FONT_MAX,
} gfx_font_t;


void     gfxClear(uint8_t *fb, gfx_color_t c);
void     gfxPixel(uint8_t *fb, int x, int y, gfx_color_t c);
void     gfxFill(uint8_t *fb, int x, int y, int w, int h, gfx_color_t c);
void     gfxRect(uint8_t *fb, int x, int y, int w, int h, int t, gfx_color_t c);     // 테두리 t 두께
void     gfxRoundFill(uint8_t *fb, int x, int y, int w, int h, gfx_color_t c);       // 모서리 한 점 깎은 채우기
void     gfxRoundFrame(uint8_t *fb, int x, int y, int w, int h, int t, int r,
                       gfx_color_t c, gfx_color_t bg);                                // 반지름 r 둥근 테두리 t 두께, 모서리 바깥은 bg 로 깎는다
void     gfxDither(uint8_t *fb, int x, int y, int w, int h);                         // 빗금 (4 점마다 검정)
void     gfxBlit(uint8_t *fb, int x, int y, const uint8_t *src, int w, int h, int stride);  // 1비트 그림 (1 = 검정)
int      gfxText(uint8_t *fb, int x, int y, gfx_font_t font, gfx_color_t c, const char *str);  // 돌려주는 값 = 끝 x
int      gfxPrintf(uint8_t *fb, int x, int y, gfx_font_t font, gfx_color_t c, const char *fmt, ...);
int      gfxTextWidth(gfx_font_t font, const char *str);
int      gfxFontHeight(gfx_font_t font);                                            // 줄 높이
void     gfxShrink2(uint8_t *dst, int dst_stride, const uint8_t *fb);               // 400x300 → 200x150, 2x2 에 검정이 하나라도 있으면 검정

#ifdef __cplusplus
}
#endif

#endif
