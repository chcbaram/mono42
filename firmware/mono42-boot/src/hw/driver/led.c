#include "led.h"
#include "cli.h"


#ifdef _USE_HW_LED


/*
 * LED — LED4 (GPIO1). +3V3 - LED - 470R - GPIO 이라 Low 면 켜진다 (docs/01-board.md).
 */
typedef struct
{
  uint    pin;
  uint8_t on_state;
} led_tbl_t;


#if CLI_USE(HW_LED)
static void cliCmd(cli_args_t *args);
#endif

static const led_tbl_t led_tbl[LED_MAX_CH] =
{
  {MONO42_LED_PIN, _DEF_LOW},
};




bool ledInit(void)
{
  for (int i = 0; i < LED_MAX_CH; i++)
  {
    gpio_init(led_tbl[i].pin);
    gpio_set_dir(led_tbl[i].pin, GPIO_OUT);
    ledOff(i);
  }

#if CLI_USE(HW_LED)
  cliAdd("led", cliCmd);
#endif
  return true;
}

void ledOn(uint8_t ch)
{
  if (ch >= LED_MAX_CH) return;
  gpio_put(led_tbl[ch].pin, led_tbl[ch].on_state);
}

void ledOff(uint8_t ch)
{
  if (ch >= LED_MAX_CH) return;
  gpio_put(led_tbl[ch].pin, !led_tbl[ch].on_state);
}

void ledToggle(uint8_t ch)
{
  if (ch >= LED_MAX_CH) return;
  gpio_xor_mask64(1ull << led_tbl[ch].pin);
}


#if CLI_USE(HW_LED)
void cliCmd(cli_args_t *args)
{
  bool ret = false;


  if (args->argc == 2 && args->isStr(0, "on"))
  {
    uint8_t ch = constrain(args->getData(1), 1, LED_MAX_CH) - 1;
    ledOn(ch);
    ret = true;
  }

  if (args->argc == 2 && args->isStr(0, "off"))
  {
    uint8_t ch = constrain(args->getData(1), 1, LED_MAX_CH) - 1;
    ledOff(ch);
    ret = true;
  }

  if (args->argc == 3 && args->isStr(0, "toggle"))
  {
    uint8_t  ch      = constrain(args->getData(1), 1, LED_MAX_CH) - 1;
    uint32_t toggle_time = args->getData(2);

    while (cliKeepLoop())
    {
      ledToggle(ch);
      delay(toggle_time);
    }
    ret = true;
  }

  if (ret == false)
  {
    cliPrintf("led on ch[1~%d]\n", LED_MAX_CH);
    cliPrintf("led off ch[1~%d]\n", LED_MAX_CH);
    cliPrintf("led toggle ch[1~%d] time_ms\n", LED_MAX_CH);
  }
}
#endif

#endif
