#include "bsp.h"


bool bspInit(void)
{
  return true;
}

void delay(uint32_t ms)
{
  if (ms > 0)
    k_msleep(ms);
}

uint32_t millis(void)
{
  return k_uptime_get_32();
}

uint32_t micros(void)
{
  return k_cyc_to_us_floor32(k_cycle_get_32());
}
