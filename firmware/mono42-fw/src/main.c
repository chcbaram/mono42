#include "main.h"


static void mainThread(void *arg);


/*
 * bspInit → osKernelInitialize → main 스레드: hwInit → apInit → apMain   (xiao · NUCLEO 와 같다, 26)
 *
 * main 스레드를 못 만들면 LED 로 알린다: 50 ms 켜고 끄기, 500 ms 켜고 끄기를 되풀이 (xiao 와 같다).
 */
int main(void)
{
  bspInit();

  osKernelInitialize();

  const osThreadAttr_t attr =
  {
    .name       = "main",
    .stack_size = _HW_DEF_THREAD_MAIN_STACK,
    .priority   = _HW_DEF_THREAD_MAIN_PRI,
  };
  if (osThreadNew(mainThread, NULL, &attr) == NULL)
  {
    ledInit();

    while (1)
    {
      ledOn(_DEF_LED1);
      delay(50);
      ledOff(_DEF_LED1);
      delay(50);
      ledOn(_DEF_LED1);
      delay(500);
      ledOff(_DEF_LED1);
      delay(500);
    }
  }

  osKernelStart();
  return 0;
}

void mainThread(void *arg)
{
  (void)arg;

  hwInit();
  apInit();
  apMain();
}
