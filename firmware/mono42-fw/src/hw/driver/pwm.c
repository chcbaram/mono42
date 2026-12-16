/*
 * pwm.c — PWM 출력 (34). 지금은 진동 모터 한 채널
 *
 * 헤더는 공용 pwm.h (190 개 프로젝트 판) 그대로. 바탕은 rp2040_fw 의 pwm.c.
 *
 *   값은 0 ~ pwmGetMax() (255). 0 = 늘 Low, 255 = 늘 High.
 *   핀은 보드 헤더 MONO42_*_PIN, 채널 순서 = hw_def.h 의 PwmPinName_t.
 *   주파수는 부팅 클럭 (clk_sys) 기준이다. `clock set` 으로 클럭을 바꾸면 같이 바뀐다.
 *   여기는 시간을 모른다 — 얼마 동안 · 어떤 무늬로 켤지는 쓰는 쪽 (ap/modules/service/vibrator) 이 한다.
 */
#include "pwm.h"


#ifdef _USE_HW_PWM
#include "cli.h"
#include "hardware/pwm.h"
#include "hardware/clocks.h"


#define NAME_DEF(x)  x, #x
#define PWM_MAX      255

typedef struct
{
  uint32_t     pin;
  uint32_t     freq_hz;
  PwmPinName_t pin_name;
  const char  *p_name;
} pwm_tbl_t;


#if CLI_USE(HW_PWM)
static void cliPwm(cli_args_t *args);
#endif

static const pwm_tbl_t pwm_tbl[PWM_MAX_CH] =
{
  {MONO42_VIB_EN_PIN, 20000, NAME_DEF(PWM_VIB)},      // High = 진동. 20 kHz 는 모터 소리가 귀에 들리지 않게
};

static bool              is_init = false;
static volatile uint16_t pwm_data_tbl[PWM_MAX_CH];




bool pwmInit(void)
{
  for (int i = 0; i < PWM_MAX_CH; i++)
  {
    uint       slice = pwm_gpio_to_slice_num(pwm_tbl[i].pin);
    pwm_config c     = pwm_get_default_config();

    // wrap 을 254 로 두면 값 255 가 늘 High 다
    pwm_config_set_wrap(&c, PWM_MAX - 1);
    pwm_config_set_clkdiv(&c, (float)clock_get_hz(clk_sys) / (pwm_tbl[i].freq_hz * PWM_MAX));
    pwm_init(slice, &c, true);
    pwm_set_gpio_level(pwm_tbl[i].pin, 0);
    gpio_set_function(pwm_tbl[i].pin, GPIO_FUNC_PWM);
  }
  is_init = true;

  logPrintf("[OK] pwmInit()\n");

#if CLI_USE(HW_PWM)
  cliAdd("pwm", cliPwm);
#endif
  return true;
}

bool pwmIsInit(void)
{
  return is_init;
}

void pwmWrite(uint8_t ch, uint16_t pwm_data)
{
  if (!is_init || ch >= PWM_MAX_CH)
    return;

  pwm_data_tbl[ch] = cmin(pwm_data, PWM_MAX);
  pwm_set_gpio_level(pwm_tbl[ch].pin, pwm_data_tbl[ch]);
}

uint16_t pwmRead(uint8_t ch)
{
  return ch < PWM_MAX_CH ? pwm_data_tbl[ch] : 0;
}

uint16_t pwmGetMax(uint8_t ch)
{
  (void)ch;
  return PWM_MAX;
}




#if CLI_USE(HW_PWM)
void cliPwm(cli_args_t *args)
{
  bool ret = false;

  if (args->argc == 1 && args->isStr(0, "info"))
  {
    for (int i = 0; i < PWM_MAX_CH; i++)
      cliPrintf("%d  %-10s gpio %2d  %5d Hz  %3d / %d\n", i, pwm_tbl[i].p_name, (int)pwm_tbl[i].pin,
                (int)pwm_tbl[i].freq_hz, pwmRead(i), pwmGetMax(i));
    ret = true;
  }

  if (args->argc == 3 && args->isStr(0, "write"))
  {
    uint8_t  ch   = (uint8_t)args->getData(1);
    uint16_t data = (uint16_t)constrain(args->getData(2), 0, PWM_MAX);

    pwmWrite(ch, data);
    cliPrintf("pwm write %d : %d\n", ch, pwmRead(ch));
    ret = true;
  }

  if (!ret)
  {
    cliPrintf("pwm info\n");
    cliPrintf("pwm write ch[0~%d] 0~%d   (stays on until 0)\n", PWM_MAX_CH - 1, PWM_MAX);
  }
}
#endif

#endif
