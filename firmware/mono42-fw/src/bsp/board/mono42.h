/*
 * mono42.h — MONO42 보드 정의
 *
 *   MCU    : RP2350B (QFN80, GPIO 48개)
 *   Flash  : W25Q128JVPIQ (16MB)
 *   PSRAM  : APS6404L (8MB, QSPI CS1 = GPIO0)
 *   XOSC   : 12MHz (ABM8-272-T3)
 *
 * 핀 표는 회로도 SCH-MONO42 V0.1 1쪽에서 읽었다 → firmware/docs/01-board.md
 * ✔ 표시는 실기로 확인한 것 (docs/03-bringup-probe.md).
 *
 * ★ 핀 상수는 여기에만 둔다. 드라이버에 숫자를 박지 않는다.
 * 이 헤더는 어셈블러도 읽으므로 전처리기 지시자만 둔다.
 */

// pico_cmake_set PICO_PLATFORM=rp2350

#ifndef _BOARDS_MONO42_H
#define _BOARDS_MONO42_H

// 보드 감지용
#define MONO42

// --- 기기 모델 · 판 (66) ---
// studio 가 DEV_INFO · DEV_HW 로 읽는다. 모델 번호는 제품마다 하나 (부품이 바뀐 파생 모델은 새 번호),
// 판 번호는 같은 모델의 기판 판. 판을 기판에서 읽는 방법 (ID 핀 · OTP) 은 아직 정하지 않았다 —
// 그때까지는 빌드가 정한 값 (DEV_HW_REV_SRC_BUILD). V0.1 기판 = 판 1.
#define MONO42_MODEL_ID         0x0001
#define MONO42_HW_REV           1

// --- RP2350 VARIANT ---
// ★ RP2350B. 0 이 아니면 SDK 가 GPIO 30개짜리로 보고 GPIO36~ (버튼) 에서 멈춘다.
#define PICO_RP2350A 0

// --- FLASH : W25Q128JV = 16MB ---
#define PICO_BOOT_STAGE2_CHOOSE_W25Q080 1
#ifndef PICO_FLASH_SPI_CLKDIV
#define PICO_FLASH_SPI_CLKDIV 2
#endif
// 플래시 배치 (40, 2026-12-18 A안 — 사용자 결정). XIP_BASE (0x1000_0000) 부터의 오프셋
//   부트로더 256 KB · 앱 2944 KB · 업데이트 받는 슬롯 3 MB · 자산 2 MB · 게임 (littlefs) · 설정 · 저장 lfs 512 KB
//   lfs 는 2026-12-19 64 → 512 KB (내장 게임 저장, 53 — 사용자 결정). 게임 영역 끝에서 뗐다
//   부트로더는 2026-12-18 128 → 256 KB (LCD · BLE 복구 · SD 업데이트 자리, 사용자 결정). 앱에서 떼어 뒤 자리는 그대로
//   앱이 0x040000 으로 옮기기 전 (42) 에는 앱이 0 에서 시작한다
//   ★ 부트로더 (mono42-boot) 에도 같은 헤더가 있다. 바꾸면 둘 다
#define MONO42_FLASH_BOOT_OFS    0x000000
#define MONO42_FLASH_APP_OFS     0x040000
#define MONO42_FLASH_SLOT_OFS    0x320000
#define MONO42_FLASH_ASSET_OFS   0x620000
#define MONO42_FLASH_ASSET_SIZE  0x200000
#define MONO42_FLASH_GAME_OFS    0x820000
#define MONO42_FLASH_NVS_OFS     0xF80000
#define MONO42_FLASH_FACTORY_OFS  0xFFF000     // 맨 끝 4 KB — 공장 설정 (모델 · 판 · 일련번호, 66). 어떤 업데이트 · 초기화도 지우지 않는다
#define MONO42_FLASH_FACTORY_SIZE 0x001000

// pico_cmake_set_default PICO_FLASH_SIZE_BYTES = (16 * 1024 * 1024)
#ifndef PICO_FLASH_SIZE_BYTES
#define PICO_FLASH_SIZE_BYTES (16 * 1024 * 1024)
#endif

#ifndef PICO_XOSC_STARTUP_DELAY_MULTIPLIER
#define PICO_XOSC_STARTUP_DELAY_MULTIPLIER 64
#endif

// --- LED (LED4) ✔ : +3V3 - LED - 470R - GPIO. Low 면 켜진다 ---
#define MONO42_LED_PIN          1

// --- 버튼 ✔ : 10k 외부 풀업, 누르면 Low ---
#define MONO42_BTN_UP_PIN       36
#define MONO42_BTN_DOWN_PIN     37
#define MONO42_BTN_LEFT_PIN     38
#define MONO42_BTN_RIGHT_PIN    39
#define MONO42_BTN_A_PIN        41
#define MONO42_BTN_B_PIN        42
#define MONO42_BTN_SEL_PIN      43
#define MONO42_BTN_START_PIN    44

// --- LCD ST7305 (SPI1) ✔ ---
#define MONO42_LCD_SCK_PIN      10
#define MONO42_LCD_MOSI_PIN     11
#define MONO42_LCD_CS_PIN       9
#define MONO42_LCD_DC_PIN       8
#define MONO42_LCD_RST_PIN      47
#define MONO42_LCD_TE_PIN       35

// --- PSRAM (APS6404L 8 MB, QMI CS1) ---
#define MONO42_PSRAM_CS_PIN     0

// SDK hardware_psram 이 main() 전에 켠다 (runtime_init_setup_psram, 30).
// 크기는 링커의 PSRAM 영역 (0x11000000, __psram / __uninitialized_psram) 에도 쓰인다.
#ifndef PICO_PSRAM_CS_PIN
#define PICO_PSRAM_CS_PIN       MONO42_PSRAM_CS_PIN
#endif
// pico_cmake_set_default PICO_PSRAM_SIZE_BYTES = (8 * 1024 * 1024)
#ifndef PICO_PSRAM_SIZE_BYTES
#define PICO_PSRAM_SIZE_BYTES   (8 * 1024 * 1024)
#endif

// --- 터치 (LCD 커넥터, I2C1) ---
#define MONO42_TP_INT_PIN       2
#define MONO42_TP_RST_PIN       3
#define MONO42_I2C1_SDA_PIN     14
#define MONO42_I2C1_SCL_PIN     15

// --- I2C0 : IMU · RTC · 연료 게이지 ---
#define MONO42_I2C0_SDA_PIN     4
#define MONO42_I2C0_SCL_PIN     5
#define MONO42_IMU_INT1_PIN     21
// IMU 칩 축 → 게임 기울기 축 (런타임: x + = 오른쪽이 내려감, y + = 아래 (사람 쪽) 가 내려감, 놓은 판 = z +1000 mg).
// 칩 축 번호 (0 x, 1 y, 2 z) 와 부호. 실측으로 맞춘다 (54)
#define MONO42_TILT_X_AXIS      0
#define MONO42_TILT_X_SIGN      (+1)
#define MONO42_TILT_Y_AXIS      1
#define MONO42_TILT_Y_SIGN      (+1)
#define MONO42_TILT_Z_AXIS      2
#define MONO42_TILT_Z_SIGN      (+1)
#define MONO42_RTC_INT_PIN      22

// --- 디버그 UART1 (CN3) : GPIO6/7 은 UART_AUX 기능으로 TX/RX ---
#define MONO42_UART1_TX_PIN     6
#define MONO42_UART1_RX_PIN     7

// --- BLE nRF52840 (E73) ---
#define MONO42_BLE_SWDIO_PIN    12
#define MONO42_BLE_SWCLK_PIN    13
#define MONO42_BLE_TXD_PIN      16
#define MONO42_BLE_RXD_PIN      17
#define MONO42_BLE_CTS_PIN      18
#define MONO42_BLE_RTS_PIN      19
#define MONO42_BLE_IRQ_PIN      23
#define MONO42_BLE_RST_PIN      25

// --- 소리 MAX98357A (I2S) ---
#define MONO42_I2S_DIN_PIN      26
#define MONO42_AMP_SD_MODE_PIN  27
#define MONO42_I2S_BCLK_PIN     45
#define MONO42_I2S_LRCLK_PIN    46

// --- microSD (4비트) ---
#define MONO42_SD_D0_PIN        28    // D0~D3 = 28~31
#define MONO42_SD_CLK_PIN       32
#define MONO42_SD_CMD_PIN       33
#define MONO42_SD_CD_PIN        34

// --- 전원 · 기타 ---
#define MONO42_VIB_EN_PIN       20
#define MONO42_VBUS_DET_PIN     24
#define MONO42_CHG_STAT_PIN     40

// --- 리셋을 넘어 남기는 RAM (00-context 2026-12-19) ---
// SRAM 맨 끝 256 B. 앱 · 부트로더 모두 링커 RAM 길이를 MONO42_NOINIT_ADDR - 0x20000000 (= 0x7FF00) 으로 줄여
// 아무도 쓰지 않는다 (src/CMakeLists.txt 의 pico_set_linker_script_var). 부트로더를 지나도 앱의 폴트 기록이 남는다.
#define MONO42_NOINIT_ADDR      0x2007FF00
#define MONO42_NOINIT_SIZE      256
#define MONO42_FAULT_LOG_ADDR   MONO42_NOINIT_ADDR      // fault_log_t (112 B)

#endif
