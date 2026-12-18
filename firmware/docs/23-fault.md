# 23. 폴트 기록

> HardFault · SDK `panic()` · `assert` · `_exit` 를 리셋을 넘는 RAM 에 기록하고 리셋한다. 다음 부팅의 로그와 CLI `fault info` 로 본다. xiao 24 의 `fault.c` 를 RP2350 · RTOS 없음에 맞췄다 (2026-12-15, `V261215R2`).
> 리셋 원인 (watchdog scratch [0..1]) 은 20 에서 했다 → [20-skeleton.md](20-skeleton.md). 관련: xiao `firmware/docs/24-reset-fault.md`

---

## 1. 무엇을 왜

디버거 없이 보드가 죽은 자리를 알려면, 죽을 때 레지스터를 남기고 리셋한 뒤 다음 부팅에서 읽어야 한다.

| 파일 | 내용 |
|---|---|
| `common/hw/include/fault.h` | xiao 판 **그대로 복사** (공용 헤더를 고치지 않았다). `task` 칸에는 스레드 이름 대신 문맥을 적는다 |
| `hw/driver/fault.c` | RP2350 판 (아래) |
| `hw/hw_def.h` | `_USE_HW_FAULT` · `_USE_CLI_HW_FAULT` |
| `hw/hw.c` | `resetLog()` 뒤에 `faultInit()` — 지난 기록이 있으면 부팅 로그에 찍는다 |
| `src/CMakeLists.txt` | `PICO_PANIC_FUNCTION=faultPanic` |

### 폴트가 들어오는 길

| 경로 | 걸리는 곳 | 하는 일 |
|---|---|---|
| HardFault | `isr_hardfault` (SDK crt0 의 약한 벡터를 덮음, naked) | EXC_RETURN 으로 MSP/PSP 를 골라 쌓인 R0~R3 · R12 · LR · PC · PSR 을 넘긴다 |
| SDK `panic()` | `PICO_PANIC_FUNCTION=faultPanic` — SDK 가 `panic` 을 `faultPanic` 으로 가는 짧은 함수로 바꾼다 | 메시지 (`vsnprintf`, 31 글자) |
| `assert()` | newlib 약한 `__assert_func` 를 덮음 | `assert <함수>:<줄>`. **Release 는 NDEBUG 라 불리지 않는다** |
| `abort()` · `exit()` | 약한 `_exit` 를 덮음 (SDK 기본은 `bkpt` 로 멈춘다) | `exit <코드>` |

다음은 공통 (`faultReset`): 인터럽트 끄기 → NO_INIT 에 기록 (CFSR · HFSR · MMFAR · BFAR · 가동 시간 · 횟수 · 문맥) → 리셋 원인 `FAULT` · 폴트 횟수 +1 (scratch) → **LED 10 Hz 2 초** (`busy_wait_ms`, `delay()` 는 USB 를 돌리므로 안 쓴다) → `watchdog_reboot`.

- 문맥 (`Ctx`): RTOS 가 없어 스레드 이름 대신 `main` 또는 `exc <번호>` (16 이상은 IRQ 번호 + 16). HardFault 에서는 자기 자신 (3) 이 아니라 쌓인 PSR 의 IPSR 로 "어디서 났는지" 를 적는다.
- 기록 자리: `__uninitialized_ram(fault_log)` → `.uninitialized_data` (crt0 가 지우지 않는다), 지금 `0x20000110` · 112 B.
  - **2026-12-19 (53) 옮김**: 부트로더 (42) 의 `.data` 가 `0x20000110` 에서 시작해 리셋마다 기록을 덮었다. 지금은 SRAM 맨 끝 `0x2007FF00` (`MONO42_FAULT_LOG_ADDR`) — 앱 · 부트로더 링커가 같이 256 B 를 뺀다. `fault test udf` → 부트로더 → 앱에서 `fault info` 로 남는 것을 확인 ([53](53-cart-runner.md)).
- PC · LR 풀기: `arm-none-eabi-addr2line -f -e build/src/mono42-fw.elf <PC> <LR>`.

## 2. CLI

| 명령 | 내용 |
|---|---|
| `fault info` | 마지막 기록 (이번 부팅에 보고했는지 · 예전 것인지), 기록 주소 · 크기 |
| `fault clear` | 기록 지우기 |
| `fault test udf` | 없는 명령 (UDF) 으로 HardFault |
| `fault test panic` | `panic("CliTest %d", 42)` |

## 3. 검증 (2026-12-15, 보드에서)

| 시험 | 결과 |
|---|---|
| 빌드 | 경고 없음. FLASH 59,588 B · RAM 29,688 B. `nm` 으로 `isr_hardfault` · `_exit` · `__assert_func` 가 우리 것, `panic` → `bl faultPanic` 확인 |
| `fault test udf` | LED 2 초 깜빡이고 다시 붙음. `HardFault` · Ctx `main` · CFSR `0x00010000` (UNDEFINSTR) · HFSR `0x40000000` (FORCED). PC → `faultTestFunc` (`fault.c:267`), LR → `cliCmd` (`fault.c:306`). `reset info` → `FAULT` |
| `fault test panic` | `CliTest 42` · 횟수 2 (앞 기록에서 이어짐) |
| `reset reset` 뒤 | 기록 남음 (`from earlier boot`), 원인 `SOFT` — watchdog 리셋은 RAM 을 넘긴다 |
| UF2 굽기 뒤 | **기록 지워짐** (`no fault record`). scratch 의 부팅 횟수는 이어짐 (6 → 7) |

### UF2 굽기 뒤 지워지는 것

BOOTROM 이 UF2 를 받는 동안 SRAM 을 쓴다. 기록이 `0x20000110` (SRAM 맨 앞) 에 있어 덮인다. 굽고 나면 어차피 다른 펌웨어라 PC 가 뜻이 없으므로 문제로 보지 않는다. 다만 **부트로더 (40번대) 가 생기면 부트로더도 RAM 을 쓴다** — 그때 기록 자리를 두 이미지가 같이 비워 두는 곳 (xiao 처럼 RAM 위쪽) 으로 옮길지 정한다.

### UF2 굽기 뒤 리셋 원인이 비어 있다

굽고 나서 `reset info` 에 원인이 하나도 안 찍힌다 (`CHIP_RESET 0x00010000` = HAD_POR 만, scratch 매직이 살아 있어 POWER 는 뺀다). BOOTROM 이 리셋한 것이라 우리가 원인을 못 남긴다. 지금은 "원인 없음 = BOOTROM 재부팅 (UF2 굽기 등)" 으로 읽는다.

## 확인 필요

- **RESET 버튼 한 번 뒤** 기록과 scratch 가 남는지, 원인이 `PIN` 으로 나오는지 (qmk-link 는 RUN 리셋 때 scratch 가 지워진다고 적었다) — 손으로 눌러 봐야 한다. 2026-12-15 커버를 닫아 미뤘다 (다음에 열 때).
- ~~**전원 껐다 켠 뒤** `POWER` · 횟수 1 · 기록 없음~~ — **2026-12-15 확인.** 전원을 끄고 켜니 `reset info` 원인 `POWER` (`CHIP_RESET 0x00010000`), 횟수 18 → 1, `fault info` 는 `no fault record` (그 전 `cli@c0` 기록이 지워짐 — RAM 이라 맞다).
- 워치독 (앱이 멈췄을 때) — 아직 없다. 부트로더의 확인 · 되돌리기 (40번대) 때 xiao 47 처럼 더한다.
- 폴트 때 스택 위쪽 몇 워드 덤프 — 필요해지면.
