#ifndef HW_DEF_H_
#define HW_DEF_H_


#include "bsp.h"


/*
 * mono42-boot — 전용 부트로더 (41, 2026-12-18)
 *
 * RTOS 없이 한 루프로 돈다 (apMain → moduleUpdate). 앱 (mono42-fw) 에서 복사해 온 드라이버를 쓴다.
 * 자리는 플래시 0x000000 ~ 0x03FFFF (256 KB, 02-memory-map). 넘으면 링크가 멈춘다 (bsp/ldscript).
 */

// B<YYMMDD>R<n> — 앱 (V…) 과 구분한다 (xiao 와 같다)
#define _DEF_FIRMWATRE_VERSION    "B261219R2"
#define _DEF_BOARD_NAME           "MONO42-BOOT"
#define _DEF_BOARD_MODEL          "MONO42"
#define _DEF_DEV_MODE             HW_DEV_MODE_BOOT
#define _DEF_UF2_FAMILY_ID        0xE48BFF57U         // RP2350 absolute (mkapp.py · mkasset.py)


// 설정값 없는 기능 (한 줄)
#define _USE_HW_RESET                                 // 리셋 원인 (앱과 같은 드라이버)

//-- LED
#define _USE_HW_LED
#define      HW_LED_MAX_CH          1                 // LED4 (GPIO1, active-low)

//-- BUTTON — 앱과 같은 순서 (ButtonPinName_t)
#define _USE_HW_BUTTON
#define      HW_BUTTON_MAX_CH       BUTTON_PIN_MAX

//-- FLASH (내장 QSPI NOR W25Q128). 주소는 플래시 오프셋
#define _USE_HW_FLASH
#define      HW_FLASH_SIZE          (16*1024*1024)
#define      HW_FLASH_SECTOR_SIZE   4096
#define      HW_FLASH_PAGE_SIZE     256
#define      HW_FLASH_USER_BEGIN    0xF80000          // 앱과 같다 (53 에서 512 KB). 부트로더는 앱 · 자산 자리도 쓴다 (flash.c, 43)
#define      HW_FLASH_USER_SIZE     (MONO42_FLASH_FACTORY_OFS - HW_FLASH_USER_BEGIN)   // 끝 4 KB 는 공장 설정 (66)
#define      HW_FLASH_TEST_ADDR     (MONO42_FLASH_ASSET_OFS - 0x1000)   // 슬롯 맨 끝 4 KB (66 에서 0xFFF000 → 여기)

//-- ST7305 — 4.2" RLCD 400x300 1비트 (앱과 같은 드라이버)
#define _USE_HW_ST7305
#define      HW_ST7305_WIDTH        400
#define      HW_ST7305_HEIGHT       300
#define      HW_ST7305_SPI_HZ       25000000

//-- SWTIMER — 버튼 1 ms 스캔
#define _USE_HW_SWTIMER
#define      HW_SWTIMER_MAX_CH      4

//-- USB — VID 는 앱과 같고 PID 만 다르다 (앱 0x4D42, 00-context)
#define _USE_HW_USB
#define      HW_USB_VID             0xCAFE
#define      HW_USB_PID             0x4D43

#define _USE_HW_CDC
#define      HW_CDC_MAX_CH          2
#define      HW_CDC_CH_CLI          0                 // CDC 0 : CLI
#define      HW_CDC_CH_DATA         1                 // CDC 1 : 로그 · 패킷 (43)

//-- UART (가상 채널, cdc.c 가 꽂는다)
#define _USE_HW_UART
#define      HW_UART_MAX_CH         2
#define      HW_UART_CH_CLI         _DEF_UART1
#define      HW_UART_CH_DATA        _DEF_UART2

//-- CMD — CDC 1 패킷 (43). 로그 (LOG 패킷) 와 같은 채널
#define _USE_HW_CMD
#define      HW_CMD_UART_CH         HW_UART_CH_DATA
#define      HW_CMD_MAX_DATA_LENGTH (4096 + 4)        // FW_WRITE [offset 4][data 4096]

//-- CLI
#define _USE_HW_CLI
#define      HW_CLI_CMD_LIST_MAX    24
#define      HW_CLI_CMD_NAME_MAX    16
#define      HW_CLI_LINE_HIS_MAX    4
#define      HW_CLI_LINE_BUF_MAX    64

//-- LOG — CDC 1 로 LOG 패킷 (앱과 같다)
#define _USE_HW_LOG
#define      HW_LOG_CH              HW_UART_CH_DATA
#define      HW_LOG_BOOT_BUF_MAX    1024
#define      HW_LOG_LIST_BUF_MAX    1024
#define      HW_LOG_PEND_BUF_MAX    2048


//-- CLI 명령 on/off
#define _USE_CLI_HW_RESET           1
#define _USE_CLI_HW_LED             1
#define _USE_CLI_HW_USB             1
#define _USE_CLI_HW_UART            1
#define _USE_CLI_HW_LOG             1
#define _USE_CLI_HW_BUTTON          1
#define _USE_CLI_HW_FLASH           1
#define _USE_CLI_HW_ST7305          1


// 버튼 채널 = 앱과 같다 (up down left right a b start select)
typedef enum
{
  BTN_UP,
  BTN_DOWN,
  BTN_LEFT,
  BTN_RIGHT,
  BTN_A,
  BTN_B,
  BTN_START,
  BTN_SELECT,

  BUTTON_PIN_MAX
} ButtonPinName_t;


#endif
