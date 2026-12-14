/*
 * 01-lcd-probe — MONO42 RLCD 띄워 보기
 *
 * 패널 : 4.2" 반사형 LCD 400x300 1비트, 컨트롤러 ST7305 (SPI, 커넥터 U5 AFH39 21핀)
 * 핀   : SPI1  SCK GPIO10 · MOSI GPIO11 · CS GPIO9 · DC GPIO8 · RST GPIO47 · TE GPIO35
 *
 * 초기화 값의 출처
 *   Zephyr drivers/display/display_st730x.c 의 순서 +
 *   esp32-s3-rlcd (Waveshare 4.2" RLCD, 실제로 뜬 보드) DTS 의 값.
 *
 * 패널은 원래 세로 300(가로 화소) x 400(줄) 이다. 우리 화면은 가로 400 x 세로 300 이라
 * 돌려서 보낸다. 어느 쪽으로 돌려야 맞는지는 아직 모른다 → 시리얼 키로 바꿔 가며 맞춘다.
 *
 * ST7305 1비트 형식
 *   주소 하나 = 가로 12 화소 x 세로 2 줄 = 3 바이트.
 *   바이트 하나 = 가로 4 화소 x 2 줄. bit7 = (x0, 윗줄), bit6 = (x0,아랫줄), bit5 = (x1, 윗줄) ...
 *
 * 조작
 *   B        다음 화면 (시험 무늬 → 체커 → 검정 → 흰색 → 움직이는 네모)
 *   A        반전
 *   D-pad    움직이는 네모 화면에서 네모를 옮긴다
 *   시리얼   p 다음 화면 · i 반전 · r 회전 · [ ] 열 시작 주소 -/+ · s SPI 속도 · ? 상태
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pico/stdlib.h"
#include "hardware/gpio.h"
#include "hardware/spi.h"


//-- 핀
#define LCD_SPI       spi1
#define PIN_LCD_SCK   10
#define PIN_LCD_MOSI  11
#define PIN_LCD_CS    9
#define PIN_LCD_DC    8
#define PIN_LCD_RST   47
#define PIN_LCD_TE    35
#define PIN_LED       1

//-- 화면
#define FB_W          400     // 우리 화면 (가로)
#define FB_H          300
#define PNL_W         300     // 패널 원래 방향 (가로 화소)
#define PNL_H         400     // 패널 원래 방향 (줄)
#define PNL_BYTES     (PNL_W * PNL_H / 8)   // 15000

//-- 버튼 (00-button-probe 와 같은 순서)
enum { BTN_UP, BTN_DOWN, BTN_LEFT, BTN_RIGHT, BTN_A, BTN_B, BTN_START, BTN_SELECT, BTN_MAX };
static const uint btn_pin[BTN_MAX] = {36, 37, 38, 39, 41, 42, 44, 43};

enum { PAT_TEST, PAT_CHECKER, PAT_BLACK, PAT_WHITE, PAT_MOVE, PAT_MAX };
static const char *pat_name[PAT_MAX] = {"test", "checker", "black", "white", "move"};


static uint8_t  fb[FB_W * FB_H / 8];     // 1 = 검정, 줄 우선, MSB 가 왼쪽
static uint8_t  pnl_buf[PNL_BYTES];

static int      pattern   = PAT_TEST;
static bool     invert    = false;
static int      rot       = 2;        // 실기 확인: 0 은 좌우가 뒤집힌다
static uint8_t  col_start = 0x12;        // 25 주소 x 12 = 300 화소 → 0x12 ~ 0x2A
static uint32_t spi_hz    = 10 * 1000 * 1000;
static int      box_x     = 180;
static int      box_y     = 130;

static volatile uint32_t te_count = 0;
static uint32_t te_hz       = 0;
static uint32_t last_conv_us = 0;
static uint32_t last_send_us = 0;


//-- 저수준 SPI
//
static void lcdCmd(uint8_t cmd, const uint8_t *p_data, uint32_t len)
{
  gpio_put(PIN_LCD_CS, 0);
  gpio_put(PIN_LCD_DC, 0);
  spi_write_blocking(LCD_SPI, &cmd, 1);
  if (len > 0)
  {
    gpio_put(PIN_LCD_DC, 1);
    spi_write_blocking(LCD_SPI, p_data, len);
  }
  gpio_put(PIN_LCD_CS, 1);
}

#define CMD(c, ...)                                         \
  do {                                                      \
    static const uint8_t d_[] = {__VA_ARGS__};              \
    lcdCmd(c, d_, sizeof(d_));                              \
  } while (0)

#define CMD0(c)   lcdCmd(c, NULL, 0)


static void lcdInit(void)
{
  // 리셋 (Zephyr 는 100 ms)
  gpio_put(PIN_LCD_RST, 0);
  sleep_ms(20);
  gpio_put(PIN_LCD_RST, 1);
  sleep_ms(100);

  CMD0(0x10);                       // sleep in
  sleep_ms(100);

  CMD(0xD6, 0x17, 0x02);            // NVM load
  CMD(0xD1, 0x01);                  // booster on
  CMD(0xC0, 0x11, 0x04);            // gate voltage
  CMD(0xC1, 0x69, 0x69, 0x69, 0x69);  // VSH
  CMD(0xC2, 0x19, 0x19, 0x19, 0x19);  // VSL
  CMD(0xC4, 0x4B, 0x4B, 0x4B, 0x4B);  // VSHN
  CMD(0xC5, 0x19, 0x19, 0x19, 0x19);  // VSLN
  CMD(0xD8, 0x80, 0xE9);            // OSC
  CMD(0xB2, 0x02);                  // frame rate
  CMD(0xB3, 0xE5, 0xF6, 0x05, 0x46, 0x77, 0x77, 0x77, 0x77, 0x76, 0x45);  // HPM gate waveform
  CMD(0xB4, 0x05, 0x46, 0x77, 0x77, 0x77, 0x77, 0x76, 0x45);              // LPM gate waveform
  CMD(0xB7, 0x13);                  // source EQ
  CMD(0xB0, 0x64);                  // gate 수 (multiplex)
  CMD(0xC9, 0x00);                  // source voltage select
  CMD(0x36, 0x48);                  // MADCTL
  CMD(0x3A, 0x11);                  // data format
  CMD(0xB9, 0x20);                  // mono
  CMD(0xB8, 0x29);                  // panel setting
  CMD(0x35, 0x00);                  // TE on (V-blank)
  CMD(0xD0, 0xFF);                  // auto power down
  CMD(0xB1, 0x00, 0x00);            // first gate
  CMD0(0x38);                       // high power mode

  CMD0(invert ? 0x21 : 0x20);       // normal / reverse

  CMD0(0x11);                       // sleep out
  sleep_ms(100);
  CMD0(0x29);                       // display on
}


//-- 그리기 (fb: 1 = 검정)
//
static void fbClear(bool black)
{
  memset(fb, black ? 0xFF : 0x00, sizeof(fb));
}

static void fbPixel(int x, int y, bool black)
{
  if (x < 0 || y < 0 || x >= FB_W || y >= FB_H) return;
  uint32_t i = (uint32_t)y * (FB_W / 8) + (x >> 3);
  uint8_t  m = 0x80 >> (x & 7);
  if (black) fb[i] |= m;
  else       fb[i] &= ~m;
}

static bool fbGet(int x, int y)
{
  return (fb[(uint32_t)y * (FB_W / 8) + (x >> 3)] & (0x80 >> (x & 7))) != 0;
}

static void fbRect(int x, int y, int w, int h, bool fill)
{
  for (int j = 0; j < h; j++)
  {
    for (int i = 0; i < w; i++)
    {
      if (fill || i == 0 || j == 0 || i == w - 1 || j == h - 1)
        fbPixel(x + i, y + j, true);
    }
  }
}

static void fbLine(int x0, int y0, int x1, int y1)
{
  int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
  int dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
  int err = dx + dy;
  while (true)
  {
    fbPixel(x0, y0, true);
    if (x0 == x1 && y0 == y1) break;
    int e2 = 2 * err;
    if (e2 >= dy) { err += dy; x0 += sx; }
    if (e2 <= dx) { err += dx; y0 += sy; }
  }
}

static void drawPattern(void)
{
  switch (pattern)
  {
    case PAT_TEST:
      // 방향을 알 수 있게 모서리마다 다른 모양
      fbClear(false);
      fbRect(0, 0, FB_W, FB_H, false);              // 바깥 테두리 1px
      fbRect(2, 2, FB_W - 4, FB_H - 4, false);      // 안쪽 테두리
      fbRect(8, 8, 48, 48, true);                   // 왼쪽 위: 꽉 찬 큰 네모
      fbRect(FB_W - 56, 8, 48, 48, false);          // 오른쪽 위: 빈 큰 네모
      fbRect(8, FB_H - 32, 24, 24, true);           // 왼쪽 아래: 꽉 찬 작은 네모
      // 오른쪽 아래: 아무것도 없음
      fbLine(FB_W / 2, 20, FB_W / 2 - 30, 60);      // 위쪽 가운데: 위를 가리키는 화살표
      fbLine(FB_W / 2, 20, FB_W / 2 + 30, 60);
      fbLine(FB_W / 2, 20, FB_W / 2, 120);
      fbLine(0, 0, FB_W - 1, FB_H - 1);             // 대각선
      for (int i = 0; i < 8; i++)                   // 아래쪽: 굵기가 다른 세로줄
        fbRect(120 + i * 20, FB_H - 60, i + 1, 40, true);
      break;

    case PAT_CHECKER:
      for (int y = 0; y < FB_H; y++)
        for (int x = 0; x < FB_W; x++)
          fbPixel(x, y, ((x >> 3) ^ (y >> 3)) & 1);
      break;

    case PAT_BLACK:
      fbClear(true);
      break;

    case PAT_WHITE:
      fbClear(false);
      break;

    case PAT_MOVE:
      fbClear(false);
      fbRect(0, 0, FB_W, FB_H, false);
      fbRect(box_x, box_y, 40, 40, true);
      break;
  }
}


//-- fb(400x300) → 패널(300x400) 돌리기 · ST7305 형식으로 묶기
//
static bool pnlGet(int px, int py)
{
  int x, y;
  // px: 0..299 (패널 가로), py: 0..399 (패널 줄)
  switch (rot)
  {
    default:
    case 0: x = py;           y = px;           break;
    case 1: x = py;           y = PNL_W - 1 - px; break;
    case 2: x = PNL_H - 1 - py; y = px;           break;
    case 3: x = PNL_H - 1 - py; y = PNL_W - 1 - px; break;
  }
  return fbGet(x, y);
}

static void lcdUpdate(void)
{
  uint32_t t0 = time_us_32();
  uint32_t i  = 0;

  for (int r = 0; r < PNL_H; r += 2)
  {
    for (int b = 0; b < PNL_W / 4; b++)
    {
      uint8_t v = 0;
      for (int k = 0; k < 4; k++)
      {
        int px = b * 4 + k;
        if (pnlGet(px, r))     v |= 0x80 >> (2 * k);
        if (pnlGet(px, r + 1)) v |= 0x40 >> (2 * k);
      }
      pnl_buf[i++] = v;
    }
  }
  uint32_t t1 = time_us_32();

  uint8_t col[2] = {col_start, (uint8_t)(col_start + PNL_W / 12 - 1)};
  uint8_t row[2] = {0x00, PNL_H / 2 - 1};
  lcdCmd(0x2A, col, 2);
  lcdCmd(0x2B, row, 2);
  lcdCmd(0x2C, pnl_buf, sizeof(pnl_buf));
  uint32_t t2 = time_us_32();

  last_conv_us = t1 - t0;
  last_send_us = t2 - t1;
}

static void redraw(void)
{
  drawPattern();
  lcdUpdate();
}


static void printStatus(void)
{
  printf("pattern %-7s  rot %d  invert %d  col 0x%02X~0x%02X  spi %lu Hz (real %lu)\n",
         pat_name[pattern], rot, invert, col_start, col_start + PNL_W / 12 - 1,
         spi_hz, spi_get_baudrate(LCD_SPI));
  printf("  convert %lu us, send %lu us, TE %lu Hz\n", last_conv_us, last_send_us, te_hz);
}

static void teIsr(uint gpio, uint32_t events)
{
  (void)gpio; (void)events;
  te_count++;
}


int main(void)
{
  stdio_init_all();

  gpio_init(PIN_LED);
  gpio_set_dir(PIN_LED, GPIO_OUT);
  gpio_put(PIN_LED, 1);

  for (int i = 0; i < BTN_MAX; i++)
  {
    gpio_init(btn_pin[i]);
    gpio_set_dir(btn_pin[i], GPIO_IN);
    gpio_disable_pulls(btn_pin[i]);
  }

  spi_init(LCD_SPI, spi_hz);
  spi_set_format(LCD_SPI, 8, SPI_CPOL_0, SPI_CPHA_0, SPI_MSB_FIRST);
  gpio_set_function(PIN_LCD_SCK, GPIO_FUNC_SPI);
  gpio_set_function(PIN_LCD_MOSI, GPIO_FUNC_SPI);

  const uint outs[] = {PIN_LCD_CS, PIN_LCD_DC, PIN_LCD_RST};
  for (uint i = 0; i < 3; i++)
  {
    gpio_init(outs[i]);
    gpio_set_dir(outs[i], GPIO_OUT);
    gpio_put(outs[i], 1);
  }

  gpio_init(PIN_LCD_TE);
  gpio_set_dir(PIN_LCD_TE, GPIO_IN);
  gpio_set_irq_enabled_with_callback(PIN_LCD_TE, GPIO_IRQ_EDGE_RISE, true, teIsr);

  lcdInit();
  redraw();

  uint32_t btn_pre   = 0;
  uint32_t pre_ms    = 0;
  uint32_t te_ms     = 0;
  uint32_t te_pre    = 0;
  bool     connected = false;

  while (true)
  {
    uint32_t now = to_ms_since_boot(get_absolute_time());

    if (stdio_usb_connected() != connected)
    {
      connected = stdio_usb_connected();
      if (connected)
      {
        sleep_ms(50);
        printf("\n[ MONO42 LCD probe ]\n");
        printf("keys: p pattern, i invert, r rotate, [ ] column start, s spi speed, ? status\n");
        printf("btn : B pattern, A invert, D-pad move box\n");
        printStatus();
      }
    }

    if (now - te_ms >= 1000)
    {
      te_hz  = te_count - te_pre;
      te_pre = te_count;
      te_ms  = now;
    }

    // 시리얼 키
    int ch = getchar_timeout_us(0);
    if (ch != PICO_ERROR_TIMEOUT)
    {
      bool need = true;
      switch (ch)
      {
        case 'p': pattern = (pattern + 1) % PAT_MAX; break;
        case 'i': invert = !invert; CMD0(invert ? 0x21 : 0x20); need = false; break;
        case 'r': rot = (rot + 1) % 4; break;
        case '[': col_start--; break;
        case ']': col_start++; break;
        case 's':
          spi_hz = (spi_hz >= 40000000) ? 5000000 : spi_hz * 2;
          spi_set_baudrate(LCD_SPI, spi_hz);
          break;
        default:  need = false; break;
      }
      if (need) redraw();
      printStatus();
    }

    // 버튼 (20 ms 마다, 단순 디바운스)
    if (now - pre_ms < 20) continue;
    pre_ms = now;

    uint32_t btn = 0;
    for (int i = 0; i < BTN_MAX; i++)
    {
      if (gpio_get(btn_pin[i]) == 0) btn |= 1u << i;
    }
    uint32_t down = btn & ~btn_pre;
    btn_pre = btn;
    gpio_put(PIN_LED, btn ? 0 : 1);

    bool need = false;
    if (down & (1u << BTN_B))     { pattern = (pattern + 1) % PAT_MAX; need = true; }
    if (down & (1u << BTN_A))
    {
      invert = !invert;
      CMD0(invert ? 0x21 : 0x20);
    }
    if (pattern == PAT_MOVE)
    {
      const int step = 4;
      if (btn & (1u << BTN_LEFT))  { box_x -= step; need = true; }
      if (btn & (1u << BTN_RIGHT)) { box_x += step; need = true; }
      if (btn & (1u << BTN_UP))    { box_y -= step; need = true; }
      if (btn & (1u << BTN_DOWN))  { box_y += step; need = true; }
      if (box_x < 0) box_x = 0;
      if (box_y < 0) box_y = 0;
      if (box_x > FB_W - 40) box_x = FB_W - 40;
      if (box_y > FB_H - 40) box_y = FB_H - 40;
    }
    if (need)
    {
      redraw();
      if (connected && (down != 0)) printStatus();
    }
    else if (down != 0 && connected)
    {
      printStatus();
    }
  }

  return 0;
}
