#include "hw.h"


bool hwInit(void)
{
  cliInit();
  logInit();
  uartInit();
  logOpen(HW_LOG_CH, 115200);

  logPrintf("\r\n[ Firmware Begin... ]\r\n");
  logPrintf("Booting..Name \t\t: %s\r\n", _DEF_BOARD_NAME);
  logPrintf("Booting..Ver  \t\t: %s\r\n", _DEF_FIRMWATRE_VERSION);
  return true;
}
