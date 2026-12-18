#include "gfx.h"
#include "service/asset/asset.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>


/*
 * gfx — 보드 전용 1비트 그리기 (52). 설명은 gfx.h
 *
 * .m42f 형식 (studio docs/05-fonts.md): 머리 16 B, 글자 표 N x 12 B (코드포인트 오름차순), 비트맵.
 *   표 한 칸 = cp u32 · (비트맵 위치 24 비트 | advance 8 비트) u32 · w u8 · h u8 · xoff i8 · yoff i8
 *   yoff = 비트맵 아래쪽이 기준선에서 위로 몇 점. 비트맵 한 줄 = (w + 7) / 8 바이트, MSB 왼쪽
 * 글꼴은 m42_assets.S 가 플래시에 박은 것 (런타임 등록과 같은 데이터).
 */



typedef struct
{
  const uint8_t *data;
  uint32_t       count;
  uint32_t       bm;
  uint8_t        line_h;
  uint8_t        ascent;
} font_t;

// 글꼴은 플래시 자산 영역에서 이름으로 찾는다 (service/asset, 40). 없으면 글자를 그리지 않는다
static const char *const font_name[GFX_FONT_MAX] = {"galmuri9", "galmuri11", "galmuri11b", "neodgm"};
static font_t fonts[GFX_FONT_MAX];




static inline uint32_t rd32(const uint8_t *p)
{
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static const font_t *getFont(gfx_font_t f)
{
  font_t *p = &fonts[f < GFX_FONT_MAX ? f : 0];

  if (p->data == NULL)
  {
    const uint8_t *d = assetFind(font_name[f < GFX_FONT_MAX ? f : 0], NULL);

    if (d == NULL || memcmp(d, "M42F", 4) != 0)
      return NULL;
    p->line_h = d[5];
    p->ascent = d[6];
    p->count  = rd32(d + 8);
    p->bm     = rd32(d + 12);
    __dmb();
    p->data   = d;                                // 다른 코어가 반쯤 채운 것을 보지 않게 마지막에
  }
  return p;
}

static const uint8_t *findGlyph(const font_t *f, uint32_t cp)
{
  int lo = 0, hi = (int)f->count - 1;

  while (lo <= hi)
  {
    int            mid = (lo + hi) / 2;
    const uint8_t *g   = f->data + 16 + mid * 12;
    uint32_t       c   = rd32(g);

    if (c == cp) return g;
    if (c < cp)  lo = mid + 1;
    else         hi = mid - 1;
  }
  return NULL;
}

static uint32_t utf8Next(const char **ps)
{
  const uint8_t *s = (const uint8_t *)*ps;
  uint32_t       cp;
  int            n;

  if (s[0] < 0x80)              { cp = s[0];        n = 1; }
  else if ((s[0] & 0xE0) == 0xC0) { cp = s[0] & 0x1F; n = 2; }
  else if ((s[0] & 0xF0) == 0xE0) { cp = s[0] & 0x0F; n = 3; }
  else if ((s[0] & 0xF8) == 0xF0) { cp = s[0] & 0x07; n = 4; }
  else                          { *ps += 1; return '?'; }

  for (int i = 1; i < n; i++)
  {
    if ((s[i] & 0xC0) != 0x80)
    {
      *ps += i;
      return '?';
    }
    cp = (cp << 6) | (s[i] & 0x3F);
  }
  *ps += n;
  return cp;
}

static inline void putPixel(uint8_t *fb, int x, int y, gfx_color_t c)
{
  uint8_t *p   = &fb[y * GFX_STRIDE + (x >> 3)];
  uint8_t  bit = 0x80 >> (x & 7);

  if (c == GFX_BLACK)      *p |= bit;
  else if (c == GFX_WHITE) *p &= ~bit;
  else                     *p ^= bit;
}

void gfxPixel(uint8_t *fb, int x, int y, gfx_color_t c)
{
  if ((unsigned)x < GFX_W && (unsigned)y < GFX_H)
    putPixel(fb, x, y, c);
}

void gfxClear(uint8_t *fb, gfx_color_t c)
{
  memset(fb, c == GFX_BLACK ? 0xFF : 0x00, GFX_FB_SIZE);
}

void gfxFill(uint8_t *fb, int x, int y, int w, int h, gfx_color_t c)
{
  if (x < 0) { w += x; x = 0; }
  if (y < 0) { h += y; y = 0; }
  if (x + w > GFX_W) w = GFX_W - x;
  if (y + h > GFX_H) h = GFX_H - y;
  if (w <= 0 || h <= 0)
    return;

  int     x1 = x + w;                             // 끝 (포함 안 함)
  int     b0 = x >> 3, b1 = (x1 - 1) >> 3;
  uint8_t m0 = 0xFF >> (x & 7);
  uint8_t m1 = 0xFF << (7 - ((x1 - 1) & 7));

  for (int j = y; j < y + h; j++)
  {
    uint8_t *row = &fb[j * GFX_STRIDE];

    for (int b = b0; b <= b1; b++)
    {
      uint8_t m = 0xFF;
      if (b == b0) m &= m0;
      if (b == b1) m &= m1;
      if (c == GFX_BLACK)      row[b] |= m;
      else if (c == GFX_WHITE) row[b] &= ~m;
      else                     row[b] ^= m;
    }
  }
}

void gfxRect(uint8_t *fb, int x, int y, int w, int h, int t, gfx_color_t c)
{
  for (int k = 0; k < t && w > 2 * k && h > 2 * k; k++)
  {
    gfxFill(fb, x + k, y + k, w - 2 * k, 1, c);
    gfxFill(fb, x + k, y + h - 1 - k, w - 2 * k, 1, c);
    gfxFill(fb, x + k, y + k + 1, 1, h - 2 * k - 2, c);
    gfxFill(fb, x + w - 1 - k, y + k + 1, 1, h - 2 * k - 2, c);
  }
}

void gfxRoundFill(uint8_t *fb, int x, int y, int w, int h, gfx_color_t c)
{
  gfxFill(fb, x + 1, y, w - 2, 1, c);
  gfxFill(fb, x, y + 1, w, h - 2, c);
  gfxFill(fb, x + 1, y + h - 1, w - 2, 1, c);
}

// 안쪽 (이미 그린 표지 등) 은 그대로 두고, 둥근 띠만 c 로, 모서리 바깥은 bg 로 칠한다 → 안의 그림도 모서리가 둥글어진다
void gfxRoundFrame(uint8_t *fb, int x, int y, int w, int h, int t, int r, gfx_color_t c, gfx_color_t bg)
{
  if (r * 2 > w) r = w / 2;
  if (r * 2 > h) r = h / 2;
  if (t > r)     r = t;

  // 곧은 변
  gfxFill(fb, x + r, y, w - 2 * r, t, c);
  gfxFill(fb, x + r, y + h - t, w - 2 * r, t, c);
  gfxFill(fb, x, y + r, t, h - 2 * r, c);
  gfxFill(fb, x + w - t, y + r, t, h - 2 * r, c);

  // 모서리 네 개: 점 가운데와 둥근 중심의 거리 (반 점 단위로 정수 계산)
  int ro = (2 * r) * (2 * r), ri = (2 * (r - t)) * (2 * (r - t));
  for (int j = 0; j < r; j++)
  {
    int dy = 2 * (r - j) - 1;                          // (r - (j + 0.5)) x 2
    for (int i = 0; i < r; i++)
    {
      int dx = 2 * (r - i) - 1;
      int d  = dx * dx + dy * dy;
      gfx_color_t col;

      if (d > ro)      col = bg;
      else if (d > ri) col = c;
      else             continue;
      gfxPixel(fb, x + i,         y + j,         col);
      gfxPixel(fb, x + w - 1 - i, y + j,         col);
      gfxPixel(fb, x + i,         y + h - 1 - j, col);
      gfxPixel(fb, x + w - 1 - i, y + h - 1 - j, col);
    }
  }
}

void gfxDither(uint8_t *fb, int x, int y, int w, int h)
{
  for (int j = y; j < y + h; j++)
  {
    for (int i = x + ((4 - ((x + j) & 3)) & 3); i < x + w; i += 4)
      gfxPixel(fb, i, j, GFX_BLACK);
  }
}

void gfxBlit(uint8_t *fb, int x, int y, const uint8_t *src, int w, int h, int stride)
{
  for (int j = 0; j < h; j++)
  {
    int yy = y + j;
    if ((unsigned)yy >= GFX_H)
      continue;
    const uint8_t *s = &src[j * stride];
    for (int i = 0; i < w; i++)
    {
      int xx = x + i;
      if ((unsigned)xx >= GFX_W)
        continue;
      putPixel(fb, xx, yy, (s[i >> 3] & (0x80 >> (i & 7))) ? GFX_BLACK : GFX_WHITE);
    }
  }
}

int gfxText(uint8_t *fb, int x, int y, gfx_font_t font, gfx_color_t c, const char *str)
{
  const font_t *f = getFont(font);

  if (f == NULL || str == NULL)
    return x;

  while (*str)
  {
    uint32_t       cp = utf8Next(&str);
    const uint8_t *g  = findGlyph(f, cp);

    if (g == NULL && (g = findGlyph(f, '?')) == NULL)
      continue;

    uint32_t       off  = rd32(g + 4);
    int            adv  = off >> 24;
    int            w    = g[8], h = g[9];
    int            xoff = (int8_t)g[10], yoff = (int8_t)g[11];
    int            rb   = (w + 7) / 8;
    const uint8_t *bm   = f->data + f->bm + (off & 0xFFFFFF);
    int            bx   = x + xoff;
    int            by   = y + f->ascent - yoff - h;

    for (int r = 0; r < h; r++)
    {
      int yy = by + r;
      if ((unsigned)yy >= GFX_H)
        continue;
      for (int k = 0; k < w; k++)
      {
        int xx = bx + k;
        if ((unsigned)xx < GFX_W && (bm[r * rb + (k >> 3)] & (0x80 >> (k & 7))))
          putPixel(fb, xx, yy, c);
      }
    }
    x += adv;
  }
  return x;
}

int gfxPrintf(uint8_t *fb, int x, int y, gfx_font_t font, gfx_color_t c, const char *fmt, ...)
{
  char    buf[128];
  va_list ap;

  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  return gfxText(fb, x, y, font, c, buf);
}

int gfxTextWidth(gfx_font_t font, const char *str)
{
  const font_t *f = getFont(font);
  int           w = 0;

  if (f == NULL || str == NULL)
    return 0;
  while (*str)
  {
    const uint8_t *g = findGlyph(f, utf8Next(&str));
    if (g == NULL)
      g = findGlyph(f, '?');
    if (g != NULL)
      w += rd32(g + 4) >> 24;
  }
  return w;
}

int gfxFontHeight(gfx_font_t font)
{
  const font_t *f = getFont(font);

  return f ? f->line_h : 0;
}

void gfxShrink2(uint8_t *dst, int dst_stride, const uint8_t *fb)
{
  // 한 바이트 (8 점) 를 4 점으로: 이웃 두 비트를 OR. 위아래 두 줄도 OR
  for (int y = 0; y < GFX_H / 2; y++)
  {
    const uint8_t *r0 = &fb[(2 * y) * GFX_STRIDE];
    const uint8_t *r1 = r0 + GFX_STRIDE;
    uint8_t       *d  = &dst[y * dst_stride];

    for (int b = 0; b < GFX_STRIDE; b += 2)
    {
      uint16_t v = (uint16_t)((r0[b] | r1[b]) << 8) | (r0[b + 1] | r1[b + 1]);
      uint8_t  o = 0;

      for (int k = 0; k < 8; k++)
      {
        if (v & (0xC000 >> (2 * k)))
          o |= 0x80 >> k;
      }
      d[b / 2] = o;
    }
  }
}
