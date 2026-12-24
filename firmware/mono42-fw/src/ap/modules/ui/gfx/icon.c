#include "ui/gfx/icon.h"


static uint8_t    *p_fb;                          // 그리는 동안만 (부르는 쪽은 main 스레드 하나)
static int         ox, oy, sc;
static gfx_color_t col;




static void begin(uint8_t *fb, int x, int y, int scale, gfx_color_t c)
{
  p_fb = fb;
  ox   = x;
  oy   = y;
  sc   = scale;
  col  = c;
}

static void box(int x, int y, int w, int h)
{
  gfxFill(p_fb, ox + x * sc, oy + y * sc, w * sc, h * sc, col);
}

void iconSpeaker(uint8_t *fb, int x, int y, int scale, gfx_color_t c, int vol)
{
  static const uint8_t body[11] = {1, 2, 3, 5, 5, 5, 5, 5, 3, 2, 1};    // 줄마다 오른쪽 끝에서의 폭

  begin(fb, x, y, scale, c);
  for (int k = 0; k < 11; k++)
    box(5 - body[k], k, body[k], 1);
  if (vol <= 0)
  {
    for (int k = 0; k < 5; k++)
    {
      box(7 + k, 3 + k, 1, 1);
      box(11 - k, 3 + k, 1, 1);
    }
    return;
  }
  box(6, 3, 1, 1);                                // 안쪽 물결
  box(7, 4, 1, 3);
  box(6, 7, 1, 1);
  if (vol > 50)
  {
    box(8, 1, 1, 1);                              // 바깥 물결
    box(9, 2, 1, 2);
    box(10, 4, 1, 3);
    box(9, 7, 1, 2);
    box(8, 9, 1, 1);
  }
}

void iconAntenna(uint8_t *fb, int x, int y, int scale, gfx_color_t c, int bars)
{
  begin(fb, x, y, scale, c);
  box(0, 0, 9, 1);
  for (int k = 0; k < 3; k++)                     // 삼각형 두 변
  {
    box(k, 1 + k, 1, 1);
    box(8 - k, 1 + k, 1, 1);
  }
  box(3, 4, 3, 1);
  box(4, 1, 1, 12);
  for (int k = 0; k < 4; k++)
  {
    int h = k < bars ? 3 + k * 3 : 1;

    box(10 + k * 3, 13 - h, 2, h);
  }
}
