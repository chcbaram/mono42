# 41 — 부트로더 골격 (mono42-boot)

> 2026-12-18, B261218R1. 첫 보드 (SER 4FA650B94175F3E0). 전용 부트로더 `firmware/mono42-boot` 를 만들어 플래시 처음 (`0x1000_0000`) 에 올렸다. RTOS 없이 한 루프로 돈다. LED · USB CDC × 2 (CLI · 로그) · CLI · 버튼 · 플래시 · LCD 를 켠다. **앱과 독립된 프로젝트**다 — 드라이버 · bsp · common 을 자기 폴더에 복사해 가진다 (사용자 결정, xiao 41 과 같다). **70 KB (256 KB 자리의 27 %)**. 41 에서는 앱으로 넘어가지 않고 늘 머문다.
> 관련: [02](02-memory-map.md) 플래시 배치 · xiao `docs/41-boot-skeleton.md`

---

## 1. 부트로더 자리 128 → 256 KB (사용자 결정)

부트로더에 LCD 진행 표시 · BLE 복구 · (나중에) SD 업데이트까지 넣으면 128 KB 가 빠듯하다 — 어림 80 ~ 90 KB, SD 를 더하면 약 130 KB.
나중에 바꾸면 앱 시작 주소가 바뀌어 나간 기기의 부트로더 · 앱이 서로 맞지 않는다. 지금 늘리는 값은 16 MB 중 128 KB 뿐이다.

- 앱 자리에서 뗐다: 앱 `0x040000`, 2944 KB (펌웨어 700 KB). **뒤 자리 (슬롯 · 자산 · 게임 · nvs) 는 그대로** — 글꼴을 다시 굽지 않는다
- 상수 `MONO42_FLASH_APP_OFS` 는 앱 · 부트로더 두 보드 헤더에 같이 있다 (복사본). 바꾸면 둘 다

| 부트로더에 넣을 것 (어림) | 크기 |
|---|---|
| 기본 (SDK · 플래시 · CRC · 점프) | 약 20 KB |
| USB CDC (TinyUSB) | 약 25 KB |
| 업데이트 패킷 (USB · BLE 공용) | 약 10 KB |
| LCD 드라이버 · 그리기 · 진행 막대 | 약 8 KB |
| 영문 글꼴 · 안내용 한글 몇십 자 | 약 5 ~ 8 KB |
| BLE (nRF52840 UART — BLE 자체는 nRF 가 한다) | 약 5 KB |
| 배터리 확인 · 버튼 | 약 3 KB |
| SD 업데이트 (SD · FatFs) | +40 KB |

BLE 업데이트는 **보통은 앱이 받아 슬롯에 두고, 부트로더가 옮긴다** (xiao 46). 부트로더의 BLE 는 앱이 깨졌을 때의 복구용.

## 2. 구조

```text
mono42-boot/
├── CMakeLists.txt        이 폴더의 src 만 쓴다 (앱 폴더를 참조하지 않는다). SDK 는 firm-sdk 공용
└── src/
    ├── main.c            bspInit → hwInit → apInit → apMain (RTOS 없음)
    ├── ap/ap.c           한 루프: LED 200 ms 토글 · moduleUpdate()
    ├── ap/modules/       module.c · common/{cli,log,usb} · boot/ — update 방식 모듈
    ├── bsp/              bsp · board/mono42.h · ldscript (.module · 플래시 256 KB)
    ├── common/           def.h · core/ · hw/include · hw/src (cli · swtimer)
    └── hw/               hw.c · hw_def.h · driver/ (led reset flash uart cdc log button usb/ lcd/)
```

### 복사본에서 고친 것 (앱과 다른 곳)

| 파일 | 고친 것 |
|---|---|
| `bsp/bsp.{h,c}` | `rtos.h` 를 부르지 않는다. `delay()` = 바쁜 대기 |
| `hw/driver/log.c` | 잠금 · 깨우기를 `_USE_HW_RTOS` 일 때만 |
| `hw/driver/usb/usb.c` | 세마포어 · `tud_event_hook_cb` 를 `_USE_HW_RTOS` 일 때만 |
| `hw/driver/cdc.c` | 보낼 자리가 없어 기다리는 동안 RTOS 가 없으면 `tud_task()` 를 직접 돌린다 (5절) |
| `hw/driver/lcd/st7305.c` | 캡처 버퍼를 `memMalloc` (PSRAM) 대신 `malloc` (SRAM) |
| `ap/modules/common/*` | 스레드 대신 `.update`. CDC 가 새로 열리면 50 ms 뒤 프롬프트 · 로그 (xiao 41 R2) |
| `hw/hw_def.h` | 버전 `B261218R1` · 이름 `MONO42-BOOT` · PID `0x4D43` · 켜는 것만 |

### 모듈 (update 방식)

| 모듈 | 우선순위 | update 에서 하는 일 |
|---|---|---|
| `usb` | HIGH | `usbUpdate()` (`tud_task` · 1200 bps 터치) |
| `log` | 1 | CDC 1 이 새로 열리면 50 ms 뒤부터 `logUpdate()` |
| `boot` | NORMAL | 화면 (USB · 버튼이 바뀌거나 1 초마다). CLI `boot info` |
| `cli` | NORMAL | CDC 0 이 새로 열리면 50 ms 뒤 프롬프트, `cliMain()` |

## 3. 설정

| 항목 | 값 |
|---|---|
| 버전 · 이름 | `B261218R1` · `MONO42-BOOT` |
| USB | `CAFE:4D43` (앱 `4D42`), 일련번호 = 칩 ID (앱과 같다). `flash.py` 가 둘 다 안다 — 1200 bps 터치로 굽기 |
| 클럭 | SDK 기본 150 MHz 그대로 (앱이 300 MHz 로 다시 맞춘다) |
| 최적화 | `-Os` |
| 플래시 자리 | 링커 `FLASH` 를 256 KB 로 덮었다 (`bsp/ldscript/pico_flash_region.ld`) — 넘으면 링크 실패 |
| 화면 | 영문 글꼴만 (`lcd_fonts`). 한글 글꼴 (자산 영역) 에 기대지 않는다 — 자산이 깨지면 화면이 빈다 |

## 4. 크기

| | 플래시 | RAM |
|---|---|---|
| B261218R1 | **71,756 B (27 %)** | 58 KB (화면 fb 15 KB · 로그 4 KB · TinyUSB) |

`lcd_fonts.c` (41 KB, 글꼴 4 개) 가 가장 크다. 자리가 모자라면 쓰는 글꼴만 남긴다.

## 5. 막혔던 지점

- **화면 캡처가 중간에 끊겼다** — `cdcWrite` 는 보낼 자리가 없으면 `delay(1)` 로 기다린다. 앱은 usb 스레드가 그 사이 `tud_task()` 를 돌려 비우지만 부트로더는 아무도 돌리지 않아 100 ms 뒤 남은 것을 버렸다. RTOS 가 없으면 기다리는 동안 `tud_task()` 를 부른다
- **`log boot` 가 비어 보였다** — 내 시험 스크립트가 `\r\n` 을 보내 남은 `\n` 이 "키를 눌렀다" (`cliKeepLoop`) 로 보여 바로 멈췄다. 부트로더 문제가 아니다. `\r` 만 보내면 된다 (앱도 같다)
- `CFG_TUSB_OS=OPT_OS_NONE` 을 CMake 로 주니 SDK 값과 겹쳐 경고 → SDK 기본 `OPT_OS_PICO` 그대로 (앱과 같다, 루프에서 돌려도 된다)
- 시험 명령 하나가 표준 입력을 기다려 백그라운드 빌드가 멈춰 있었다 (내 실수) — 끊고 다시

## 6. 검증 (보드)

```
cd firmware/mono42-boot
cmake -S . -B build -G Ninja && cmake --build build
python3 ../firm-sdk/tools/flash.py build/src/mono42-boot.uf2     # 3.6 초 (UF2 144 KB)
```

| 항목 | 결과 |
|---|---|
| 포트 | `/dev/cu.usbmodem…01` · `…03`, 설명 `MONO42-BOOT`, PID 4D43 |
| `boot info` | 이미지 `0x10000000 ~ 0x10011844` 71,748 B (27 % of 256 KB), 플래시 배치 표 |
| `module info` | boot · cli · log · usb 모두 update yes · init OK |
| `log boot` | 배너 → reset → button → flash → st7305 (25 MHz) → `boot` → moduleInit (4) |
| 화면 | MONO42 / BOOTLOADER / 버전, USB · 이미지 크기, 16 MB 막대, 버튼 8 개 (캡처) |
| 다시 굽기 | 부트로더가 돌 때 `flash.py` 가 1200 bps 터치로 BOOTSEL — 버튼 없이 됨 |

**지금 보드에는 부트로더만 돈다.** 앱도 0 에서 시작하는 이미지라 부트로더가 앱 앞부분을 덮었다. 42 에서 앱을 `0x040000` 으로 옮길 때까지, 앱으로 돌아가려면 앱 UF2 를 구우면 된다 (부트로더가 덮인다). 자산 (글꼴) 은 그대로다.

굽기 시간 (UF2 크기에 거의 비례): 부트로더 144 KB 3.6 초 · 앱 1.4 MB 15.0 초 → 고정 약 2 초 + MB 당 약 9 초. BOOTSEL 디스크 복사 자체가 느리다 — 43 의 CDC 다운로드로 줄인다.

## 확인 필요

- [ ] 버튼을 눌렀을 때 화면의 칸이 채워지는지 (손으로)
- [ ] 42 · 43 을 넣은 뒤 크기 — 목표 128 KB 안 (나머지는 BLE · SD 몫)
- [ ] 드라이버가 두 벌이다. 앱에서 고친 버그는 부트로더에 손으로 옮긴다
- [ ] VS Code 태스크 · 워크스페이스 (앱의 `.vscode` · `prj/`) 는 아직 없다
