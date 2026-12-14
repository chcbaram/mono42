/*
 * 00-button-probe — MONO42 버튼 8개 배선 확인
 *
 * 회로 (SCH-MONO42 V0.1, 1쪽)
 *   버튼 : +3V3 - 10k 풀업 - GPIO, 스위치가 GND 로. 누르면 Low.
 *   LED  : +3V3 - LED4 - 470R - GPIO1. Low 면 켜진다.
 *
 * 하는 일
 *   - 1ms 마다 8개를 읽어 10ms 디바운스, 바뀌면 화면을 같은 자리에 다시 그린다
 *     (ANSI 커서 이동). 눌린 버튼은 반전 글자.
 *   - 버튼마다 눌린 횟수 · 마지막 누른 시간 · 채터링(edges) 을 표로 보인다.
 *   - 아무 버튼이나 눌리면 LED 가 켜진다 (USB 없이도 보인다).
 *   - 시리얼에 아무 글자나 보내면 화면을 지우고 다시 그린다.
 */
#include <stdio.h>
#include "pico/stdlib.h"
#include "hardware/gpio.h"

#define LED_PIN       1
#define DEBOUNCE_MS   10

typedef struct
{
  const char *name;
  uint        pin;
} btn_t;

// 순서 = studio 버튼 순서 (up down left right a b start select)
static const btn_t btn_tbl[] =
{
  {"UP",     36},
  {"DOWN",   37},
  {"LEFT",   38},
  {"RIGHT",  39},
  {"A",      41},
  {"B",      42},
  {"START",  44},
  {"SELECT", 43},
};
#define BTN_MAX   (sizeof(btn_tbl) / sizeof(btn_tbl[0]))

static bool     state[BTN_MAX];       // 디바운스 뒤 (true = 눌림)
static bool     raw_pre[BTN_MAX];
static uint32_t raw_time[BTN_MAX];    // 원시 레벨이 마지막으로 바뀐 때
static uint32_t press_time[BTN_MAX];
static uint32_t bounce_cnt[BTN_MAX];  // 눌림 ~ 뗌 사이 원시 레벨 변화 수

static uint32_t millis(void)
{
  return to_ms_since_boot(get_absolute_time());
}

static uint32_t press_cnt[BTN_MAX];   // 눌린 횟수
static uint32_t last_ms[BTN_MAX];     // 마지막으로 누른 시간
static uint32_t last_edges[BTN_MAX];  // 마지막 누름의 채터링

// 버튼 하나를 그린다. 눌렸으면 반전.
static void drawKey(uint i, const char *label)
{
  if (state[i]) printf("\x1b[7m%s\x1b[0m", label);
  else          printf("%s", label);
}

// 화면 전체를 같은 자리(맨 위)에 다시 그린다.
static void drawScreen(void)
{
  printf("\x1b[H");   // 커서를 맨 위로
  printf(" MONO42 button probe   GPIO max %d   (key: clear)\x1b[K\n", NUM_BANK0_GPIOS);
  printf("\x1b[K\n");

  printf("        ");   drawKey(0, "[ UP  ]");
  printf("                    "); drawKey(5, "[ B ]"); printf("  "); drawKey(4, "[ A ]");
  printf("\x1b[K\n");
  printf("  ");         drawKey(2, "[LEFT ]"); printf("     "); drawKey(3, "[RIGHT]");
  printf("\x1b[K\n");
  printf("        ");   drawKey(1, "[DOWN ]");
  printf("            "); drawKey(7, "[SELECT]"); printf("  "); drawKey(6, "[START]");
  printf("\x1b[K\n");
  printf("\x1b[K\n");

  printf(" name    pin  lvl  state    count  last ms  edges\x1b[K\n");
  for (uint i = 0; i < BTN_MAX; i++)
  {
    printf(" %-6s  %3u   %d   ", btn_tbl[i].name, btn_tbl[i].pin, gpio_get(btn_tbl[i].pin));
    if (state[i]) printf("\x1b[7mpressed\x1b[0m");
    else          printf("   -   ");
    printf("  %5lu  %7lu  %5lu\x1b[K\n", press_cnt[i], last_ms[i], last_edges[i]);
  }
  printf("\x1b[K\n lvl: 1 = High (released), 0 = Low (pressed), debounce %d ms\x1b[K\n", DEBOUNCE_MS);
  printf(" edges: raw level changes while pressed (0 = clean)\x1b[K\n");
  printf("\x1b[J");   // 그 아래는 지운다
}

int main(void)
{
  stdio_init_all();

  gpio_init(LED_PIN);
  gpio_set_dir(LED_PIN, GPIO_OUT);
  gpio_put(LED_PIN, 1);   // 끔

  for (uint i = 0; i < BTN_MAX; i++)
  {
    gpio_init(btn_tbl[i].pin);
    gpio_set_dir(btn_tbl[i].pin, GPIO_IN);
    gpio_disable_pulls(btn_tbl[i].pin);   // 보드에 10k 풀업이 있다
  }
  sleep_ms(2);
  for (uint i = 0; i < BTN_MAX; i++)
  {
    raw_pre[i] = (gpio_get(btn_tbl[i].pin) == 0);
    state[i]   = raw_pre[i];
  }

  uint32_t pre_ms    = millis();
  uint32_t beat_ms   = millis();
  bool     connected = false;

  while (true)
  {
    // 포트가 열리면 인사와 표를 찍는다
    if (stdio_usb_connected() != connected)
    {
      connected = stdio_usb_connected();
      if (connected)
      {
        sleep_ms(50);
        printf("\x1b[2J");
        drawScreen();
      }
    }

    int ch = getchar_timeout_us(0);
    if (ch != PICO_ERROR_TIMEOUT)
    {
      printf("\x1b[2J");
      drawScreen();
    }

    if (millis() == pre_ms)
    {
      continue;
    }
    pre_ms = millis();

    bool any     = false;
    bool changed = false;
    for (uint i = 0; i < BTN_MAX; i++)
    {
      bool raw = (gpio_get(btn_tbl[i].pin) == 0);

      if (raw != raw_pre[i])
      {
        raw_pre[i]  = raw;
        raw_time[i] = pre_ms;
        bounce_cnt[i]++;
      }

      if (raw != state[i] && pre_ms - raw_time[i] >= DEBOUNCE_MS)
      {
        state[i] = raw;
        if (raw)
        {
          press_time[i] = pre_ms;
          bounce_cnt[i] = 0;
          press_cnt[i]++;
        }
        else
        {
          last_ms[i]    = pre_ms - press_time[i];
          // 뗄 때의 변화 하나는 정상이다 (누름 1 + 뗌 1 = 2). 그 위가 채터링.
          last_edges[i] = bounce_cnt[i] > 1 ? bounce_cnt[i] - 1 : 0;
        }
        changed = true;
      }
      any |= state[i];
    }

    gpio_put(LED_PIN, any ? 0 : 1);

    if (changed && connected)
    {
      drawScreen();
    }

    // 아무것도 안 눌리면 5초마다 살아 있다는 표시로 LED 를 잠깐 켠다
    if (any == false && pre_ms - beat_ms >= 5000)
    {
      beat_ms = pre_ms;
      gpio_put(LED_PIN, 0);
      sleep_ms(30);
      gpio_put(LED_PIN, 1);
    }
  }

  return 0;
}
