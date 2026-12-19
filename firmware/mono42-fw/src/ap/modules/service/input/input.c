#include "input.h"
#include "module.h"
#include "touch.h"
#include "imu.h"
#include <stdio.h>
#include <string.h>


/*
 * input — 실제 버튼 | CLI 로 넣은 버튼 (52). 설명은 input.h
 */


static bool inputModuleInit(void);
#if CLI_USE(HW_BUTTON)
static void cliKey(cli_args_t *args);
static void cliHold(cli_args_t *args);
static void cliInput(cli_args_t *args);
#endif

MODULE_DEF(input)
{
  .name     = "input",
  .priority = MODULE_PRI_NORMAL,
  .init     = inputModuleInit,
};

static const char *const names[BUTTON_PIN_MAX] = {"up", "down", "left", "right", "a", "b", "start", "select"};

static volatile uint32_t inj_hold  = 0;         // hold — 풀 때까지
static volatile uint32_t inj_key   = 0;         // key — inj_until 까지
static volatile uint32_t inj_until = 0;
static volatile bool     is_grab   = false;     // 컨트롤러 모드: 실제 입력을 런처 · 게임에 넣지 않는다
static input_dev_t       last_dev;              // 터치를 뗐을 때 마지막 자리




bool inputModuleInit(void)
{
#if CLI_USE(HW_BUTTON)
  cliAdd("key", cliKey);
  cliAdd("hold", cliHold);
  cliAdd("input", cliInput);
#endif
  return true;
}

uint32_t inputGet(void)
{
  uint32_t mask = (is_grab ? 0 : buttonGetData()) | inj_hold;

  if ((int32_t)(inj_until - millis()) > 0)
    mask |= inj_key;
  return mask;
}

void inputKey(uint32_t mask, uint32_t ms)
{
  inj_key   = mask;
  inj_until = millis() + ms;
}

void inputHold(uint32_t mask)
{
  inj_hold = mask;
}

uint32_t inputGetHold(void)
{
  return inj_hold;
}

const char *inputName(uint8_t btn)
{
  return btn < BUTTON_PIN_MAX ? names[btn] : "?";
}

bool inputReadDevice(input_dev_t *p)
{
  touch_info_t ti;
  imu_raw_t    raw;
  imu_config_t cfg;

  *p         = last_dev;
  p->buttons = (uint8_t)buttonGetData();
  if (touchGetInfo(&ti))                        // 실패하면 앞 값 그대로 (34)
  {
    p->touch_down = ti.count > 0;
    if (p->touch_down)
    {
      p->touch_x = (int16_t)ti.point[0].x;
      p->touch_y = (int16_t)ti.point[0].y;
    }
  }
  p->tilt_ok = imuRead(&raw);
  if (p->tilt_ok)
  {
    imuGetConfig(&cfg);
    p->tilt[0] = (int16_t)((int)(raw.acc[MONO42_TILT_X_AXIS] * cfg.acc_scale * 1000.0f) * MONO42_TILT_X_SIGN);
    p->tilt[1] = (int16_t)((int)(raw.acc[MONO42_TILT_Y_AXIS] * cfg.acc_scale * 1000.0f) * MONO42_TILT_Y_SIGN);
    p->tilt[2] = (int16_t)((int)(raw.acc[MONO42_TILT_Z_AXIS] * cfg.acc_scale * 1000.0f) * MONO42_TILT_Z_SIGN);
  }
  last_dev = *p;
  return true;
}

void inputSetGrab(bool grab)
{
  if (grab != is_grab)
    logPrintf("[OK] input grab %s\n", grab ? "on" : "off");
  is_grab = grab;
}

bool inputIsGrab(void)
{
  return is_grab;
}




#if CLI_USE(HW_BUTTON)
// 이름을 + 로 잇는다 (a+right). none = 아무것도
static bool parseMask(const char *str, uint32_t *p_mask)
{
  char  buf[64];
  char *tok, *save;

  *p_mask = 0;
  snprintf(buf, sizeof(buf), "%s", str);
  for (tok = strtok_r(buf, "+", &save); tok != NULL; tok = strtok_r(NULL, "+", &save))
  {
    int k;

    if (strcmp(tok, "none") == 0)
      continue;
    for (k = 0; k < BUTTON_PIN_MAX; k++)
    {
      if (strcmp(tok, names[k]) == 0)
        break;
    }
    if (k == BUTTON_PIN_MAX)
    {
      cliPrintf("no button: %s (up down left right a b start select none)\n", tok);
      return false;
    }
    *p_mask |= 1 << k;
  }
  return true;
}

void cliKey(cli_args_t *args)
{
  uint32_t mask;

  if (args->argc < 1 || !parseMask(args->getStr(0), &mask))
  {
    cliPrintf("key a+right [ms] : press for ms (default 100)\n");
    return;
  }
  inputKey(mask, args->argc >= 2 ? args->getData(1) : 100);
  cliPrintf("key 0x%02X\n", (int)mask);
}

void cliInput(cli_args_t *args)
{
  input_dev_t d;
  uint32_t    t0;

  if (args->argc == 2 && args->isStr(0, "grab"))
    inputSetGrab(args->isStr(1, "on"));
  t0 = micros();
  inputReadDevice(&d);
  t0 = micros() - t0;
  cliPrintf("buttons : 0x%02X, grab %s\n", d.buttons, is_grab ? "on" : "off");
  cliPrintf("touch   : %s %d,%d\n", d.touch_down ? "down" : "up", d.touch_x, d.touch_y);
  cliPrintf("tilt    : %s %d %d %d mg\n", d.tilt_ok ? "OK" : "FAIL", d.tilt[0], d.tilt[1], d.tilt[2]);
  cliPrintf("read    : %d us\n", (int)t0);
  if (args->argc == 0)
    cliPrintf("input grab on|off : device input not given to launcher / game\n");
}

void cliHold(cli_args_t *args)
{
  uint32_t mask;

  if (args->argc < 1 || !parseMask(args->getStr(0), &mask))
  {
    cliPrintf("hold left|a+up|none : press until released\n");
    return;
  }
  inputHold(mask);
  cliPrintf("hold 0x%02X\n", (int)mask);
}
#endif
