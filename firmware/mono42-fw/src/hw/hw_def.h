#ifndef HW_DEF_H_
#define HW_DEF_H_


#include "bsp.h"


// V<YYMMDD>R<n> — 날짜가 바뀌면 R1 부터 (다른 baram 프로젝트 관례).
// ★ 펌웨어를 바꾸면 여기도 올린다. 부팅 로그와 CLI 가 이 값을 보여준다.
#define _DEF_FIRMWATRE_VERSION    "V261224R11"
#define _DEF_BOARD_NAME           "MONO42-FW"
#define _DEF_BOARD_MODEL          "MONO42"
#define _DEF_DEV_MODE             HW_DEV_MODE_APP
#define _DEF_UF2_FAMILY_ID        0xE48BFF57U         // RP2350 absolute (mkapp.py · mkasset.py)


// 스레드 우선순위 · 스택 (26, xiao 와 같은 자리)
#define _HW_DEF_THREAD_MAIN_PRI         osPriorityNormal
#define _HW_DEF_THREAD_MAIN_STACK       (2*1024)
#define _HW_DEF_THREAD_CLI_PRI          osPriorityNormal
#define _HW_DEF_THREAD_CLI_STACK        (3*1024)               // 61: 4 KB 중 최대 ~0.9 KB 써서 줄였다
#define _HW_DEF_THREAD_USB_PRI          osPriorityAboveNormal
#define _HW_DEF_THREAD_USB_STACK        (1*1024)               // 61: 최대 360 B
#define _HW_DEF_THREAD_LOG_PRI          osPriorityBelowNormal
#define _HW_DEF_THREAD_LOG_STACK        (1536)
#define _HW_DEF_THREAD_CMD_PRI          osPriorityNormal        // CDC 1 패킷 (43)
#define _HW_DEF_THREAD_CMD_STACK        (3*1024)               // 61 파일 명령 (FatFs) 때문에 2 → 3 KB
#define _HW_DEF_THREAD_VIBRATOR_PRI     osPriorityAboveNormal   // 화면을 그리는 main 보다 먼저 — 진동 길이가 늘어나지 않게 (34)
#define _HW_DEF_THREAD_VIBRATOR_STACK   (1*1024)
#define _HW_DEF_THREAD_STORAGE_PRI      osPriorityBelowNormal   // 카드를 붙이고 떼기만 한다 (32)
#define _HW_DEF_THREAD_STORAGE_STACK    (1536)                 // 61: 최대 504 B
#define _HW_DEF_THREAD_RF_PRI           osPriorityAboveNormal   // 무선 모듈 (35). SD 쓰기 · 화면에 밀리지 않게 — cmd 스레드에 얹지 않은 까닭
#define _HW_DEF_THREAD_RF_STACK         (1536)
#define _HW_DEF_THREAD_M42_PRI          osPriorityNormal        // 코어 1 에 묶인다 (50)
#define _HW_DEF_THREAD_M42_STACK        (16*1024)               // Lua · 런타임


// 설정값 없는 기능 (한 줄)
#define _USE_HW_RTOS                                  // FreeRTOS V11.3.3 SMP (코어 2), API 는 CMSIS-RTOS2 (26)
#define _USE_HW_RESET                                 // 리셋 원인 (20)
#define _USE_HW_FAULT                                 // HardFault · panic · assert 를 RAM 에 기록하고 리셋 (23)
#define _USE_HW_PSRAM                                 // APS6404L 8 MB, QMI 창 1 = 0x11000000. 켜기는 SDK (main 전) (30)
#define _USE_HW_MEM                                   // 공용 mem.h — PSRAM 범용 힙 TLSF, psramInit() 이 memInit() (30)

#define _USE_HW_SD                                    // microSD 4비트 (PIO1 · DMA 14, 15 · DMA_IRQ_2), 설정은 sdio_rp2350_config.h (32)
#define _USE_HW_FATFS                                 // FatFs R0.15, 설정은 lib/fatfs/ffconf.h (32)

#define _USE_HW_SWD                                   // SWD 호스트 — 무선 모듈 굽기 (35)
#define      HW_SWD_HALF_CYCLES     60                // 반 클럭 (300 MHz 에서 0.2 us → 2 MHz 안팎)

#define _USE_HW_RF_UART                               // 무선 모듈 UART0, 1 Mbps RTS/CTS (35)
#define      HW_RF_UART_RX_LEN      512               // 2 의 거듭제곱. 인터럽트가 쓰므로 SRAM

#define _USE_HW_NVS                                   // 이름으로 찾는 설정 저장, 공용 nvs.h (36)


//-- THREAD (26)
//
#define _USE_HW_THREAD
#define      HW_THREAD_MAX_CNT      16

//-- CLOCK (25)
//
// 부팅은 HW_CLOCK_BOOT_MHZ. CLI `clock set` 은 시험용 (docs/25-clock.md).
#define _USE_HW_CLOCK
#define      HW_CLOCK_BOOT_MHZ      300               // 부팅 클럭 (2026-12-15 결정, 00-context). 34 전류 측정 뒤 다시 본다
#define      HW_CLOCK_FLASH_MAX_HZ  100000000         // 플래시 SCK 상한 (W25Q128JV 는 133 MHz)
#define      HW_CLOCK_PERI_MAX_HZ   150000000         // clk_peri 상한 — 넘으면 clk_sys 를 나눈다

//-- LED
//
#define _USE_HW_LED
#define      HW_LED_MAX_CH          1                 // LED4 (GPIO1, active-low)

//-- BUTTON
//
// 8개, 누르면 Low. 1 ms 스캔 · 10 ms 디바운스 (swtimer 틱). 순서는 아래 ButtonPinName_t.
#define _USE_HW_BUTTON
#define      HW_BUTTON_MAX_CH       BUTTON_PIN_MAX

//-- FLASH (내장 QSPI NOR W25Q128)
//
// 주소는 플래시 오프셋 (XIP 주소 아님). 쓸 수 있는 곳은 user 영역뿐 (docs/24-flash.md).
#define _USE_HW_FLASH
#define      HW_FLASH_SIZE          (16*1024*1024)
#define      HW_FLASH_SECTOR_SIZE   4096              // 지우기 단위
#define      HW_FLASH_PAGE_SIZE     256               // 쓰기 단위
#define      HW_FLASH_USER_BEGIN    0xF80000          // 맨 끝 512 KB 에서 공장 설정 4 KB 를 뺀 것 — 설정 · 게임 저장 (53 에서 64 → 512 KB)
#define      HW_FLASH_USER_SIZE     (MONO42_FLASH_FACTORY_OFS - HW_FLASH_USER_BEGIN)
#define      HW_FLASH_GAME_BEGIN    MONO42_FLASH_GAME_OFS         // 게임 영역 — 플래시 설치 게임 (64, m42_store)
#define      HW_FLASH_GAME_SIZE     (MONO42_FLASH_NVS_OFS - MONO42_FLASH_GAME_OFS)         // 7552 KB (0xF80000 까지)
#define      HW_FLASH_SLOT_BEGIN    MONO42_FLASH_SLOT_OFS         // 업데이트 받는 슬롯 (아직 비어 있음)
#define      HW_FLASH_SLOT_SIZE     (MONO42_FLASH_ASSET_OFS - MONO42_FLASH_SLOT_OFS)
#define      HW_FLASH_TEST_ADDR     (MONO42_FLASH_ASSET_OFS - 0x1000)   // `flash test` 전용 — 슬롯 맨 끝 4 KB (66 에서 0xFFF000 → 여기, 그 자리는 공장 설정)

//-- FS — littlefs, 설정 (36) · 내장 게임 저장 (53). user 영역 전부 508 KB (끝 4 KB 는 공장 설정). ★ 자리 · 크기를 바꾸면 설정이 지워진다
#define _USE_HW_FS
#define      HW_FS_FLASH_OFFSET     HW_FLASH_USER_BEGIN
#define      HW_FS_MAX_SIZE         HW_FLASH_USER_SIZE

//-- FACTORY — 공장 설정 (66), 플래시 맨 끝 4 KB. 모델 · 판 · 일련번호
#define _USE_HW_FACTORY

//-- MPOOL — 두 단계 풀 SRAM → PSRAM (30). 50 의 Lua 할당기
#define _USE_HW_MPOOL
#define      HW_MPOOL_BENCH_SRAM_KB 256               // `mpool bench` 의 SRAM 만 경우 (192 는 조각나 25 번 실패)

//-- GPIO (31) — 다른 드라이버가 쓰지 않는 일반 핀. 채널은 아래 GpioPinName_t
#define _USE_HW_GPIO
#define      HW_GPIO_MAX_CH         GPIO_PIN_MAX

//-- I2C (34) — CH1 = i2c0 (IMU · RTC · 연료 게이지), CH2 = i2c1 (터치)
#define _USE_HW_I2C
#define      HW_I2C_MAX_CH          2
#define      HW_I2C_SENSOR_KHZ      400               // CH1 의 세 칩 모두 400 kHz 까지

//-- PWM (34) — 진동 모터. 채널은 아래 PwmPinName_t, 공용 pwm.h
#define _USE_HW_PWM
#define      HW_PWM_MAX_CH          PWM_PIN_MAX

//-- I2S · MIXER (33) — 앰프 MAX98357A, 공용 i2s.h · mixer.h. PIO2 · DMA_IRQ_3
#define _USE_HW_I2S
#define _USE_HW_MIXER
#define      HW_MIXER_MAX_CH        2                 // 게임 + 메뉴 효과음
#define      HW_MIXER_MAX_BUF_LEN   4096              // 채널마다 int16_t. 16 kHz 스테레오 128 ms
#define      HW_I2S_CH_GAME         0                 // 게임 소리 전용. i2sGetEmptyChannel 은 1 만 준다 (54)

//-- RTC (34) — RV-8803-C7, 공용 rtc.h
#define _USE_HW_RTC
#define      HW_RTC_I2C_CH          _DEF_I2C1

//-- BATTERY (34) — 연료 게이지 MAX17048 + 충전 IC 의 CHG_STAT, 공용 battery.h
#define _USE_HW_BATTERY
#define      HW_BATTERY_I2C_CH      _DEF_I2C1

//-- IMU (34) — LSM6DS3TR-C, 공용 imu.h
#define _USE_HW_IMU
#define _USE_HW_LSM6DS3TR
#define      HW_I2C_CH_IMU          _DEF_I2C1

//-- TOUCH (34, 당겨서) — FT3269 (LCD YDP420HT004-V3), 공용 touch.h
#define _USE_HW_TOUCH
#define      HW_TOUCH_MAX_CH        5
#define      HW_TOUCH_I2C_CH        _DEF_I2C2
#define      HW_TOUCH_ROT           0                 // touch.c touchRotate() — 0 = LCD 회전 2 의 거꾸로

//-- ST7305 — 4.2" RLCD 400x300 1비트, SPI1 + TE (31). 이 보드 전용 드라이버 (hw/driver/lcd)
#define _USE_HW_ST7305
#define      HW_ST7305_WIDTH        400
#define      HW_ST7305_HEIGHT       300
#define      HW_ST7305_SPI_HZ       25000000          // 스펙 최대 33.3 MHz. 실제는 clk_peri 를 짝수로 나눈 값

//-- SWTIMER
//
#define _USE_HW_SWTIMER
#define      HW_SWTIMER_MAX_CH      8

//-- USB
//
// ★ VID:PID 는 개발용 임시값이다 (docs/00-context.md 열린 질문).
//   TinyUSB 시험용 VID 0xCAFE + "M42". 배포 전에 정한다. 부트로더는 다른 PID 를 쓴다.
#define _USE_HW_USB
#define      HW_USB_VID             0xCAFE
#define      HW_USB_PID             0x4D42

#define _USE_HW_CDC
#define      HW_CDC_MAX_CH          2
#define      HW_CDC_CH_CLI          0                 // CDC 0 : CLI
#define      HW_CDC_CH_DATA         1                 // CDC 1 : 로그 · 패킷 (studio)

//-- UART (가상 채널, cdc.c 가 꽂는다)
//
#define _USE_HW_UART
#define      HW_UART_MAX_CH         2
#define      HW_UART_CH_CLI         _DEF_UART1        // → CDC 0
#define      HW_UART_CH_DATA        _DEF_UART2        // → CDC 1

//-- CMD — CDC 1 패킷 (43). 로그 (LOG 패킷) 와 같은 채널. 앱은 INFO · VERSION · FW_UPDATE · RESET 만 (studio 명령은 60 번대)
//
#define _USE_HW_CMD
#define      HW_CMD_UART_CH         HW_UART_CH_DATA
#define      HW_CMD_MAX_DATA_LENGTH 1024

//-- CLI
//
#define _USE_HW_CLI
#define      HW_CLI_CMD_LIST_MAX    48
#define      HW_CLI_CMD_NAME_MAX    16
#define      HW_CLI_LINE_HIS_MAX    8
#define      HW_CLI_LINE_BUF_MAX    64

#define _USE_HW_CLI_GUI
#define      HW_CLI_GUI_WIDTH       80
#define      HW_CLI_GUI_HEIGHT      24

//-- LOG
//
// CDC 1 로 LOG 패킷 (02 FD, TYPE 0x03). CDC 0 (CLI) 에는 내보내지 않는다.
#define _USE_HW_LOG
#define      HW_LOG_CH              HW_UART_CH_DATA
#define      HW_LOG_BOOT_BUF_MAX    2048
#define      HW_LOG_LIST_BUF_MAX    4096
#define      HW_LOG_PEND_BUF_MAX    4096


//-- CLI 명령 on/off
//
#define _USE_CLI_HW_RESET           1
#define _USE_CLI_HW_LED             1
#define _USE_CLI_HW_USB             1
#define _USE_CLI_HW_UART            1
#define _USE_CLI_HW_LOG             1
#define _USE_CLI_HW_BUTTON          1
#define _USE_CLI_HW_FAULT           1
#define _USE_CLI_HW_FLASH           1
#define _USE_CLI_HW_FACTORY         1
#define _USE_CLI_HW_CLOCK           1
#define _USE_CLI_HW_PSRAM           1
#define _USE_CLI_HW_MEM             1
#define _USE_CLI_HW_MPOOL           1
#define _USE_CLI_HW_ST7305          1
#define _USE_CLI_HW_GPIO            1
#define _USE_CLI_HW_I2C             1
#define _USE_CLI_HW_TOUCH           1
#define _USE_CLI_HW_THREAD          1
#define _USE_CLI_HW_RTC             1
#define _USE_CLI_HW_BATTERY         1
#define _USE_CLI_HW_IMU             1
#define _USE_CLI_HW_LSM6DS3TR       1
#define _USE_CLI_HW_PWM             1
#define _USE_CLI_HW_SD              1
#define _USE_CLI_HW_FATFS           1
#define _USE_CLI_HW_FS              1
#define _USE_CLI_HW_NVS             1
#define _USE_CLI_HW_I2S             1
#define _USE_CLI_HW_RF              1


// 버튼 채널 = studio 버튼 순서 (up down left right a b start select).
// ★ 런타임 m42_btn_set(mask) 의 비트 순서와 같아야 한다 (로드맵 51).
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

// GPIO 채널 (hw/driver/gpio.c 의 gpio_tbl 순서)
typedef enum
{
  SD_CD,
  VBUS_DET,
  CHG_STAT,
  TP_INT,
  IMU_INT1,
  RTC_INT,
  BLE_IRQ,
  AMP_SD_MODE,
  TP_RST,
  BLE_RST,

  GPIO_PIN_MAX
} GpioPinName_t;

// PWM 채널 (hw/driver/pwm.c 의 pwm_tbl 순서)
typedef enum
{
  PWM_VIB,

  PWM_PIN_MAX
} PwmPinName_t;


#endif
