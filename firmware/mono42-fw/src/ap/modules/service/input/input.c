#include "input.h"
#include "module.h"
#include <stdio.h>
#include <string.h>


/*
 * input — 실제 버튼 | CLI 로 넣은 버튼 (52). 설명은 input.h
 */


static bool inputModuleInit(void);
#if CLI_USE(HW_BUTTON)
static void cliKey(cli_args_t *args);
static void cliHold(cli_args_t *args);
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




bool inputModuleInit(void)
{
#if CLI_USE(HW_BUTTON)
  cliAdd("key", cliKey);
  cliAdd("hold", cliHold);
#endif
  return true;
}

uint32_t inputGet(void)
{
  uint32_t mask = buttonGetData() | inj_hold;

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
