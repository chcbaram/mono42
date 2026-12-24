# 01. 보드 — MONO42 V0.1

> 회로도 `hardware/SCH_SCH-MONO42_2026-12-14.pdf` (V0.1, 4쪽: MCU · DEVICES · POWER · BLE) 에서 펌웨어가 알아야 할 것만 모았다.
> 핀 표는 회로도 그림에서 읽었다. **실기로 확인한 것은 ✔ 로 표시**하고, 나머지는 해당 단계에서 확인한다.
> 관련: [03-bringup-probe.md](03-bringup-probe.md)

---

## 1. 큰 그림

| 항목 | 부품 | 비고 |
|---|---|---|
| MCU | **RP2350B** (QFN80, GPIO 48개) | ✔ SDK 가 `NUM_BANK0_GPIOS = 48` 로 본다 |
| 크리스털 | ABM8-272-T3 **12 MHz** | SDK 기본값 |
| 플래시 | W25Q128JVPIQ **16 MB** (QSPI CS0) | |
| PSRAM | APS6404L **8 MB** (QSPI, CS1 = GPIO0) | 30단계 |
| LCD | 4.2" 반사형 400×300 1비트, **ST7305**, SPI1. 모듈 YDP420HT004-V3 (osptek, `github.com/osptek/display-rlcd-4.2inch-300x400`) | ✔ 드라이버 ([31](31-lcd.md)) |
| 소리 | MAX98357A (I2S) | 33단계 |
| 센서 | LSM6DS3TR-C (IMU, I2C0) · RV-8803 (RTC, I2C0) · MAX17048 (연료 게이지, I2C0) | |
| 터치 | **FT3269** (LCD 모듈 YDP420HT004-V3 에 붙어 있다, 제조사 osptek), I2C1 0x38, 리셋 Low | ✔ 좌표 · 방향 ([34](34-touch.md)) |
| 저장 | microSD (4비트) | |
| 무선 | E73-2G4M08S1C (nRF52840) — UART + SWD 를 RP2350 에 연결 | 별도 펌웨어 |
| 전원 | TP4056 충전 · XC6210 3.3 V · 전원 스위치 SW12 | |
| 디버그 | CN3 (1.25 mm 6핀): SWCLK · SWDIO · UART1 TX/RX · 3V3 · GND | |
| 버튼 | RESET (SW10 → RUN) · BOOT (SW11 → QSPI_CS) · 게임 버튼 8 | |

## 2. GPIO 표 (U8 RP2350B)

| GPIO | 신호 | | GPIO | 신호 |
|---|---|---|---|---|
| 0 | QSPI_NCS2 (PSRAM CS) | | 24 | VBUS_DET |
| 1 | **LED** ✔ | | 25 | **BLE_RST** ✔ |
| 2 | TP_INT | | 26 | I2S_DIN |
| 3 | TP_RST | | 27 | AMP_SD_MODE |
| 4 | I2C0_SDA | | 28~31 | SD_D0~D3 |
| 5 | I2C0_SCL | | 32 | SD_CLK |
| 6 | UART1_TX (CN3) | | 33 | SD_CMD |
| 7 | UART1_RX (CN3) | | 34 | SD_CD (Low = 카드 있음) |
| 8 | **LCD_DC** ✔ | | 35 | **LCD_TE** ✔ |
| 9 | **LCD_CS** ✔ | | 36 | **BTN_UP** ✔ |
| 10 | **LCD_SCK** (SPI1) ✔ | | 37 | **BTN_DOWN** ✔ |
| 11 | **LCD_MOSI** (SPI1) ✔ | | 38 | **BTN_LEFT** ✔ |
| 12 | **BLE_SWDIO** ✔ | | 39 | **BTN_RIGHT** ✔ |
| 13 | **BLE_SWCLK** ✔ | | 40 | CHG_STAT (Low = 충전 중) |
| 14 | I2C1_SDA | | 41 | **BTN_A** ✔ |
| 15 | I2C1_SCL | | 42 | **BTN_B** ✔ |
| 16 | **BLE_TXD** ✔ | | 43 | **BTN_SEL** ✔ |
| 17 | **BLE_RXD** ✔ | | 44 | **BTN_START** ✔ |
| 18 | **BLE_CTS** ✔ | | 45 | I2S_BCLK |
| 19 | **BLE_RTS** ✔ | | 46 | I2S_LRCLK |
| 20 | VIB_EN (High = 진동) | | 47 | **LCD_RST** ✔ |
| 21 | IMU_INT1 | | | |
| 22 | RTC_INT | | | |
| 23 | BLE_IRQ | | | |

## 3. 회로에서 펌웨어가 지켜야 할 것

### 버튼 8개 ✔ (2026-12-14)

- +3V3 — **10 kΩ 외부 풀업** — GPIO, 스위치가 GND 로. **안 누름 = High, 누름 = Low.**
- RC 필터가 없다 → 소프트웨어 디바운스. 10 ms 로 채터링 0 을 봤다 (03).
- 내부 풀은 끈다 (`gpio_disable_pulls`). 외부 풀업이 강해서 RP2350 E9 (풀다운 누설) 와 무관하다.
- ★ **GPIO 36 이상은 RP2350B 에만 있다.** 보드 헤더에 `PICO_RP2350A 0` 이 없으면 SDK 가 30핀 칩으로 보고 이 핀들에서 멈춘다.
- 버튼 순서는 studio 런타임과 같이 **up down left right a b start select** 로 둔다 (`m42_btn_set(mask)` 의 비트).

### LED ✔

- +3V3 — LED4 — 470 Ω — GPIO1. **Low 면 켜진다.**

### LCD ✔ (2026-12-14)

- SPI1 (SCK 10 · MOSI 11), CS 9 · DC 8 은 GPIO 로 직접. RST 47, TE 35 (입력).
- 패널 원래 방향은 **가로 300 화소 × 400 줄** (세로로 긴 판). MONO42 화면 (가로 400 × 세로 300) 으로 쓰려면 돌려서 보낸다.
- **방향 (실기 확인)**: 화면 좌표 `(x, y)` → 패널 `(px, py)` = `(y, 399 − x)`. 시험 펌웨어의 회전 2번. 회전 0번 `(y, x)` 은 좌우가 뒤집힌다.
- 열 주소 `0x12 ~ 0x2A` (12 화소 × 25 = 300), 줄 주소 `0x00 ~ 0xC7` (2 줄 × 200 = 400).
- TE 는 약 **27 Hz** 로 들어온다 (프레임 속도 설정 `B2 = 0x02`).

### UART1 (CN3)

- GPIO6/7 은 원래 UART1 의 CTS/RTS 자리다. RP2350 의 **UART_AUX 기능** (`GPIO_FUNC_UART_AUX`) 으로 TX/RX 로 쓴다. (아직 안 씀)

### BOOT · RESET

- BOOT (SW11) → 1 kΩ → QSPI_CS. 누른 채 RESET → **BOOTSEL (ROM UF2)**. 플래시를 무엇으로 덮어도 이 길은 남는다.
- RESET (SW10) → RUN.

## 확인 필요

- LCD: 기본 (반전 끔) 에서 바탕 흰색 · 그림 검정인지, 네 변 테두리가 다 보이는지 (열 시작 `0x12` 가 맞는지) — 사용자에게 아직 확인받지 못했다.
- 나머지 핀은 회로도 그림에서 읽은 그대로다. 각 주변장치 단계에서 확인한다.
