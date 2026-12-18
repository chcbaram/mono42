#include "module.h"


#ifdef _USE_HW_LOG


/*
 * log — 쌓인 로그를 CDC 1 로 보낸다 (부트로더: update 로 돈다, 41)
 *
 * CDC 1 이 새로 열리면 50 ms 기다린 뒤 보낸다. pyserial 은 DTR 을 올린 다음 받기 버퍼를 비우므로
 * 열리자마자 보낸 부팅 로그가 사라진다 (xiao 41 R2 에서 겪은 것).
 */


static void logModuleUpdate(void const *arg);

MODULE_DEF(log)
{
  .name     = "log",
  .priority = MODULE_PRI_1,
  .update   = logModuleUpdate,
};

static uint32_t open_cnt  = 0;
static uint32_t open_time = 0;




void logModuleUpdate(void const *arg)
{
  (void)arg;

  if (cdcGetOpenCount(HW_CDC_CH_DATA) != open_cnt)
  {
    open_cnt  = cdcGetOpenCount(HW_CDC_CH_DATA);
    open_time = millis();
  }
  if (millis() - open_time < 50)
    return;
  logUpdate();
}

#endif
