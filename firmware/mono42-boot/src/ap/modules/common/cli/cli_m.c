#include "module.h"


#ifdef _USE_HW_CLI


/*
 * cli — CDC 0 의 CLI (부트로더: update 로 돈다, 41)
 *
 * 포트가 새로 열리면(DTR) 50 ms 뒤 프롬프트를 다시 찍어 준다 (열기 전에 찍은 것은 버려졌다).
 */


static bool cliModuleInit(void);
static void cliModuleUpdate(void const *arg);

MODULE_DEF(cli)
{
  .name     = "cli",
  .priority = MODULE_PRI_NORMAL,
  .init     = cliModuleInit,
  .update   = cliModuleUpdate,
};

static uint32_t open_cnt  = 0;
static uint32_t open_time = 0;
static bool     is_wait   = false;




bool cliModuleInit(void)
{
  open_cnt = cdcGetOpenCount(HW_CDC_CH_CLI);
  return cliOpen(HW_UART_CH_CLI, 115200);
}

void cliModuleUpdate(void const *arg)
{
  (void)arg;

  if (cdcGetOpenCount(HW_CDC_CH_CLI) != open_cnt)
  {
    open_cnt  = cdcGetOpenCount(HW_CDC_CH_CLI);
    open_time = millis();
    is_wait   = true;
  }
  if (is_wait)
  {
    if (millis() - open_time < 50)
      return;
    is_wait = false;
    cliBegin();
  }
  cliMain();
}

#endif
