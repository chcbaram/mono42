#include "hw.h"


bool hwInit(void)
{
  bspInit();

#ifdef _USE_HW_CLI
  cliInit();
#endif

#ifdef _USE_HW_LOG
  // 로그는 버퍼에 쌓기만 한다. 보내기는 log 스레드 (ap.c) 가 CDC 1 이 열렸을 때.
  logInit();
#endif

#ifdef _USE_HW_THREAD
  threadInit();       // 스레드는 apInit 에서 등록하고 threadBegin() 이 한꺼번에 만든다
#endif

#ifdef _USE_HW_RESET
  resetInit();
#endif

#ifdef _USE_HW_UART
  uartInit();
#endif

#ifdef _USE_HW_CDC
  // CDC 두 채널을 uart 가상 채널로 꽂는다 (HW_UART_CH_CLI → CDC 0, HW_UART_CH_DATA → CDC 1)
  cdcInit();
#endif

#ifdef _USE_HW_USB
  usbInit();
#endif

#ifdef _USE_HW_LOG
  logOpen(HW_LOG_CH, 115200);
#endif

  logPrintf("\n[ Firmware Begin... ]\n");
  logPrintf("Booting..Name \t\t: %s\n", _DEF_BOARD_NAME);
  logPrintf("Booting..Ver  \t\t: %s\n", _DEF_FIRMWATRE_VERSION);
  logPrintf("Clk sys  \t\t: %d Hz\n", (int)clock_get_hz(clk_sys));
  logPrintf("Clk peri \t\t: %d Hz\n", (int)clock_get_hz(clk_peri));
  logPrintf("Clk usb  \t\t: %d Hz\n", (int)clock_get_hz(clk_usb));

#ifdef _USE_HW_RESET
  resetLog();
#endif

#ifdef _USE_HW_CLOCK
  clockInit();
#endif

#ifdef _USE_HW_FAULT
  faultInit();        // 지난 부팅의 폴트 기록이 있으면 부팅 로그에 찍는다
#endif

#ifdef _USE_HW_LED
  ledInit();
#endif

#ifdef _USE_HW_SWTIMER
  swtimerInit();
#endif

#ifdef _USE_HW_BUTTON
  buttonInit();       // swtimer 1 ms 틱을 쓰므로 swtimerInit() 뒤
#endif

#ifdef _USE_HW_FLASH
  flashInit();        // swtimer 핸들 (flash test) 을 받으므로 swtimerInit() 뒤
#endif

#ifdef _USE_HW_LOG
  // 여기까지가 부팅이다. 이후 로그는 boot 버퍼에 쌓지 않는다 (CLI `log boot` 로 본다).
  logBoot(false);
#endif

  return true;
}
