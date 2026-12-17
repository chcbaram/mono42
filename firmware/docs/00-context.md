# 00. 이어서 작업하기 위한 문서

> 저장소 코드를 읽어서는 알 수 없는 것 — 참조 프로젝트 경로, 확정된 결정과 그 이유, 열린 질문 — 을 모은다.
> 지금 상태와 다음 작업은 [README.md](README.md) 에 있다.

---

## 1. 이 프로젝트가 뭔가

MONO42 는 RP2350B 휴대용 게임기다 (4.2" RLCD 400×300 1비트, 버튼 8, 소리, IMU, microSD, BLE).
게임은 PC 앱 **mono42-studio** 에서 Lua 로 만들고, 시뮬레이터로 돌려 보고, USB 로 기기에 넣는다.
이 저장소는 기기 쪽 — **전용 부트로더 (`mono42-boot`) + 펌웨어 (`mono42-fw`)** — 다.

```
[mono42-studio (PC)] ──USB 컴포짓──┬── CDC 0  CLI (사람, baram-term)
                                   └── CDC 1  패킷 (studio · 다운로드 도구)
```

## 2. 참조 프로젝트

| 경로 | 무엇을 가져오나 |
|---|---|
| `~/hdd/git/qmk-link/firmware` | **RP2350 기준 구현.** `firm-sdk` (pico-sdk 서브모듈 · `.picotool` · `flash.py`), CMakeLists 골격, `src/` 계층 (main → bsp → hw → ap), 보드 헤더를 `src/bsp/board/` 에, USB 디스크립터 · 1200 bps 터치, `flash_safe_execute` 규칙, `upstream.json` + `fetch_upstream.py` |
| `~/hdd/git/xiao-stm32c5/firmware` | **USB 컴포짓 CDC × 2** (22 · 61), 장치 패킷 `02 FD` (61), 부트로더 · 업데이트 · 확인/되돌리기 (40~47), 버튼 드라이버 (23), **문서 방식** (번호 대역 · README 의 다음 작업) |
| `~/hdd/git/rp2350-pico2/firmware` | 원래의 RP2350 구조 (studio 04 문서가 가리킨 것). qmk-link 가 이것을 다듬은 판이라 qmk-link 를 따른다 |
| `~/hdd/git/mono42-studio` | **50 부터 `firm-sdk/upstream.json` 으로 리비전 고정 참조**. `docs/04-device.md` (기기 쪽 구조 안), `docs/00-handoff.md`, `docs/12-device-speed.md` (Pico 2 실측), `runtime/` (Lua 런타임), `tools/pico-bench/` (런타임을 pico-sdk 로 빌드하는 예), `crates/proto` |
| `~/hdd/git/nu40dk-kit/firmware/11_game` | **이전 게임기** (nRF52840 · Zephyr, 400×300 1비트 e-paper, MAX98357). 계층 · 이름 규칙이 같다. 런처 + `app_api.h` (52), GB 에뮬레이터 Walnut-CGB + minigb_apu (56), I2S · 믹서 (33), 파일 · FatFs 감싸기 (32), 최적화 재는 법 (55), Xbox BLE 패드 (35, nRF 쪽), `MODULE_DEF` 자동 등록 (구조 — 들이려면 확인). 가져오지 않는 것: e-paper 구동 · 캘리브레이션, 한글 폰트 (런타임 폰트를 쓴다), Zephyr 설정 · 파티션 |
| `~/hdd/git/esp32-s3-rlcd` | 4.2" RLCD (ST730x) DTS 설정값 — 실제로 뜬 값 |
| `~/hdd/develop/zephyr-home/zephyr-4.4.0/zephyr/zephyr/drivers/display/display_st730x.c` | ST730x 초기화 순서 · 1비트 데이터 형식 |

## 3. 확정된 결정과 이유

| 날짜 | 결정 | 이유 |
|---|---|---|
| 2026-12-14 | **pico-sdk 는 qmk-link 방식** — `firmware/firm-sdk/pico-sdk` 서브모듈 2.3.0 고정, `lib/tinyusb` 만, `PICO_SDK_PATH` 안 씀 | 부트로더 · 펌웨어 · 시험 펌웨어가 한 벌을 같이 보고, 클론하면 같은 판이 나온다. 환경변수 방식 (rp2350-pico2) 은 PC 마다 판이 달랐다 (studio pico-bench 2.1.1). 파일 복사 방식 (xiao) 은 pico-sdk 의 CMake 구조와 맞지 않는다 |
| 2026-12-14 | **Lua 런타임은 복사하지 않고 참조** — `upstream.json` 에 mono42-studio 커밋 SHA 고정 (sparse `runtime`), 같이 개발할 때는 `-DM42_RUNTIME_DIR=` 로 로컬 트리 | 런타임은 시뮬레이터와 기기가 같이 쓰는 소스 한 벌이다. 고치는 곳은 늘 studio 저장소 (`cargo test` + `arm-check.sh`). 펌웨어에 복사본을 두면 갈라진다 |
| 2026-12-14 | **USB 는 컴포짓 CDC × 2** — CDC 0 CLI 전용, CDC 1 패킷 (xiao 61 의 `02 FD`) | 사람이 쓰는 CLI 와 studio 의 패킷이 섞이지 않는다. 부트로더도 같은 패킷을 쓴다 |
| 2026-12-14 | **문서는 xiao 방식** — 번호 대역, README 의 현재 상태 · 다음 작업 · 로드맵 | 단계가 많고 (부트로더 · 런타임 · studio) 대역으로 나누면 찾기 쉽다 |
| 2026-12-14 | **공용 부분 (`src/common` 헤더 · 공용 구조) 은 바꾸거나 더하기 전에 사용자에게 제안하고 확인받는다** | 다른 baram 프로젝트와 같이 쓰는 자산이다. 프로젝트마다 갈라지면 유지가 안 된다 (사용자 지시) |
| 2026-12-14 | 정식 골격 전에 **시험 펌웨어 (`examples/`) 로 버튼 · LCD 부터** | 공용 헤더 결정을 기다리지 않고 보드부터 확인한다 (사용자 요청). → [03](03-bringup-probe.md) |
| 2026-12-14 | **공용 `src/common` 은 xiao-stm32c5 판을 그대로** (헤더 + `hw/src` 의 cli · cli_gui · swtimer). 구현 (`hw/driver`) 은 qmk-link 의 RP2350 코드를 옮긴다 | xiao 판에 CDC × 2 (`cdc.h` · `uartSetDriver`) · `button.h` · 패킷 (`cmd.h`) 이 이미 있어 공용 헤더를 새로 만들 일이 거의 없다 (사용자 결정) |
| 2026-12-14 | **RTOS 없이 한 루프** (qmk-link 방식) 로 시작 — `delay()` 가 `cliLoopIdle()` 을 돌린다 | 20 · 21 은 이걸로 충분하다. FreeRTOS 로 갈지는 30번대 전에 다시 본다 |
| 2026-12-15 | **FreeRTOS SMP 를 26 에서 들인다** (25 클럭 다음, 30번대 드라이버 전) | 드라이버의 기다리기 · 잠금 방식이 RTOS 유무로 달라져 30번대 뒤에 바꾸면 다 다시 고친다. Lua 런타임 (50~) 이 한 프레임을 오래 도는 동안 USB · CLI · studio 가 살아 있으려면 태스크를 나누는 게 가장 단순하다. 오디오 믹서 · 코어 1 그리기 (55) 도 태스크가 자연스럽다. 틱이 클럭을 따라가므로 25 다음 |
| 2026-12-15 | **API 는 CMSIS-RTOS2 (v2), 커널은 공식 FreeRTOS-Kernel V11.3.3** | 이전 프로젝트들은 v1 이 많았으나 공용 `common/` 이 xiao 판 (v2) 이고, v1 은 유지보수가 끝났다. 실제로 쓰는 API 가 적어 옮기기 쉽다. 커널은 라즈베리파이 포크 대신 공식 태그 (RP2350 포트는 Community-Supported-Ports 서브모듈) |
| 2026-12-15 | **SysTick 은 1 MHz tick 생성기로** (clk_sys 아님) | `clock set` 으로 클럭을 바꿔도 틱이 1 ms 로 남는다 (26) |
| 2026-12-15 | **TinyUSB 는 `OPT_OS_PICO` 그대로, 이벤트 훅으로 usb 스레드를 깨운다** | SDK 가 넣는 `CFG_TUSB_OS` 를 뒤집지 않고 같은 효과. 태스크라 CDC 콜백에서 잠금 · delay 가 된다 (26) |
| 2026-12-15 | **모듈 자동 등록 `MODULE_DEF` (xiao 그대로)** | 기능이 늘어도 `ap.c` 를 고치지 않는다. `.module` 섹션은 SDK 2.3.0 링커 확장 자리 (`section_extra_post_text.incl`) 로 더해 SDK 링커 스크립트를 복사하지 않는다 (26) |
| 2026-12-15 | **부팅 클럭 300 MHz (1.30 V), 실행 중에는 바꾸지 않는다** | 게임 성능 (CPU 2.0×) 을 우선했다. 실행 중에 바꾸면 clk_peri 가 따라 바뀌어 SPI · I2S · PIO 분주를 다시 맞춰야 한다. 오버클럭 · 최대 전압 · 전력 2.8 배 (코어) 위험은 알고 고른 것 — 34 에서 전류 · 발열을 재고 문제면 250 으로 (25 「부팅 클럭」) |
| 2026-12-15 | **공용 `psram.h` 는 FRDM-IMXRT1186 판** (`IsInit · GetAddr · GetLength` + `PSRAM_BSS`) | RP2350 PSRAM 은 늘 메모리처럼 보여 (XIP) `Read/Write/XipMode` 판이 맞지 않는다. 주소 상수는 칩 것이라 `psram.c` 안에 (30) |
| 2026-12-15 | **할당기는 TLSF (mattconte, 원본 `lib/tlsf`)** — 공용 `mem.h` 는 PSRAM 범용 힙, 두 단계 풀 `mpool` (SRAM → PSRAM) 은 보드 전용 | Lua 는 작은 블록을 아주 자주 받는다 (연결 리스트는 블록 수만큼 훑음). PSRAM 은 캐시를 놓치면 SRAM 의 10 ~ 14 배 → SRAM 먼저. 공용 `mem.h` 는 영역 하나라 두 단계를 못 담아 보드 전용 `mpool` 로 (30) |
| 2026-12-15 | **`hwInit` 은 `#ifdef` 없이 차례로 부른다** (xiao 처럼) | 이 펌웨어는 기능을 다 켠다. 끌 때는 `_USE_HW_*` 와 그 줄을 같이 지운다 |
| 2026-12-15 | **LCD 는 보드 전용 1비트 드라이버 `st7305`, 공용 `lcd.h` 는 지금 들이지 않는다. 그리기 API 는 런처 (52) 때 이 LCD 전용 `lcd.c` (1비트) 로** | 공용 `lcd.h` / `lcd.c` 는 RGB565 fb (400×300 이면 240 KB) 라 SRAM 에 못 두고 PSRAM 은 느리다. 런타임이 이미 1비트 fb 를 만든다 (사용자 결정, 31) |
| 2026-12-15 | **공용 `gpio.h` 는 rp2040_fw 판 (`uint8_t`)** | 사용자 결정. 많이 쓰는 판 (57개) 은 `bool` (31) |
| 2026-12-15 | **부팅 로고는 흰 바탕 · 1/2 크기, 부팅 뒤 기본 화면은 정보 화면** | 검은 바탕 · 큰 로고는 RLCD 에서 어색했다 (사용자). 정보 화면은 버튼 입력과 기능 상태를 디버거 없이 보는 눈 (31) |
| 2026-12-15 | **터치를 34 에서 당겨 먼저, 공용 `i2c.h` (64개 판) · `touch.h` (60개 판) 그대로** | 사용자 요청. 터치 IC 는 LCD 제조사 자료로 FT3269 (34) |
| 2026-12-15 | **터치는 INT 를 보고 읽는다** (0xA4 = 0, INT 가 High 면 묻지 않음) | 20 ms 마다 물으면 칩이 1 ~ 2 % NACK 했고 다시 읽어도 소용없었다. INT 를 보자 0 (34) |
| 2026-12-15 | **`hw_def.h` 의 설정값 없는 한 줄 정의는 위에 모은다** | 사용자 지시 (xiao 배치) |
| 2026-12-14 | watchdog scratch 는 **[0] [1] 만** 쓴다 | [2] [3] 은 BOOTROM 재부팅, [4]~[7] 은 `watchdog_reboot()` 이 쓴다. 실기에서 깨졌다 ([20](20-skeleton.md) 3절) |
| 2026-12-14 | LCD 방향 = **회전 2번** (화면 `(x,y)` → 패널 `(y, 399−x)`) | 실기에서 D-pad 좌우로 확인 |
| 2026-12-16 | **게임 기준은 27 fps** (studio `M42_FPS_DEFAULT` 27) | LCD 가 26.5 Hz (실측 26.7) 라 30 fps 게임은 늘 느리게 돈다. 이식할 때 지킬 것: `m42_vm_set_fps()` 는 `m42_vm_load()` 보다 먼저, 소리는 프레임 수가 아니라 I2S 가 필요한 만큼 `m42_snd_mix`, 시각은 RTC 로 가끔 `m42_clock_set`. `m42_vibe()` 를 `m42_vm_frame()` 뒤에 읽으면 37 ms 이하 진동은 켜지지 않는다 (시뮬레이터도 같다) |
| 2026-12-16 | **배터리로 돌 때 LED 는 완전히 끈다** | 전기를 아낀다. 잔량 · 충전은 화면에 나온다 ([34](34-sensors.md)) |
| 2026-12-16 | **ap 모듈 묶음은 `common` · `service` · `ui`** (`ui/launcher` · `ui/app/<이름>`) | ping-pet · convex · stm32h7-gfx 에서 쓰던 모양이다. 화면을 차지하면 `ui/app`, 화면 없이 뒤에서 돌며 앱이 불러 쓰면 `service`, 어느 보드에나 있는 기반이면 `common`. 검토하고 버린 이름: `board` (xiao 에서는 PC 에 알리는 장치 모듈이라는 뜻이고 `bsp/board` 와 겹친다), `device` (60 의 장치 프로토콜 `dev` 와 헷갈린다). 앞으로: `service/` 에 sound · storage · power · ble, `ui/app/` 에 game · gb · settings |
| 2026-12-16 | **SD 는 SDIO_RP2350 의 통신 부분만 + FatFs R0.15** | carlk3 는 CLK 가 D0−2 여야 해서 핀이 맞지 않는다. 카드 초기화는 새로 썼다 (원본은 섹터 0 을 다시 쓴다). 공용 `sd.h` · `fatfs.h` 는 11_game 판 그대로, `files.h` 는 `fopen` 등을 다시 정의해 들이지 않았다 ([32](32-sd.md)) |
| 2026-12-16 | **exFAT 은 지금은 끈다** | 특허 문제. 64 GB 이상 카드는 FAT32 로 포맷해 쓴다. 배포 전에 다시 정한다 |
| 2026-12-16 | **PC 에서 SD 로 넣는 길은 둘** — studio 전송 (61) 과 USB 드라이브 모드 (64) | 평소 게임은 61 (도는 중에도 되고 CRC 로 확인). 큰 파일을 한꺼번에 넣을 때는 64. 64 는 PC 가 카드를 통째로 쥐므로 게임 · 저장을 멈춘다 |
| 2026-12-16 | **설정은 `nvs` + littlefs 2.11, 내장 플래시 끝 60 KB** | SD 없이도 남아야 한다. littlefs 는 끊김 · 수명을 풀어 준다. 공용 `nvs.h` 는 nu54v-dk 판 (`nvsDel` 있음), `fs.h` 는 181 개 프로젝트 판 ([36](36-settings.md)) |
| 2026-12-16 | **소리는 스레드가 아니라 DMA 인터럽트가 섞는다** (PIO2 · `DMA_IRQ_3`, 코어 0), 기본 16 kHz. 공용 `i2s.h` · `mixer.h` 는 11_game 판 | 화면 · 게임이 길어져도 밀리지 않는다. 4 ms 마다 최대 38 us 라 인터럽트에서 해도 된다. 16 kHz 는 studio 런타임의 출력 속도. 헤더는 가장 많은 프로젝트가 쓰는 판 ([33](33-audio.md)) |
| 2026-12-17 → **2026-12-18 바꿈** | **게임은 `ap/modules/ui/app/game/` 아래: `game.h` · `m42/` (Lua, 50) · `gb/` (GB 에뮬레이터, 56) · `app_api.h` (56 으로 미룸)**. 런처는 `ui/launcher/` | 둘 다 런처가 골라 실행하는 게임이고 같은 앱 경계를 쓴다 (원래 안의 `emul/gb/` 대신). 처음 (12-17) 에는 `ap/modules/game/` 으로 확정했는데, 12-16 의 "화면을 차지하면 `ui/app`" 규칙과 어긋났다 (12-16 줄을 같이 고치지 않아 기록이 서로 달랐다). 게임도 런처에게서 화면 · 버튼을 넘겨받고 돌려주는 앱 (info 와 같다) 이고, 게임 스레드 · 측정은 Lua 게임 앱만 쓰는 내부라 `service` 가 아니다. GB · SD 카트가 들어오기 전에 옮겼다 (사용자 결정 2026-12-18, [50](50-runtime.md)) |
| 2026-12-17 | **런타임 스프라이트 공간 (128 KB) 은 PSRAM, Lua 힙 SRAM 몫 160 KB 는 부팅 때 받아 둔다** | 스프라이트 그리기 시간이 SRAM 과 같았고, 그만큼 힙 SRAM 몫을 늘리니 CUBE 가 25 ~ 35 % 빨라졌다. 게임마다 받으면 SRAM 이 쪼개져 크기가 줄었다 ([50](50-runtime.md)) |
| 2026-12-17 | **`PICO_MALLOC_PANIC=0`** — `malloc` 이 모자라면 NULL | SDK 기본은 panic 이라 Lua 힙 · 큰 버퍼를 못 받으면 리셋됐다. 부르는 곳은 모두 NULL 을 확인한다 ([50](50-runtime.md)) |
| 2026-12-18 | **런처: 카드 · 목록 두 보기 (SELECT 로 바꿈), 설정 · 정보는 START 메뉴, 모두 버튼으로** | 게임이 적을 때는 카드가 게임기답고, 많아지면 목록이 찾기 쉽다. 목록 끝에 설정 · 정보를 두면 게임이 많을 때 끝까지 내려가야 한다 (사용자 지적). 터치는 54 에서 덧붙인다 (사용자 결정, [52](52-launcher.md)) |
| 2026-12-18 | **런처 글자는 갈무리11 (12 px) 하나** | 갈무리11 굵게는 12 px 에서 받침 많은 한글의 획이 붙어 뭉쳤고, neodgm (16 px) 은 또렷했지만 안내줄과 달라 보였다. 통일성을 앞세웠다 (사용자 결정). galmuri11b · neodgm 은 게임용으로 런타임 내장 글꼴에 남는다 (studio `a1d841d`). neodgm 은 예약된 글꼴 이름 때문에 원래 이름으로 부르지 않는다 |
| 2026-12-18 | **표지는 기기가 게임을 화면 없이 30 프레임 돌려 찍는다. cart.json 표지는 53 에서 먼저 쓴다** | studio 변경 없이 모든 게임에 된다 (사용자 결정 "둘 다"). 1비트를 반으로 줄일 때 2 × 2 에 검정이 하나라도 있으면 검정 — 평균을 내면 글자가 사라졌다 |
| 2026-12-18 | **카트 표지 형식 = `cover.pbm`** (PBM P4, 200 × 150, 1 = 검정, 줄마다 25 B, MSB 왼쪽 — 기기 형식 그대로), cart.json `"cover": "cover.pbm"`. 53 에서 머리 (빈칸 · 줄바꿈 · `#` 주석은 PBM 규칙대로 건너뜀) 를 읽어 200 150 이 아니면 쓰지 않고 찍어 만든다 | 사용자 · studio 결정. 표준 형식이라 PC 에서 바로 열린다. studio 는 그림 생성 (로컬 ComfyUI + FLUX.2 klein 4B, Apache-2.0) 으로 큰 그림을 만든 뒤 1비트로 바꿔 미리보기 |
| 2026-12-18 | **그리기 API 는 `ap/modules/ui/gfx` (보드 전용, 버퍼를 인자로 받는 1비트 함수, `.m42f` 글꼴)** — 31 에서 말한 이 LCD 전용 `lcd.c` 를 이렇게. **`app_api.h` 는 네이티브 앱 (56) 때**, 지금은 `ui/app/game/game.h` (목록 · 실행 · 표지) | 공용 헤더를 건드리지 않는다. 런타임과 같은 글꼴 데이터를 그대로 읽어 한글이 된다. 지금 앱은 Lua 게임뿐이라 11_game `app_api_t` 가 할 일이 없다 |
| 2026-12-18 | **CLI 버튼 넣기는 `service/input` 의 `key` · `hold`** (51 의 `m42 key` · `m42 hold` 를 옮김) | 런처 · 게임 · 일시정지가 같은 입력을 본다. PC 에서 (Claude 도) 처음부터 끝까지 조작한다 |

## 4. 하지 않기로 한 것

- pico-sdk 무선 서브모듈 받기 — BLE 는 nRF52840 별도 칩.
- 런타임 소스를 펌웨어 저장소에 복사.

## 5. 열린 질문

| 질문 | 언제까지 |
|---|---|
| USB VID:PID (앱 · 부트로더 따로) — 지금은 `CAFE:4D42` 임시 | 배포 전 |
| CDC 1 을 연 직후의 첫 패킷을 도구가 놓치는 문제 (pyserial 은 열면서 입력을 비운다, [21](21-usb-cdc-cli.md)) — 도구에서 막을지 펌웨어가 기다릴지 | 60번대 |
| studio `crates/proto` 를 CDC 1 의 `02 FD` 패킷으로 (studio 00-handoff 5.6절은 CLI 글자 명령으로 적혀 있다) | 60번대 |
| pico-bench SDK (2.1.1) 를 2.3.0 으로 맞출지 (studio 04 문서는 2026-12-17 studio 가 참조 방식으로 고침) | 55 |
| 부트로더 메모리 맵 · RP2350 파티션 테이블을 쓸지. **플래시 자산 영역** (글꼴 1.6 MB · 박은 게임을 펌웨어와 따로, 머리에 버전 · 해시를 두고 다를 때만 다시 쓰기 — 사용자 제안 2026-12-18) 을 같이 정한다 | 40번대 |
| 디버그 프로브를 CN3 에 물릴 수 있는지 (SWD 굽기 · UART1 콘솔) | 필요할 때 |
| ap 모듈 이름 규칙 — 지금은 xiao 그대로 (겹치면 `_m`, `xxxModuleInit`). 검토한 안: 겹치면 `_mgr` + 모든 모듈 `xxxMgrInit` · `xxxMgrUpdate` (2026-12-15 바꿨다가 되돌림), 또는 입구 파일을 늘 `<이름>_mgr.c` | 모듈이 늘기 전 (31 ~ 50) |
