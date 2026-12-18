#include "main.h"


/*
 * mono42-boot — bspInit → hwInit → apInit → apMain (RTOS 없음, 41)
 */
int main(void)
{
  bspInit();
  hwInit();
  apInit();
  apMain();
  return 0;
}
