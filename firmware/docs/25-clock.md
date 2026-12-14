# 25. 클럭 · 오버클럭

> 시스템 클럭을 CLI 로 바꾸고 재는 드라이버. 전압 (VREG) · 플래시 QSPI 분주 · clk_peri 를 차례에 맞춰 같이 바꾼다. 150 → 200 · 250 · 300 MHz 에서 CPU · 플래시 읽기를 재고 300 MHz 로 2 분 돌렸다 (2026-12-15, `V261215R4`). **부팅 클럭은 아직 150 MHz 그대로다.**
> 관련: [24-flash.md](24-flash.md) · SDK `hardware_psram/psram.c` (RXDELAY 규칙)

---

## 1. 무엇을 왜

Lua 런타임 (50~) 의 프레임 시간을 줄이려면 클럭을 올려야 한다. 클럭은 SPI · PIO · QSPI 분주에 걸려 있어 30번대 드라이버보다 먼저 정한다.

| 파일 | 내용 |
|---|---|
| `hw/driver/clock.h` · `clock.c` | 이 보드 전용 (공용 헤더 아님). `clockSetSys(mhz)` · `clockGetTemp()` · CLI `clock` |
| `hw/driver/flash.c` | 지우기 · 쓰기 뒤 QMI 타이밍을 되돌린다 (아래 3절) |
| `hw/hw_def.h` | `_USE_HW_CLOCK`, `HW_CLOCK_FLASH_MAX_HZ` 100 MHz, `HW_CLOCK_PERI_MAX_HZ` 150 MHz, 버전 R4 |
| `src/CMakeLists.txt` | `hardware_adc` (칩 온도) · `hardware_vreg` |

### 바꾸는 차례

| | 차례 |
|---|---|
| 올릴 때 | 전압 ↑ (1 ms 기다림) → 플래시 분주 (새 클럭 기준) → clk_sys → clk_peri |
| 내릴 때 | clk_sys → clk_peri → 플래시 분주 → 전압 ↓ |

플래시 분주 · RXDELAY 는 clk_sys 주기 단위라, 새 클럭에 맞춘 값은 더 느린 클럭에서도 안전하다 (SCK 만 느려진다). 그래서 올릴 때는 분주를 먼저, 내릴 때는 나중에 바꾼다. QMI 타이밍은 XIP 가 쓰는 레지스터라 **RAM 에서 인터럽트를 끄고** 바꾼다 (`clockSetFlash`, `__no_inline_not_in_flash_func`).

### 정한 값

| 항목 | 규칙 |
|---|---|
| 전압 | ≤150 MHz 1.10 V (전원 인가 값) · ≤200 1.15 V · ≤266 1.20 V · ≤300 1.30 V. **1.30 V 를 넘기지 않는다** (`vreg_disable_voltage_limit` 이 필요하고 수명에 영향) |
| 플래시 분주 | SCK ≤ 100 MHz 가 되는 가장 작은 분주, 최소 2. W25Q128JV 는 133 MHz 까지지만 여유를 둔다 |
| RXDELAY | 분주와 같게, SCK 가 100 MHz 를 넘으면 +1 (SDK PSRAM 규칙) |
| clk_peri | clk_sys 를 1 · 2 · 3 으로 나눠 150 MHz 이하. **SDK 기본은 clk_peri 를 USB 48 MHz 로 옮긴다** — 그러면 SPI 가 24 MHz 에 묶여 LCD 전송이 느려지므로 clk_sys 를 따라가게 했다 |
| 바뀌지 않는 것 | clk_usb (PLL_USB 48 MHz) · clk_ref (12 MHz, 타이머 · `millis()`) |

★ clk_peri 가 바뀌면 SPI · UART · PIO 분주를 쓰는 드라이버는 속도를 다시 잡아야 한다. 부팅 때 한 번 정하고 드라이버를 그 뒤에 여는 것이 기본이다.

## 2. CLI

| 명령 | 내용 |
|---|---|
| `clock info` | clk_sys · peri · usb · ref, 전압, 플래시 분주 · RXDELAY · SCK, 칩 온도 |
| `clock set <mhz>` | 48~300, PLL 로 정확히 만들 수 있는 값만 |
| `clock bench` | CPU: RAM 16 KB 소프트웨어 CRC32. 플래시: 캐시를 거치지 않는 창 (`0x14000000`) 으로 1 MB 읽어 합 — 클럭이 바뀌어도 합이 같아야 한다 |
| `clock stress <sec>` | bench 를 되풀이하며 첫 결과와 비교, 5 초마다 횟수 · 오류 · 온도 |

## 3. 잰 값 (2026-12-15, 보드에서)

| clk_sys | 전압 | clk_peri | 플래시 SCK (분주 · RXDELAY) | CPU CRC32 16 KB | 플래시 1 MB 읽기 |
|---|---|---|---|---|---|
| 150 (부팅) | 1.10 | 150 | 50 MHz (3 · 2) | 4,070 us (1.00×) | 55.8 ms · 18.3 MB/s |
| 150 (`clock set`) | 1.10 | 150 | 75 MHz (2 · 2) | 4,065 us | 43.4 ms · 23.6 MB/s |
| 200 | 1.15 | 100 | 100 MHz (2 · 2) | 3,045 us (1.34×) | 32.5 ms · 31.5 MB/s |
| 250 | 1.20 | 125 | 83 MHz (3 · 3) | 2,433 us (1.67×) | 34.5 ms · 29.7 MB/s |
| 300 | 1.30 | 150 | 100 MHz (3 · 3) | 2,027 us (2.01×) | 28.7 ms · 35.7 MB/s |

- 모든 클럭에서 CRC · 플래시 합이 150 MHz 와 같았다. USB 는 내내 붙어 있었다.
- **300 MHz 2 분 (`clock stress 120`)**: 3,749 회, 오류 0, 칩 온도 34~36 ℃ (방 안, 방열 없음, 온도는 보정 안 한 ADC 값).
- 300 MHz 에서 `flash test` (지우기 · 쓰기) — OK, 지우기 54~58 ms (150 MHz 와 같다, 플래시 칩 시간), 쓰기 7.4 ms (150 MHz 8.96 ms).
- 부팅 때 플래시는 분주 3 (50 MHz) 이었다. 보드 헤더의 `PICO_FLASH_SPI_CLKDIV 2` 와 다르다 — 부팅 값을 누가 정하는지는 확인하지 못했다 (아래).
- 250 MHz 는 분주 3 (83 MHz) 이라 플래시 읽기가 200 MHz 보다 느리다. 게임 코드를 SRAM 에 올리면 (55) CPU 쪽 이득만 남는다.

### 막혔던 지점 — 플래시를 쓰면 타이밍이 부팅 값으로 돌아간다

300 MHz 에서 `flash test` 를 하고 나니 RXDELAY 가 3 → 2 로 바뀌어 있었다 (`0x60007303` → `0x60007203`). SDK `hardware_flash/flash.c` 는 RP2350 에서도 지우기 · 쓰기 끝에 **boot2 를 다시 돌려** XIP 를 켜는데, 그때 부팅 값이 들어간다. 부팅 값 (분주 3) 은 300 MHz 에서도 SCK 100 MHz 라 읽기는 됐지만, `clock set` 으로 바꾼 값이 플래시를 쓸 때마다 사라진다.
→ `flash.c` 의 `flashDoErase` · `flashDoWrite` 를 RAM 으로 옮기고 (`__no_inline_not_in_flash_func`), 앞의 타이밍을 저장했다가 되돌린다. 고친 뒤 300 MHz 에서 `flash test` 뒤에도 `0x60007303` 그대로, bench 합 같음.

## 4. 뜻하는 것 · 정할 것

- 300 MHz 에서 CPU 가 정확히 2 배다. 게임 성능 기준으로는 300 MHz 가 가장 좋다.
- 소비 전류 · 배터리 시간은 재지 않았다 (34 충전 · 연료 게이지 때). 전압 1.30 V 는 1.10 V 보다 전력이 눈에 띄게 늘어난다.
- **부팅 클럭은 300 MHz 로 정했다 (2026-12-15).** 아래 「부팅 클럭」 절.

### 부팅 클럭 — 300 MHz (2026-12-15)

- `hw_def.h` 의 `HW_CLOCK_BOOT_MHZ 300`. `clockInit()` 이 `hwInit` 앞쪽 (uart · usb 전) 에서 한 번 맞춘다. **실행 중에는 바꾸지 않는다** — 바꾸면 clk_peri 가 따라 바뀌어 30번대의 SPI · I2S · PIO 분주를 다시 맞춰야 한다. `clock set` 은 시험용으로 남긴다.
- 왜 300: 게임기라 CPU 성능이 가장 중요하고 300 에서 정확히 2 배. 문제가 생기면 값 하나로 250 · 200 으로 내린다.
- 추천하지 않았던 이유 (그대로 남은 위험): 정격 150 · 공식 200 을 넘는 오버클럭, 확인은 보드 한 장 · 방 온도 · 케이스 없이. 1.30 V 는 잠금 없이 쓸 수 있는 최대 전압 (수명 영향 수치 없음). 코어 전력 ≈ V² × f 로 150 MHz 대비 약 2.8 배 (기기 전체로는 덜하다, 전류는 34 전에는 못 잰다). 30 PSRAM 타이밍 여유가 준다.
- **부팅 300 MHz 로 확인 (2026-12-15)**: `log boot` 에 sys 300 · peri 150 · 플래시 분주 3 (SCK 100 MHz, timing `0x60007303`), RTOS 틱 1 ms 그대로. `clock set 150` ↔ `300` 왕복 · `flash test` 뒤에도 타이밍 유지, USB 연결 유지.
- **스트레스 약 6 분 (`clock stress 600` 을 352 초에서 멈춤)**: 10,354 회, **오류 0**, 5 초마다 148 회로 일정. 칩 온도 34 ~ 39 ℃ (43 · 44 ℃ 가 한 번씩 — 보정 안 한 ADC 의 순간 값으로 본다). 방 안, 케이스 · 방열 없음. 2 분 시험 (34 ~ 36 ℃) 보다 3 ℃ 남짓 높게 자리 잡았다.
- **다시 볼 때**: 34 에서 배터리 전류 · 발열을 잰 뒤. 문제면 250 (1.20 V, 1.67×) 으로.
- **SMP 에서 클럭 바꾸기**: 26 부터 다른 코어도 플래시에서 코드를 읽는다. 바꾸는 차례 전체를 `flash_safe_execute()` 안에서 돌아 다른 코어를 RAM 에 세워 둔다 (`clockSetSys` → `clockApplySys`). 부팅 · `clock set` 둘 다.

## 5. 검증 방법

1. `clock info` — 150 MHz · 1.10 V · 분주 3.
2. `clock bench` 두 번 — 같은 합.
3. `clock set 200` · `250` · `300` 마다 `clock bench` — 합이 같고 시간이 줄어드는지, `usb info` mounted.
4. `clock stress 120` (300 MHz) — 오류 0.
5. 300 MHz 에서 `flash test` → `clock info` 의 타이밍이 그대로인지.

## 확인 필요

- 부팅 때 플래시 분주가 3 인 까닭 (BOOTROM 기본인지 boot2 설정인지). 부팅 값을 2 로 하면 150 MHz 에서도 플래시 읽기가 1.3 배 빠르다.
- 300 MHz 를 더 오래 (수십 분 · 게임 부하 · 케이스 안 온도) — 지금까지는 6 분 · 방 온도. 게임이 돌 때 (50~) 다시.
- 소비 전류 (150 vs 300 MHz) — 34 에서.
- PSRAM (30) 은 QMI 창 1 을 쓴다. 클럭을 바꿀 때 PSRAM 타이밍도 같이 바꿔야 한다 (SDK `psram_configure_params`).
- 칩 온도 센서 보정 (지금은 데이터시트 식 그대로).
