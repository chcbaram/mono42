#include "ap.h"


void apInit(void)
{
  moduleInit();
}

// 할 일은 모듈의 스레드가 한다. 여기서 돌아가면 main 스레드가 끝난다 (Zephyr 에서는 정상)
void apMain(void)
{
}
