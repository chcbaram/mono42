#include "hw.h"




bool hwInit(void)
{
  cliInit();
  logInit();
  threadInit();
  resetInit();
  clockInit();
  psramInit();
  mpoolInit();
  uartInit();
  cdcInit();
  usbInit();
  logOpen(HW_LOG_CH, 115200);

  logPrintf("\n[ Firmware Begin... ]\n");
  logPrintf("Booting..Name \t\t: %s\n", _DEF_BOARD_NAME);
  logPrintf("Booting..Ver  \t\t: %s\n", _DEF_FIRMWATRE_VERSION);
  logPrintf("Clk sys  \t\t: %d Hz\n", (int)clock_get_hz(clk_sys));
  logPrintf("Clk peri \t\t: %d Hz\n", (int)clock_get_hz(clk_peri));
  logPrintf("Clk usb  \t\t: %d Hz\n", (int)clock_get_hz(clk_usb));

  resetLog();
  faultInit();
  ledInit();
  gpioInit();
  pwmInit();
  i2cInit();
  swtimerInit();
  buttonInit();
  flashInit();
  factoryInit();
  fsInit();
  nvsInit();
  rtcInit();
  batteryInit();
  imuInit();
  i2sInit();
  sdInit();
  fatfsInit();
  st7305Init();
  touchInit();

  return true;
}
