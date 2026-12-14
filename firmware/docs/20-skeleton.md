# 20. 펌웨어 골격 · LED

> `firmware/mono42-fw` 를 세웠다. 공용 `src/common` 은 xiao-stm32c5 판을 그대로, RP2350 구현은 qmk-link 판을 바탕으로 했다. RTOS 없이 한 루프로 돈다 (2026-12-14).
> 관련: [00-context.md](00-context.md) 3절 · [21-usb-cdc-cli.md](21-usb-cdc-cli.md) · [10-dev-environment.md](10-dev-environment.md)

---

## 1. 구조

```
mono42-fw/
├── CMakeLists.txt        firm-sdk 의 pico-sdk 를 직접 지정, PICO_BOARD=mono42
├── .vscode/              빌드 · 굽기 태스크 (아래 4절)
├── prj/mono42-fw.code-workspace
└── src/
    ├── main.c            hwInit → apInit → apMain
    ├── bsp/              클럭 · millis · delay · 1ms 틱
    │   └── board/mono42.h   ★ 핀 상수는 여기에만
    ├── common/           ← xiao-stm32c5 그대로 (고치지 않는다)
    │   ├── def.h · err_code.h · evt_code.h
    │   ├── core/         qbuffer · util_core
    │   └── hw/include/   uart · cdc · cli · cli_gui · log · led · reset · swtimer · button · flash
    │       hw/src/       cli · cli_gui · swtimer
    ├── hw/
    │   ├── hw_def.h      _USE_HW_* · 크기 · 버전
    │   └── driver/       led · reset · uart · cdc · log · usb/
    └── ap/               ap.c (진입점만) · modules/
```

| 출처 | 파일 | 바꾼 것 |
|---|---|---|
| xiao (그대로) | `common/**` | 없음 |
| xiao | `hw/driver/uart.c` | 없음 (RTOS 잠금은 `_USE_HW_RTOS` 로 이미 빠진다) |
| xiao | `hw/driver/cdc.c` | 1200 bps 터치를 콜백에서 바로 리셋하지 않고 `usbRequestUf2()` 로 미룬다 (21 2절) |
| xiao | `hw/driver/log.c` | 세마포어를 걷어냈다. `logUpdate()` 재진입 막기 |
| xiao | `hw/driver/usb/usb_descriptors.c` | 이름만 (`MONO42 CLI` · `MONO42 DATA`) |
| qmk-link | `CMakeLists.txt` · `bsp.c` 의 `delay()` · `ap.c` 의 `cliLoopIdle()` | Ninja, QMK · USB 호스트 · WS2812 제거 |
| 새로 | `led.c` · `reset.c` · `usb/usb.c` · `usb/tusb_config.h` · `bsp/board/mono42.h` | RP2350 판 |

- **공용 `cli.h` 에 `cliLoopIdle()` 이 없다** (qmk-link 판에는 있다). 공용 헤더를 고치지 않고 `ap/ap.h` 에 선언했다.

## 2. RTOS 없이 도는 방법

qmk-link 와 같다.

- `apMain()` 루프: `cliLoopIdle()` → LED 500 ms 토글 → `cliMain()`.
- `cliLoopIdle()` = `usbUpdate()` (tud_task) + `logUpdate()` (CDC 1 로 LOG 패킷). **계속 돌아야 하는 것은 여기에만 둔다.**
- `delay()` 가 기다리는 동안 `cliLoopIdle()` 을 돌린다 → 오래 도는 CLI 명령 안에서도 USB 가 산다.
- 1ms 틱: SDK `add_repeating_timer_ms(-1, …)` → `swtimerISR()` (xiao 는 FreeRTOS 틱 훅).

★ 재진입 함정 두 곳 — `cdcWrite()` 는 FIFO 가 차면 `delay(1)` 하고, 그 `delay()` 가 다시 `usbUpdate()` · `logUpdate()` 를 부른다.
- `usbUpdate()` 는 `tud_task()` 가 이미 돌고 있으면 그냥 돌아온다.
- `logUpdate()` 는 자기 안에서 다시 불리면 돌아온다.

## 3. 리셋 원인 (`reset.c`)

xiao 의 `reset.h` 인터페이스를 RP2350 으로 구현했다.

| 함수 | RP2350 |
|---|---|
| 원인 | `POWMAN_CHIP_RESET` 의 `HAD_*` + 우리가 남긴 원인 |
| `resetToUf2()` | `reset_usb_boot(0, 0)` — BOOTROM 의 UF2 (RP2350 드라이브) |
| `resetToBoot()` | 우리 부트로더가 아직 없어서 (40번대) 지금은 `resetToUf2()` |
| `resetToResetBy()` | scratch 에 원인 남기고 `watchdog_reboot()` |

### ★ watchdog scratch 는 [0] [1] 만 쓴다 (실기에서 깨졌다)

- 처음에는 [0]~[5] 를 썼다. UF2 굽기 뒤 부트 모드가 `0x10000000`, 횟수가 217 로 나왔다.
- **[2] [3] 은 BOOTROM 재부팅 (`rom_reboot` 의 p0 · p1), [4]~[7] 은 `watchdog_reboot()` 이 쓴다.**
- 지금 배치: `[0]` = 매직 `"M4"` (상위 16) | 부팅 횟수 (하위 16), `[1]` = 원인 · 부트 모드 · 확인 전 점프 횟수 · 폴트 횟수 (각 8비트). 부트로더 (40번대) 도 이 약속을 따른다.

### ★ HAD_POR 이 안 지워진다

- 소프트 리셋 (`reset reset`) · UF2 재부팅 뒤에도 `CHIP_RESET = 0x00010000` (HAD_POR) 만 서 있었다. 워치독 비트는 서지 않았다.
- scratch 는 전원을 넣으면 지워지므로, **매직이 살아 있으면 POWER 를 지운다.**

## 4. VS Code 태스크

`firmware/mono42-fw` 를 폴더로 열거나 `prj/mono42-fw.code-workspace` 를 연다.

| 태스크 | 하는 일 |
|---|---|
| `build-build` (기본, ⇧⌘B) | configure (Ninja) + 빌드 |
| `build-configure` · `build-clean` · `build-rebuild` | |
| `flash-download` | 빌드 → baram-term 이 쥐고 있으면 `release` → `flash.py` (1200 bps 터치 → 굽기) → `resume` |
| `flash-list` | BOOTSEL 볼륨 · 시리얼 포트 |
| `util-size` · `util-info` | 섹션 크기 · UF2 정보 |

## 5. 확인한 것 (2026-12-14)

| 항목 | 결과 |
|---|---|
| 빌드 | 경고 없음. FLASH 55 KB · RAM 29 KB |
| 부팅 로그 | `clk_sys 150 MHz` · `clk_usb 48 MHz` · 버전 `V261214R1` |
| LED | 500 ms 깜빡임 |
| 리셋 원인 | `reset reset` 뒤 `SOFT`, 횟수 +1 |
| `flash-download` 태스크 명령 | 버튼 없이 굽고 baram-term 이 다시 붙는다 |
| RESET 두 번 → BOOTSEL | 된다 (2026-12-15, 손으로 확인) |

## 확인 필요

- 전원을 껐다 켰을 때 `POWER` 와 횟수 1 이 나오는지 (지금 횟수 12884 는 옛 배치의 매직 `0x4D343252` 를 이어받은 값).
- RUN 핀 (RESET 버튼) 리셋 뒤 scratch 가 남는지 — qmk-link 는 "RUN 리셋 때 scratch 가 지워진다" 고 적었다.
