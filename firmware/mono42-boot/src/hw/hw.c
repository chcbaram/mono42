#include "hw.h"


/*
 * 부트로더 hwInit — 앱 (mono42-fw) 순서에서 RTOS · PSRAM · 주변장치를 뺐다 (41).
 * 클럭은 SDK 기본 (150 MHz) 그대로 둔다 — 앱이 자기 클럭을 다시 맞춘다.
 */
bool hwInit(void)
{
  cliInit();
  logInit();
  resetInit();
  uartInit();
  cdcInit();
  usbInit();
  logOpen(HW_LOG_CH, 115200);

  logPrintf("\n[ Bootloader Begin... ]\n");
  logPrintf("Booting..Name \t\t: %s\n", _DEF_BOARD_NAME);
  logPrintf("Booting..Ver  \t\t: %s\n", _DEF_FIRMWATRE_VERSION);
  logPrintf("Clk sys  \t\t: %d Hz\n", (int)clock_get_hz(clk_sys));

  resetLog();
  ledInit();
  swtimerInit();
  buttonInit();
  flashInit();
  st7305Init();

  return true;
}
