#include "hw.h"
#include "ap.h"


int main(void)
{
  bspInit();
  hwInit();
  apInit();
  apMain();
  return 0;
}
