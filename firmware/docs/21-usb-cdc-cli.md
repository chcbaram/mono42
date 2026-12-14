# 21. USB 컴포짓 CDC × 2 · CLI · 로그

> USB 장치 하나에 CDC 두 채널: **CDC 0 = CLI 전용, CDC 1 = 로그 · 패킷 (studio)**. xiao-stm32c5 22 와 같은 구성을 RP2350 · RTOS 없이 올렸다 (2026-12-14).
> 관련: [20-skeleton.md](20-skeleton.md) · xiao `firmware/docs/22-usb-cli-log.md` · `61-device-protocol.md`

---

## 1. USB 장치

| 항목 | 값 |
|---|---|
| VID:PID | `CAFE:4D42` — TinyUSB 시험용 VID + "M42". **개발용 임시값** ([00](00-context.md) 열린 질문) |
| 제조사 · 제품 | `BARAM` · `MONO42-FW` |
| 일련번호 | 칩 고유 ID 16 글자 (예 `4FA650B94175F3E0`). 시험 펌웨어 (SDK stdio_usb) 와 같은 값 |
| 인터페이스 | itf 0 · 1 `MONO42 CLI` (EP 0x81 · 0x02 · 0x82), itf 2 · 3 `MONO42 DATA` (EP 0x83 · 0x04 · 0x84) |
| macOS 포트 | `/dev/cu.usbmodem<위치>1` = CLI, `…3` = DATA |
| TinyUSB | 0.18.0 (pico-sdk 2.3.0), `CFG_TUD_CDC 2`, 채널마다 RX · TX 1 KB |

## 2. 1200 bps 터치

- 호스트가 CDC 를 1200 bps 로 열었다 닫으면 (DTR 내림) BOOTSEL 로 간다. 두 채널 어느 쪽이어도 된다.
- **콜백 안에서 리셋하지 않는다.** `tud_cdc_line_state_cb` 는 `tud_task()` 안에서 돈다. xiao 처럼 거기서 `delay(20)` 하면 RTOS 가 없는 여기서는 `delay()` → `usbUpdate()` → `tud_task()` 가 겹친다. 표시만 (`usbRequestUf2()`) 하고 `usbUpdate()` 가 `tud_task()` 를 마친 뒤 20 ms 지나 `resetToUf2()`.
- pico-sdk 의 `pico_usb_reset` (같은 콜백을 정의한다) 은 링크하지 않는다.

### flash.py

- mono42-fw 는 포트가 둘이다. 예전 로직은 "보드로 보이는 포트가 여럿" 이라며 멈췄다.
- **일련번호가 같으면 한 보드로 묶고 번호가 작은 쪽 (CLI) 에 터치한다.** 보드가 여럿이면 여전히 `--port` 를 요구한다.
- 찾는 ID: `2E8A:0009` (시험 펌웨어) · `CAFE:4D42` (mono42-fw).

## 3. CLI (CDC 0)

xiao 의 `common/hw/src/cli.c` 그대로. 프롬프트 `cli# `, 줄끝 CR.

| 명령 | 내용 |
|---|---|
| `help` · `md` | 명령 목록 · 메모리 덤프 |
| `log info / boot / list` | 로그 버퍼 상태 · 부팅 로그 · 최근 로그 |
| `usb info` | VID:PID · 일련번호 · mounted · CDC 채널별 열림 · 속도 |
| `uart info` | 가상 채널 (CDC 0 · 1) 열림 · 송수신 바이트 |
| `reset info / boot / uf2 / reset` | 원인 · 횟수 · 모드, BOOTSEL, 소프트 리셋 |
| `led on / off / toggle` | |

## 4. 로그 (CDC 1)

- `logPrintf()` 는 버퍼 셋 (boot · list · pend) 에 넣기만 한다. 보내기는 `cliLoopIdle()` 의 `logUpdate()` 가 **CDC 1 이 열려 있을 때만** LOG 패킷으로.
- 패킷: `02 FD | TYPE 0x03 | CMD 0 | ERR 0 | LEN u16 | 글자 | CHECKSUM (2 의 보수)` — xiao 61 과 같은 바이트.
- CDC 0 (CLI) 에는 로그를 섞지 않는다. GUI 없이도 `log boot` · `log list` 로 본다.

## 5. 확인한 것 (2026-12-14, baram-term · 파이썬)

| 시험 | 결과 |
|---|---|
| 열거 | `CAFE:4D42 MONO42-FW`, 포트 둘 (`…1` · `…3`), 일련번호 같음 |
| `help` | 명령 7개 (HELP · MD · LOG · RESET · UART · USB · LED) |
| `usb info` | mounted 1, cdc 0 open 115200, cdc 1 close |
| CDC 1 열기 | **LOG 패킷 1개, TYPE 0x03, 226 B, 체크섬 맞음** — 부팅 로그 그대로 |
| `log info` | 보낸 뒤 `pend.available 0`, `pkt.sent 1`, `drop 0` |
| `flash.py` | 1200 bps 터치 → BOOTSEL → 굽기 → 다시 열거, 버튼 없이 |

### 막혔던 지점

- **CDC 1 을 pyserial 로 열면 첫 패킷을 놓친다.** 보드는 DTR 이 켜지자마자 보내는데, pyserial 은 열면서 입력 버퍼를 비운다. `pkt.sent 1` 인데 받은 것은 0 B 였다. 버퍼를 비우지 않고 열면 (`os.open` + termios) 받았다. → studio · 도구는 포트를 연 뒤 비우지 않거나, 펌웨어가 DTR 뒤 조금 기다렸다 보내야 한다 (60번대에서 정한다).

## 확인 필요

- VID:PID 정식 값 (앱 · 부트로더 따로).
- 큰 출력 (`md` 긴 덤프 등) 중에 USB 가 끊기지 않는지, CDC 1 로 많이 보낼 때 CLI 가 굼떠지지 않는지.
- Windows · Linux 에서 두 포트 구분.
