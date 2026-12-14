# 22. 버튼 드라이버

> 게임 버튼 8개를 `mono42-fw` 드라이버로 읽는다. xiao-stm32c5 의 `button.c` 구조를 그대로 두고 GPIO 와 스캔 원천만 RP2350 · RTOS 없음에 맞췄다 (2026-12-15).
> 관련: [01-board.md](01-board.md) (핀 · 회로) · [03-bringup-probe.md](03-bringup-probe.md) (시험 펌웨어 결과) · [20-skeleton.md](20-skeleton.md) (swtimer 1 ms 틱)

---

## 1. 무엇을 왜

- 공용 `common/hw/include/button.h` (xiao 판) 는 **고치지 않았다.** 상태 · 누적 카운터만 드라이버가 내고, 엣지는 읽는 쪽이 자기 스냅샷 (`button_input_t`) 과 비교해 만든다. 그래서 CLI 와 앱이 이벤트를 서로 뺏지 않는다.
- 보드에만 필요한 것은 `hw/driver/button.c` 와 `hw/hw_def.h` 에 두었다.

| 파일 | 바뀐 것 |
|---|---|
| `hw/hw_def.h` | `_USE_HW_BUTTON`, `HW_BUTTON_MAX_CH = BUTTON_PIN_MAX`, `ButtonPinName_t`, `_USE_CLI_HW_BUTTON`, 버전 `V261215R1` |
| `hw/driver/button.c` | xiao 판에서 GPIO · 스레드 · 임계구간만 바꿈 (아래) |
| `hw/hw.c` · `hw.h` | `swtimerInit()` 뒤에 `buttonInit()` |
| `ap/ap.c` | 버튼이 하나라도 눌려 있으면 LED 켜 둠 (USB 없이도 입력이 보인다) |

### 채널 순서

`BTN_UP · BTN_DOWN · BTN_LEFT · BTN_RIGHT · BTN_A · BTN_B · BTN_START · BTN_SELECT` (0~7).
studio 런타임 버튼 순서와 같다. 51 단계에서 `buttonGetData()` 를 그대로 `m42_btn_set(mask)` 에 넘길 수 있게 맞췄다. **순서를 바꾸면 런타임 쪽도 같이 바꿔야 한다.**

### xiao 판에서 바꾼 것

| | xiao (STM32C5 · FreeRTOS) | MONO42 (RP2350 · RTOS 없음) |
|---|---|---|
| 핀 | `HAL_GPIO_Init`, 내부 풀 지정 | `gpio_init` · `GPIO_IN` · `gpio_disable_pulls` — 외부 10 kΩ 풀업이 있다 |
| 눌림 레벨 | High | **Low** (`on_state = 0`) |
| 1 ms 스캔 | 버튼 스레드 `osDelayUntil` | **swtimer 1 ms 틱** (bsp repeating timer → `swtimerISR`, 인터럽트 문맥) |
| 공유본 복사 | `taskENTER_CRITICAL` | `save_and_disable_interrupts` — writer 는 틱 인터럽트, reader 는 메인 루프 |
| `button info` | 핀 비트마스크 | GPIO 번호 · 원시 레벨 |

- `buttonInit()` 은 swtimer 핸들을 받으므로 **`swtimerInit()` 뒤에** 불러야 한다. 앞에서 부르면 `swtimerInit()` 이 표를 지운다.
- 코어 1 에서 버튼을 읽게 되면 (55 단계) 인터럽트 막기로는 부족하다. spin lock 으로 바꾼다.

## 2. CLI

| 명령 | 내용 |
|---|---|
| `button info` | 채널 · 이름 · GPIO · 원시 레벨 · 확정 상태 · 누적 눌림 횟수 |
| `button show` | 8개 상태와 눌린 시간을 같은 자리에 계속 (아무 키나 누르면 끝) |
| `button event` | `pressed` · `hold 1000ms` · `released, N ms (short/long)` · `repeat` (아무 키나 누르면 끝) |

## 3. 검증 (2026-12-15, 보드에서)

| 항목 | 결과 |
|---|---|
| 빌드 | 경고 없음. FLASH 58,172 B · RAM 29,720 B |
| 쉴 때 | `button info` — 8개 모두 raw 1 (High), 눌림 0 |
| 이름 · 핀 | 8개를 하나씩 눌러 이름이 모두 맞음 (UP 36 · DOWN 37 · LEFT 38 · RIGHT 39 · A 41 · B 42 · START 44 · SELECT 43) |
| 채터링 | 누를 때마다 `pressed` · `released` 한 번씩. A 를 빠르게 9 번 (64~110 ms) 눌러도 같음 |
| 롱프레스 | A 2 초 — `hold 1000ms` 한 번, `released, 2000 ms (long)` |
| 리피트 | 2 초 동안 10 번 = 60 ms → +250 ms → 이후 200 ms 마다 (설정값대로) |
| 동시 입력 | UP + LEFT (대각) 2 초씩, START + SELECT (PAUSE 조합) — 두 채널이 따로 잡힘 |
| LED | 누르고 있는 동안 켜짐 |
| 확인 방법 | baram-term 에서 `button event` 를 띄우고 손으로 누른 뒤 `baram-ctl read --since <mark>` 로 읽음 |

## 확인 필요

- **리피트 기본값**: 첫 리피트가 60 ms (xiao 값) 라 짧게 눌러도 대부분 `repeat 1` 이 같이 나온다. 게임 입력에는 상관없지만 메뉴 스크롤에는 300~400 ms 가 보통이다. 드라이버 기본값은 그대로 두고 **52 런처에서 `buttonSetRepeatTime()` 으로 메뉴용 값을 정한다.** 11_game 런처는 400 ms 뒤 120 ms 간격을 썼다.
- `button event` 출력에서 같은 갱신 안에 뗌과 리피트가 함께 잡히면 `released` 가 `repeat` 보다 먼저 찍힌다 (출력 순서만의 문제, 카운트는 맞다).
