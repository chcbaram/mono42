#include "module.h"


#ifdef _USE_HW_LOG


/*
 * log — 쌓인 로그를 CDC 1 로 보내는 스레드 (22)
 *
 * logPrintf() 는 버퍼에 넣고 이 스레드를 깨우기만 한다 (부르는 쪽은 막히지 않는다).
 * 깨어나면 CDC 1 이 열려 있을 때 LOG 패킷으로 내보낸다.
 * 그 전에 찍은 로그(부팅 로그)는 버퍼에 남아 있다가 이 스레드가 보낸다.
 * 포트가 나중에 열려도 쌓인 것을 보내도록 100 ms 마다 한 번은 스스로 깬다.
 *
 * main 루프와 떼어 두었으므로 main 이 delay 중이어도 로그가 나가고,
 * CDC 1 이 막혀도 main 루프는 멈추지 않는다.
 */


static bool logModuleInit(void);
static void logThread(void const *arg);

MODULE_DEF(log)
{
  .name     = "log",
  .priority = MODULE_PRI_1,
  .init     = logModuleInit,
};

bool logModuleInit(void)
{
  return threadCreate("log", logThread, NULL, _HW_DEF_THREAD_LOG_PRI, _HW_DEF_THREAD_LOG_STACK);
}

void logThread(void const *arg)
{
  (void)arg;

  logPrintf("[OK] Thread Started : LOG\n");

  while (1)
  {
    logWait(100);
    logUpdate();
  }
}

#endif
