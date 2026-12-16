/*
 * gpio.c — 일반 핀 (31)
 *
 * 헤더는 공용 gpio.h (rp2040_fw 판, uint8_t) 그대로. 핀 번호는 보드 헤더 MONO42_*_PIN.
 * 다른 드라이버 (버튼 · LCD · SPI · I2C · I2S · SD …) 가 쓰는 핀은 넣지 않는다.
 * 채널 순서 = hw_def.h 의 GpioPinName_t.
 *
 * 출력 초기값 (★ 극성은 회로도로 확인 필요 — 31-lcd.md)
 *   VIB_EN Low (진동 꺼짐), AMP_SD_MODE Low (MAX98357A 셧다운),
 *   TP_RST · BLE_RST High (Low 가 리셋이라고 보고 풀어 둔다)
 *
 * CLI `gpio all` 은 표와 상관없이 48 핀 전체의 기능 · 방향 · 레벨 · 풀을 레지스터에서 읽는다.
 */
#include "gpio.h"
#include "cli.h"


#ifdef _USE_HW_GPIO

// enum 이름을 그대로 CLI 이름으로 쓴다 (다른 baram 보드와 같은 방식)
#define NAME_DEF(x)  x, #x

typedef struct
{
  uint32_t      pin;
  uint8_t       mode;
  uint8_t       on_state;
  uint8_t       off_state;
  uint8_t       init_value;
  GpioPinName_t pin_name;
  const char   *p_name;
} gpio_tbl_t;


static const gpio_tbl_t gpio_tbl[GPIO_MAX_CH] =
{
  {MONO42_SD_CD_PIN,       _DEF_INPUT,  _DEF_HIGH, _DEF_LOW, _DEF_LOW,  NAME_DEF(SD_CD)      },
  {MONO42_VBUS_DET_PIN,    _DEF_INPUT,  _DEF_HIGH, _DEF_LOW, _DEF_LOW,  NAME_DEF(VBUS_DET)   },
  {MONO42_CHG_STAT_PIN,    _DEF_INPUT,  _DEF_HIGH, _DEF_LOW, _DEF_LOW,  NAME_DEF(CHG_STAT)   },
  {MONO42_TP_INT_PIN,      _DEF_INPUT,  _DEF_HIGH, _DEF_LOW, _DEF_LOW,  NAME_DEF(TP_INT)     },
  {MONO42_IMU_INT1_PIN,    _DEF_INPUT,  _DEF_HIGH, _DEF_LOW, _DEF_LOW,  NAME_DEF(IMU_INT1)   },
  {MONO42_RTC_INT_PIN,     _DEF_INPUT,  _DEF_HIGH, _DEF_LOW, _DEF_LOW,  NAME_DEF(RTC_INT)    },
  {MONO42_BLE_IRQ_PIN,     _DEF_INPUT,  _DEF_HIGH, _DEF_LOW, _DEF_LOW,  NAME_DEF(BLE_IRQ)    },
  {MONO42_VIB_EN_PIN,      _DEF_OUTPUT, _DEF_HIGH, _DEF_LOW, _DEF_LOW,  NAME_DEF(VIB_EN)     },
  {MONO42_AMP_SD_MODE_PIN, _DEF_OUTPUT, _DEF_HIGH, _DEF_LOW, _DEF_LOW,  NAME_DEF(AMP_SD_MODE)},
  {MONO42_TP_RST_PIN,      _DEF_OUTPUT, _DEF_HIGH, _DEF_LOW, _DEF_HIGH, NAME_DEF(TP_RST)     },
  {MONO42_BLE_RST_PIN,     _DEF_OUTPUT, _DEF_HIGH, _DEF_LOW, _DEF_HIGH, NAME_DEF(BLE_RST)    },
};


#if CLI_USE(HW_GPIO)
static void cliGpio(cli_args_t *args);
#endif



bool gpioInit(void)
{
  bool ret = true;

  for (int i = 0; i < GPIO_MAX_CH; i++)
  {
    assert(i == (int)gpio_tbl[i].pin_name);         // 표 순서 = enum 순서
    gpio_init(gpio_tbl[i].pin);
    if (gpio_tbl[i].mode & _DEF_OUTPUT)
    {
      gpioPinWrite(i, gpio_tbl[i].init_value);      // 방향을 바꾸기 전에 값부터
    }
    gpioPinMode(i, gpio_tbl[i].mode);
  }

  logPrintf("[OK] gpioInit()\n");

#if CLI_USE(HW_GPIO)
  cliAdd("gpio", cliGpio);
#endif
  return ret;
}

bool gpioPinMode(uint8_t ch, uint8_t mode)
{
  if (ch >= GPIO_MAX_CH)
  {
    return false;
  }

  uint32_t pin = gpio_tbl[ch].pin;

  switch (mode)
  {
    case _DEF_INPUT:
      gpio_disable_pulls(pin);
      gpio_set_dir(pin, GPIO_IN);
      break;

    case _DEF_INPUT_PULLUP:
      gpio_pull_up(pin);
      gpio_set_dir(pin, GPIO_IN);
      break;

    case _DEF_INPUT_PULLDOWN:
      gpio_pull_down(pin);
      gpio_set_dir(pin, GPIO_IN);
      break;

    case _DEF_OUTPUT:
      gpio_disable_pulls(pin);
      gpio_set_dir(pin, GPIO_OUT);
      break;

    case _DEF_OUTPUT_PULLUP:
      gpio_pull_up(pin);
      gpio_set_dir(pin, GPIO_OUT);
      break;

    case _DEF_OUTPUT_PULLDOWN:
      gpio_pull_down(pin);
      gpio_set_dir(pin, GPIO_OUT);
      break;

    default:
      return false;
  }
  return true;
}

void gpioPinWrite(uint8_t ch, uint8_t value)
{
  if (ch >= GPIO_MAX_CH)
  {
    return;
  }
  gpio_put(gpio_tbl[ch].pin, value ? gpio_tbl[ch].on_state : gpio_tbl[ch].off_state);
}

uint8_t gpioPinRead(uint8_t ch)
{
  if (ch >= GPIO_MAX_CH)
  {
    return _DEF_LOW;
  }
  return gpio_get(gpio_tbl[ch].pin) ? _DEF_HIGH : _DEF_LOW;
}

void gpioPinToggle(uint8_t ch)
{
  if (ch >= GPIO_MAX_CH)
  {
    return;
  }
  gpio_xor_mask64(1ULL << gpio_tbl[ch].pin);
}




#if CLI_USE(HW_GPIO)
static const char *funcName(uint32_t func)
{
  switch (func)
  {
    case GPIO_FUNC_HSTX:     return "HSTX";
    case GPIO_FUNC_SPI:      return "SPI";
    case GPIO_FUNC_UART:     return "UART";
    case GPIO_FUNC_I2C:      return "I2C";
    case GPIO_FUNC_PWM:      return "PWM";
    case GPIO_FUNC_SIO:      return "SIO";
    case GPIO_FUNC_PIO0:     return "PIO0";
    case GPIO_FUNC_PIO1:     return "PIO1";
    case GPIO_FUNC_PIO2:     return "PIO2";
    case GPIO_FUNC_XIP_CS1:  return "XIP";
    case GPIO_FUNC_USB:      return "USB";
    case GPIO_FUNC_UART_AUX: return "UARTX";
    case GPIO_FUNC_NULL:     return "-";
    default:                 return "?";
  }
}

void cliGpio(cli_args_t *args)
{
  bool ret = false;

  if (args->argc == 1 && args->isStr(0, "info"))
  {
    for (int i = 0; i < GPIO_MAX_CH; i++)
    {
      cliPrintf("%2d  %-12s gpio %2d  %-3s  %d\n", i, gpio_tbl[i].p_name, (int)gpio_tbl[i].pin,
                (gpio_tbl[i].mode & _DEF_OUTPUT) ? "out" : "in", gpioPinRead(i));
    }
    ret = true;
  }

  if (args->argc == 1 && args->isStr(0, "show"))
  {
    for (int i = 0; i < GPIO_MAX_CH; i++)
    {
      cliPrintf("%d:%s ", i, gpio_tbl[i].p_name);
    }
    cliPrintf("\n");
    while (cliKeepLoop())
    {
      for (int i = 0; i < GPIO_MAX_CH; i++)
      {
        cliPrintf("%d", gpioPinRead(i));
      }
      cliPrintf("\r");
      delay(100);
    }
    cliPrintf("\n");
    ret = true;
  }

  if (args->argc == 1 && args->isStr(0, "all"))
  {
    cliPrintf("pin  func   dir  lvl  pull\n");
    for (uint32_t pin = 0; pin < NUM_BANK0_GPIOS; pin++)
    {
      bool up = gpio_is_pulled_up(pin);
      bool dn = gpio_is_pulled_down(pin);
      cliPrintf("%2d   %-5s  %-3s  %d    %s\n", (int)pin, funcName(gpio_get_function(pin)),
                gpio_get_dir(pin) ? "out" : "in", gpio_get(pin), up ? "up" : (dn ? "down" : "-"));
    }
    ret = true;
  }

  if (args->argc == 2 && args->isStr(0, "read"))
  {
    uint8_t ch = (uint8_t)args->getData(1);

    while (cliKeepLoop())
    {
      cliPrintf("gpio read %d : %d\n", ch, gpioPinRead(ch));
      delay(100);
    }
    ret = true;
  }

  if (args->argc == 3 && args->isStr(0, "write"))
  {
    uint8_t ch   = (uint8_t)args->getData(1);
    uint8_t data = (uint8_t)args->getData(2);

    gpioPinWrite(ch, data);
    cliPrintf("gpio write %d : %d\n", ch, data);
    ret = true;
  }

  if (!ret)
  {
    cliPrintf("gpio info\n");
    cliPrintf("gpio show\n");
    cliPrintf("gpio all\n");
    cliPrintf("gpio read ch[0~%d]\n", GPIO_MAX_CH - 1);
    cliPrintf("gpio write ch[0~%d] 0:1\n", GPIO_MAX_CH - 1);
  }
}
#endif


#endif
