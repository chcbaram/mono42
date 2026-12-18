#include "main.h"


/*
 * mono42-boot — bootUp → bspInit → hwInit → apInit → apMain (RTOS 없음, 41)
 *
 * bootUp() 은 아무것도 켜기 전에 앱 TAG 를 보고, 머물 까닭이 없으면 바로 앱으로 점프한다 (42).
 * USB · LCD 를 켜지 않으니 앱이 깨끗한 상태에서 시작하고 부팅도 늦어지지 않는다.
 */
#include "boot/boot.h"


int main(void)
{
  bootUp();

  bspInit();
  hwInit();
  apInit();
  apMain();
  return 0;
}
