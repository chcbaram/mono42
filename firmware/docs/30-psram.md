# 30. PSRAM · 할당기

2026-12-15. APS6404L 8 MB (QMI CS1 = GPIO0) 를 켜고, 속도를 재고, 할당기 두 가지를 만들었다.
- **`mem`** — 공용 `mem.h` 의 PSRAM 범용 힙
- **`mpool`** — 두 단계 풀 (SRAM 먼저 → PSRAM), 50 의 Lua 할당기 자리

## 1. 무엇을 왜

### PSRAM 켜기 — SDK `hardware_psram`

pico-sdk 2.3.0 이 PSRAM 을 다 해 준다. 보드 헤더 (`bsp/board/mono42.h`) 에 두 줄만 둔다.

```c
#define PICO_PSRAM_CS_PIN       MONO42_PSRAM_CS_PIN      // 0
// pico_cmake_set_default PICO_PSRAM_SIZE_BYTES = (8 * 1024 * 1024)
```

- **main() 전**: `runtime_init_setup_psram()` 이 CS1 · QPI 모드 · 타이밍 (부팅 150 MHz 기준 분주 2) 을 잡는다.
- **링커**: PSRAM 영역 0x11000000 (8 MB). SDK `__psram` / `__uninitialized_psram(group)` 변수가 들어간다.
- **플래시 쓰기 뒤**: SDK 가 XIP 를 다시 켤 때 `flash_set_qmi_cs1_setup_function` 으로 PSRAM 설정도 다시 넣는다 (아래 클럭과 엮임).

### 클럭을 바꿀 때 PSRAM 타이밍

타이밍 (분주 · RXDELAY · MAX_SELECT · MIN_DESELECT) 이 clk_sys 주기 단위다. 25 의 `clockApplySys()` 에 더했다.
- 식은 SDK `psram_configure_params()` 와 같다 (최대 133 MHz, CS 최대 8 µs, 최소 해제 18 ns). 300 MHz 에서 분주 3 (SCK 100 MHz), RXDELAY 3, MAX_SELECT 37, MIN_DESELECT 4.
- 바꾸는 동안은 두 클럭 모두에서 안전한 값: 분주 · RXDELAY 는 빠른 쪽, MAX_SELECT 는 작은 쪽, MIN_DESELECT 는 큰 쪽. 끝나면 새 값.
- `psram_set_params()` 로 SDK 에도 알린다 → 플래시를 쓴 뒤 SDK 가 다시 켤 때 같은 값.
- `flash_safe_execute()` 안이라 다른 코어는 서 있다 (25).

### 공용 `psram.h` (FRDM-IMXRT1186 판, 2026-12-15 선택)

판이 셋이었다 (NUCLEO-C5 등 `Read/Write/XipMode`, stm32h7-wifi, IMXRT). RP2350 PSRAM 은 늘 메모리처럼 보여 (XIP) IMXRT 판이 맞다: `psramInit · psramIsInit · psramGetAddr · psramGetLength` + `PSRAM_BSS`.
- `psramGetAddr()` / `psramGetLength()` = PSRAM 전체 (0x11000000, 8 MB).
- `PSRAM_BSS` (`.psram_bss`) 는 SDK 섹션 이름과 달라 링커 조각 `bsp/ldscript/section_extra_post_data.incl` 로 SDK PSRAM 섹션 뒤에 둔다. `psramInit()` 이 0 으로 채운다. 확인용 변수 `bss_check` (32 B) 를 `psram info` 가 보인다.
- 주소 상수 (0x11000000 캐시 · 0x15000000 비캐시) 는 RP2350 것이라 공용 헤더에 두지 않고 `psram.c` 안에.

### 할당기 — TLSF (2026-12-15 제안 · 확인)

| | 무엇 | 어디 |
|---|---|---|
| TLSF 3.1 | mattconte/tlsf 원본 (BSD-3). 할당 · 해제가 블록 수와 상관없이 일정 (O(1)), 조각남이 적다 | `lib/tlsf/` (`SOURCES.md`) |
| `mem` | 공용 `mem.h` 그대로. 구현은 다른 프로젝트의 연결 리스트 대신 TLSF. `psramInit()` 이 정적 변수 뒤 빈 곳 전부 (8188 KB) 로 `memInit()`. FreeRTOS 뮤텍스로 잠근다 (인터럽트에서 부르면 안 된다) | `hw/driver/mem.c` |
| `mpool` | 두 단계 풀. SRAM 몫 (malloc) 에서 먼저, 모자라면 PSRAM 몫 (memMalloc). 블록은 주소로 가린다. `realloc` 이 SRAM 에서 안 되면 PSRAM 으로 옮긴다. 잠금 없음 (풀 하나 = 스레드 하나) | `hw/driver/mpool.h/.c` (보드 전용 헤더) |

- 왜 TLSF: Lua 는 작은 블록을 프레임마다 수백 ~ 수천 번 받고 돌려준다. 연결 리스트는 블록 수만큼 훑는다.
- 왜 두 단계: PSRAM 은 캐시를 놓치면 SRAM 보다 10 ~ 14 배 느리다 (아래). 작은 게임은 SRAM 안에서, 큰 게임도 돈다 (studio `12-device-speed.md` 「메모리 배치」).
- TLSF 관리 구조 (약 3 KB) 는 늘 SRAM (malloc). 할당마다 보는 표라 PSRAM 에 두면 느리다.
- 50 에서는 `M42_REALLOC` → `mpoolRealloc` (lua_Alloc 과 같은 뜻) 연결만.

#### 그림으로 보기

**어디에 있나** — 할당마다 보는 표는 SRAM 에, 나눠 줄 메모리는 PSRAM 에 있다. `mpool` 은 만들 때 `mem` 에서 PSRAM 몫을 통째로 받아 그 안을 다시 나눠 준다.

![TLSF 표와 메모리의 위치](images/30-tlsf-layout.svg)

**찾기** — 빈 블록을 훑지 않고, 크기로 표의 칸을 계산해 바로 꺼낸다.

![600 B 를 받을 때 표에서 칸을 찾는 순서](images/30-tlsf-search.svg)

**나누기 · 합치기** — 남는 부분은 다시 빈 블록이 되고, 돌려준 블록은 옆의 빈 블록과 합친다.

![블록 나누기와 합치기](images/30-tlsf-split-merge.svg)

### 코드를 SRAM 에서 돌리기 — 파일 단위

SDK 링커 조각 `default_text_excludes.incl` 을 덮어 (`bsp/ldscript/`) 파일을 플래시 `.text` 에서 빼면, 그 코드는 `.data` 로 가 부팅 때 SRAM 으로 복사되어 돈다. 소스를 고치지 않는다. 지금은 `tlsf.c` 만 (2.5 KB). 50 · 55 에서 Lua VM 파일들도 같은 방법. 패턴은 오브젝트 이름 `*tlsf.c.o` (`.obj` 아님).

## 2. 막혔던 지점

- **캐시 일관성** — `mem test` (캐시 주소로 씀) 직후 `psram test` (비캐시 주소로 씀) 가 err 25. 캐시에 dirty 로 남은 줄이 나중에 PSRAM 으로 나가며 비캐시로 쓴 값을 덮었다. → 비캐시 접근 앞뒤로 `xip_cache_clean_all()` (RP2350 은 내보내기 + 비우기, E11). 범위 함수는 캐시 줄 (8 B) 마다 돌아 8 MB 에는 느리다. **DMA 로 PSRAM 을 다룰 때도 같다.**
- **`psram test` 가 mem 힙을 덮는 문제** — 처음엔 빈 곳 전체를 시험했다. mem 힙이 생긴 뒤에는 mem 에서 가장 큰 덩어리를 받아 시험하고 돌려준다 (그래서 `mem info` 의 fail 이 1 오른다 — 8 MB 를 먼저 시도).
- **링커 조각** — `SECTIONS { }` 로 감싸고 영역은 SDK 별칭 (`TEXT_STORE`, `PSRAM`). 오브젝트 이름은 `.c.o`.
- **SRAM 비교 버퍼를 정적으로 잡아 RAM +64 KB** — bench 동안만 malloc 으로.
- **`bspInit()` 이 두 번 불렸다 (26 부터)** — `main()` 과 `hwInit()` 둘 다. 1 ms 반복 타이머가 둘이 되어 swtimer 가 1 ms 에 두 번 돌았다 (부팅 5.7 초에 10,944 번). 버튼 디바운스 · 리피트가 절반이었다. `hwInit` 에서 지웠다 (xiao 처럼). `thread info` 의 tick 줄에 swtimer 수를 더해 세 시간 기준 (RTOS 틱 · millis · swtimer) 을 같이 본다. 고친 뒤 `button event` 를 손으로 (2026-12-15): 8개 · 누름 40 번 짝 맞음, 60 ms 보다 짧은 누름 (46 ms) 만 repeat 이 없다 → 첫 리피트 60 ms 가 제 시간.

## 3. 잰 값 (2026-12-15, 300 MHz, PSRAM SCK 100 MHz)

### PSRAM 접근 (`psram bench`)

| 접근 | SRAM | PSRAM 캐시 | PSRAM 비캐시 |
|---|---|---|---|
| 순차 쓰기 256 KB | 118 MB/s | 10.8 MB/s | 34.5 MB/s |
| 순차 읽기 256 KB | 175 MB/s | 26.5 MB/s | 33.1 MB/s |
| 흩어진 읽기, 8 KB 안 | 29 ns | 41 ~ 46 ns | |
| 흩어진 읽기, 1 MB 범위 | | **413 ~ 424 ns** | 290 ns |

- 캐시를 놓치면 SRAM 의 10 ~ 14 배. 캐시를 거친 쓰기는 줄 채우기 · 내보내기 때문에 비캐시보다 3 배 느리다 → 큰 버퍼를 한 번에 채울 때는 비캐시 (+ 앞뒤 캐시 정리).
- `psram test` (8 MB, 쓰기 + 읽어 맞추기): 150 · 200 · 300 MHz, 플래시 쓰기 뒤 모두 오류 0. 300 MHz 에서 8 MB 쓰기 215 ms, 읽기 + 검사 266 ms.

### 할당기

- `mem test` (5,000 번, 1 B ~ 32 KB 섞음, 내용 검사): 오류 0, 끝나고 쓴 양 0, `tlsf_check` OK.
- `mpool bench` (20 만 번, 칸 2,048, 70 % 16 ~ 48 B · 25 % ~ 256 B · 5 % ~ 2 KB, 10 % 는 realloc 으로 키움, 한 번마다 흩어진 읽기 4 번, 살아 있는 양 최고 168 KB):

| 풀 | TLSF 플래시 | TLSF SRAM |
|---|---|---|
| SRAM 256 KB 만 | 4,978 ns/op | 5,115 |
| PSRAM 2 MB 만 | 15,865 (3.2 배) | 14,741 |
| 섞음 (SRAM 64 KB + PSRAM) | 11,047 | 10,470 |

- 섞음: SRAM 몫 최고 63 KB, PSRAM 108 KB, spill 9,769 · move 1,884. 모든 경우 내용 오류 0, 끝나고 남은 양 0.
- 한 번의 시간은 블록 내용을 채우고 검사하는 몫이 크다 → 할당기 자체의 차이는 작게 보인다. TLSF 를 SRAM 에 두니 PSRAM 쪽이 5 ~ 7 % 줄었다 (캐시를 덜 다툼). 2.5 KB 라 SRAM 에 둔다.
- 192 KB SRAM 풀은 최고 170 KB 에서 조각나 25 번 실패 → bench 는 256 KB.

## 4. CLI

```
psram info          # 크기 · 정적 변수 · PSRAM_BSS 확인 · 타이밍
psram test [n]      # mem 에서 가장 큰 덩어리를 받아 쓰고 읽어 맞추기
psram bench         # SRAM · PSRAM 캐시 · 비캐시
mem info            # 힙 범위 · 쓴 양 · 최고 · 실패 · tlsf_check
mem test [n]
mpool bench [n]     # SRAM 만 · PSRAM 만 · 섞음
clock info          # psram 줄 (타이밍)
thread info         # tick · millis · swtimer
```

## 5. 검증 방법

1. `log boot` — `psramInit()` 8192 KB · SCK 100 MHz, `memInit()` 8188 KB.
2. `psram info` — `psram_bss ... zero`, timing `0x604A4303`.
3. `psram test 2` · `mem test` · `mpool bench` — 오류 0, 남은 양 0.
4. `clock set 150` → `psram test 1` → `clock set 300` → `psram test 1` → `flash test` → `psram info` (타이밍 그대로).
5. `thread info` — tick · swtimer 가 같이 간다.

## 확인 필요

- **50 에서 SRAM 풀 크기** — Lua 를 붙여 게임별로. RAM 은 지금 정적 124 KB, 나머지가 malloc (SDK 힙).
- `mem` 을 인터럽트에서 부를 일이 생기면 (DMA 완료 등) 잠금을 다시 본다.
- 캐시 정리를 범위로 할지 (작은 DMA 버퍼) — 31 LCD · 33 오디오에서.
- PSRAM 을 133 MHz 쪽으로 (300 MHz 에서는 분주 3 = 100 MHz 가 최선. 266 MHz 면 133).
