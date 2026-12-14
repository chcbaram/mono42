#include "module.h"


#ifdef _USE_HW_CLI


/*
 * cli — CDC 0 ("XIAO-C5 CLI") 의 CLI 스레드 (22)
 *
 * CDC 0 에는 CLI 만 둔다. 로그는 CDC 1 로 간다 (61 2절).
 * 포트가 새로 열리면(DTR) 프롬프트를 다시 찍어 준다.
 */


static bool cliModuleInit(void);
static void cliThread(void const *arg);

MODULE_DEF(cli)
{
  .name     = "cli",
  .priority = MODULE_PRI_NORMAL,
  .init     = cliModuleInit,
};




bool cliModuleInit(void)
{
  bool ret;

  cliOpen(HW_UART_CH_CLI, 115200);
  ret = threadCreate("cli", cliThread, NULL, _HW_DEF_THREAD_CLI_PRI, _HW_DEF_THREAD_CLI_STACK);
  return ret;
}

void cliThread(void const *arg)
{
  (void)arg;
  uint32_t open_cnt = cdcGetOpenCount(HW_CDC_CH_CLI);

  logPrintf("[OK] Thread Started : CLI\n");
  while (1)
  {
    // 포트가 새로 열렸으면 프롬프트를 보여 준다 (열기 전에 찍은 것은 버려졌다)
    if (cdcGetOpenCount(HW_CDC_CH_CLI) != open_cnt)
    {
      open_cnt = cdcGetOpenCount(HW_CDC_CH_CLI);
      delay(50);
      cliBegin();
    }
    cliMain();
    delay(1);
  }
}

#endif
