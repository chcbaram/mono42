# 26. FreeRTOS SMP

2026-12-15. 한 루프 (20 ~ 25) 에서 **FreeRTOS SMP (코어 2개)** 로 옮겼다. API 는 **CMSIS-RTOS2 (v2)**, 커널은 **공식 FreeRTOS-Kernel V11.3.3**.

## 1. 무엇을 왜

- 30번대 드라이버 (LCD · SD · 오디오) 는 기다리기 · 잠금 방식이 RTOS 유무로 달라진다. 그 전에 들인다 (00-context 결정).
- Lua 런타임 (50~) 이 한 프레임을 오래 도는 동안 USB · CLI · studio 가 살아 있어야 한다 → 태스크로 나눈다.
- **SMP** = 코어 두 개가 한 스케줄러를 같이 쓴다. 태스크는 기본으로 아무 코어에서나 돈다. Lua 처럼 한 코어에 묶고 싶은 것은 affinity 로 묶는다 (`configUSE_CORE_AFFINITY 1`, `vTaskCoreAffinitySet`).

### 고른 것과 이유

| | 고른 것 | 이유 |
|---|---|---|
| 커널 | 공식 FreeRTOS-Kernel **V11.3.3** 서브모듈 (`firm-sdk/FreeRTOS-Kernel`) | RP2350 포트 (`RP2350_ARM_NTZ`) 는 커널 안 `portable/ThirdParty/Community-Supported-Ports` 서브모듈에 있다. 라즈베리파이 포크 대신 공식 태그로 고정 |
| API | **CMSIS-RTOS2** (ARM CMSIS-FreeRTOS v11.3.3 래퍼) | 공용 `common/` 이 xiao 판 (v2 를 쓴다). 이전 프로젝트들은 v1 이 많았지만 v1 은 유지보수가 끝났고, 실제로 쓰는 API (`osThreadNew` · `osDelay` · 뮤텍스 · 세마포어) 는 적어 옮기기 쉽다 |
| 배치 | 설정 · 훅은 `bsp/rtos/`, 래퍼는 `lib/cmsis_rtos2/` (원본 그대로), 스레드 등록은 공용 `osal/thread.h` (xiao 그대로) | 보드 의존 (틱 · 훅) 은 bsp, 공용 헤더는 고치지 않는다 |
| 틱 | SysTick 을 **1 MHz tick 생성기** (CLKSOURCE 0) 로 | 포트 기본은 clk_sys 로 LOAD 를 계산한다. `clock set` 으로 클럭을 바꾸면 틱이 틀어진다. tick 생성기는 clk_ref (12 MHz) / 12 라 클럭과 상관없다. `vPortSetupTimerInterrupt` (weak) 를 `rtos.c` 에서 덮는다 |
| USB | TinyUSB 는 SDK 기본 `OPT_OS_PICO` 그대로, **usb 스레드**가 `tud_event_hook_cb` → 세마포어로 깨어 `tud_task()` | `OPT_OS_FREERTOS` 로 바꾸려면 SDK 가 넣는 `-DCFG_TUSB_OS` 를 뒤집어야 한다. 이벤트 훅으로 같은 효과 (인터럽트 → 태스크에서 `tud_task`). pico-sdk `stdio_usb` 는 같은 일을 낮은 우선순위 소프트웨어 IRQ 로 하지만, 태스크라야 CDC 콜백에서 잠금 · `delay` 를 쓸 수 있다 |
| 플래시 | `flash_safe_execute` 그대로 | pico-sdk 가 FreeRTOS SMP 를 알아보고 (`PICO_FLASH_SAFE_EXECUTE_USE_FREERTOS_SMP`) 다른 코어를 멈췄다가 풀어 준다 |

### 스레드

| 이름 | 우선순위 | 스택 | 하는 일 |
|---|---|---|---|
| main | Normal | 2 KB | `hwInit` → `apInit` → `apMain` (LED · 버튼 표시) |
| usb | AboveNormal | 2 KB | `usbWaitEvent(10)` → `usbUpdate()`. 이벤트가 없어도 10 ms 마다 깬다 (1200 bps 터치 → BOOTSEL 을 늦게 처리) |
| cli | Normal | 4 KB | CDC 0 CLI. 포트가 새로 열리면 프롬프트를 다시 |
| log | BelowNormal | 1.5 KB | `logWait(100)` → `logUpdate()` (CDC 1 LOG 패킷) |
| Tmr Svc · IDLE0 · IDLE1 | | | 커널 |

값은 `hw_def.h` 의 `_HW_DEF_THREAD_*`.

### 모듈 자동 등록 (`MODULE_DEF`, 2026-12-15 제안 · 확인)

usb · cli · log 스레드는 `ap.c` 가 직접 만들지 않고 각 모듈이 스스로 등록한다 (xiao 와 같다). 기능을 더할 때 `ap.c` 를 고치지 않고 파일만 넣으면 된다.

| 파일 | |
|---|---|
| `ap/modules/module.h` · `module.c` | xiao 그대로. `.module` 섹션의 `_smodule ~ _emodule` 을 훑어 우선순위 순으로 `init`, CLI `module info` |
| `ap/modules/common/{usb,cli,log}/*_mgr.c` | xiao 에서 가져와 이름만 바꿈 (`_m` → `_mgr`, `xxxModuleInit` → `xxxMgrInit`, 아래 이름 규칙). usb 는 스레드 몸통이 `usbWaitEvent(10)` → `usbUpdate()` |
| `bsp/ldscript/section_extra_post_text.incl` | `.module` 섹션 (이 보드 전용) |

- **링커**: pico-sdk 2.3.0 의 기본 링커 스크립트는 조각 (`script_include/*.incl`) 으로 나뉘어 있고, `section_extra_post_text.incl` (비어 있음) 을 덮어 플래시에 섹션을 더하라고 열어 두었다. `pico_add_linker_script_override_path` 로 `bsp/ldscript` 를 먼저 보게 한다. SDK 링커 스크립트 전체를 복사하지 않는다.
- 조각 파일은 `SECTIONS { }` 로 감싸고 영역은 별칭 `TEXT_STORE` 를 쓴다 (안 감싸면 `ld: syntax error`).
- **이름 규칙 (2026-12-15 바꿈, xiao 와 다르다)**: 파일은 폴더 이름 = 파일 이름, hw · common 에 같은 이름이 있으면 `_mgr` (`cli_mgr.c`). 함수는 모든 모듈이 `.init = xxxMgrInit`, `.update = xxxMgrUpdate`, 스레드 본체 `xxxThread`. `MODULE_DEF(cli)` 와 `module info` 이름 (`cli`) 은 그대로. hw 드라이버 `cliInit()` 과 ap 모듈 `cliMgrInit()` 이 이름만으로 갈린다.
- `logBoot(false)` 는 `hwInit` 끝에서 `apInit` 의 `moduleInit()` · `threadBegin()` 뒤로 옮겼다 → `log boot` 에 모듈 결과 · 스레드 생성 · 남은 힙까지 남는다.

### 바뀐 곳

- `main.c` — `bspInit` → `osKernelInitialize` → main 스레드 → `osKernelStart`.
- `bsp.c` — `delay()` 는 스케줄러가 돌면 `osDelay`, 아니면 `busy_wait_ms`. `cliLoopIdle()` 은 없앴다.
- `log.c` — xiao 원본으로 (뮤텍스 + `logWait` 세마포어).
- `button.c` — 공유본 복사를 인터럽트 막기 → **하드웨어 spin lock** (다른 코어의 태스크가 읽을 수 있다).
- `fault.c` — Ctx 에 태스크 이름과 코어 (`cli@c0`, `exc 15@c1`, 스케줄러 전 `main@c0`).
- `thread info` 에 `tick` (RTOS 틱 · millis 비교), `usb info` 에 `wake / 1s` (usb 스레드가 1 초에 몇 번 깨는지).

## 2. 막혔던 지점

- **SysTick 핸들러가 두 개.** CMSIS 래퍼가 `CMSIS_device_header` 로 칩 헤더를 넣으면 `SysTick_Handler` 가 포트 것과 겹친다 → `bsp/rtos/cmsis_device.h` (`cmsis_compiler.h` 만) 를 가리킨다.
- **`INCLUDE_vTaskDelayUntil`** — V11 은 `INCLUDE_xTaskDelayUntil` 과 같이 정의하면 `#error`. v 쪽을 뺐다.
- **`configCPU_CLOCK_HZ` 없음** — `cmsis_os2.c` 의 `osKernelGetSysTimerFreq()` 가 쓴다. 이름과 달리 SysTick 계수 단위로 쓰이므로 1 MHz (`configSYSTICK_CLOCK_HZ`) 로 둔다. clk_sys 로 두면 `osKernelGetSysTimerCount()` 해석이 틀린다.
- **`thread task` 에서 usb 가 늘 `X` (실행 중)** — 바쁘게 도는 줄 알았으나, 목록을 CDC 로 보내는 순간이라 깨어 있던 것. `usb info` 의 `wake / 1s` 로 쟀다: 쉴 때 이벤트 2 · 시간 초과 99 (= 10 ms 마다 한 번) → 잠들어 있다.

## 3. 잰 값 (2026-12-15, 보드에서)

| 항목 | 값 |
|---|---|
| 빌드 | FLASH 94,780 B, RAM 120,568 B (힙 64 KB 포함). 경고 없음 |
| 남은 힙 | 47,776 B (스레드 4 + 커널 태스크 뒤) |
| 스택 남은 양 (`thread info`) | usb 1724/2048, cli 3616/4096, log 1212/1536 |
| 틱 | 150 MHz: tick 5516, millis 5748 → `clock set 300` 10 초 뒤 tick 15713, millis 15944. 차이 231 ms 그대로 (스케줄러 시작 전 시간) → **클럭을 바꿔도 1 ms** |
| `flash test` @ 300 MHz | 지우기 58.8 ms, 쓰기 7.5 ms, verify · blank OK. USB 그대로 연결 |
| `clock bench` @ 300 MHz | CRC 2049 µs, 플래시 1 MB 31.1 ms (25 와 같은 수준) |
| `fault test udf` | Ctx `cli@c0`, CFSR 0x00010000, 리셋 뒤 `fault info` 로 읽힘 |
| usb 스레드 | 쉴 때 1 초에 이벤트 2 · 시간 초과 99 |
| 1200 bps 굽기 | 세 번 모두 버튼 없이 |
| `module info` | usb (pri 1) · log (2) · cli (6) 모두 OK, `.module` 0x100155F0 에 3 × 48 B |
| `button event` (손으로) | 8개 모두 · 누름 28 번 pressed/released 짝이 맞음, 채터링 없음 (37 ~ 148 ms, 첫 리피트 60 ms 라 repeat 1 씩) |

## 4. 검증 방법

```
module info      # 등록된 모듈 · 우선순위 · init 결과
thread info      # 스레드 · 스택 · core mask · tick 과 millis
thread task      # 커널 태스크 목록 · 남은 힙
usb info         # wake / 1s — 시간 초과 ≈ 99, 이벤트는 몇 개
clock set 300    # 그 뒤 thread info 의 tick − millis 가 그대로인지
flash test       # SMP 에서 flash_safe_execute
fault test udf   # 리셋 뒤 fault info 의 Ctx 가 태스크 이름@코어
```

## 확인 필요

- `fault test panic` · 코어 1 에서 난 폴트 (`@c1`) 는 아직 안 봤다.
- 스택 오버플로 · malloc 실패 훅 (`rtosFatal`) 을 일부러 일으켜 보지 않았다.
- Lua 태스크를 어느 코어에 묶을지 (50 / 55).
