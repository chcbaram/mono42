# 62 게임 명령 — RUN · STOP · SHOT · KEY · STAT · LOG · TOUCH · TILT

2026-12-19 · V261219R5 (TOUCH · TILT 는 R6)

studio 가 CDC 1 패킷으로 기기에서 게임을 돌리고 · 멈추고 · 화면을 받고 · 버튼을 넣고 · 통계와 로그를 보게 했다 ("Push & run").
패킷 · 대역은 [60](60-device-protocol.md), 게임 넣기는 [61](61-file-transfer.md).

## 1. 무엇을 했나

| | |
|---|---|
| RUN 0x0300 · STOP 0x0301 | `gameRun` · `gameStop`. 시작 · 끝은 60 의 GAME_START · GAME_END |
| SHOT 0x0302 | **지금 화면** (런처 · 일시정지 메뉴 · 오류 화면 포함) — 400×300 1 비트, 한 줄 50 B, MSB 왼쪽, 1 = 검정 (`m42_fb` 와 같은 형식, 15000 B). offset 0 에서 찍고 조각으로 |
| KEY 0x0303 | 버튼 mask + 시간: ms 만큼 눌렀다 뗀다 · ms 0 = 누르고 있기 · mask 0 = 모두 뗌 (CLI `key` · `hold` 와 같은 `inputKey` · `inputHold`) |
| TOUCH 0x0306 · TILT 0x0307 | 터치 · 기울기 값을 넣는다 (R6). 넣는 동안 실제 터치 · IMU 를 가린다. ms 뒤 · mode 0 · 새 게임 시작 때 풀린다. CLI `m42 touch x y [ms]` · `m42 tilt x y z [ms]` · `m42 touch\|tilt off` |
| STAT 0x0304 · STAT_EVENT 0x0305 | 도는 게임 통계 68 B. STAT_EVENT 로 주기 (100 ms 이상) 를 주면 DEV_EVENT 6 GAME_STAT 으로 |
| GAME_LOG (DEV_EVENT 5) | 게임의 `print` · `log` · 런타임 오류 (traceback 포함) 줄. PING 이 살아 있을 때만 보내고 아니면 버린다 |
| DEV_INFO | flags b3 GAME = 1 |
| LCD 드라이버 | `st7305Snapshot()` — 패널 버퍼를 화면 방향 1 비트로 되돌린다 (`tools/lcd_shot.py` 와 같은 대응, 반전은 보이는 대로) |
| CLI | `dev game` (상태 · 통계 · SHOT 수 · 로그 이벤트 · 버린 줄 · 통계 이벤트 주기) |
| PC | `tools/game.py` (run · stop · shot → PNG · key · stat · watch), `cmdproto.py` 에 62 상수 · `parse_game_stat` · 이벤트 5 · 6 풀기. PC 도구는 CDC 1 을 **독점으로** 연다 (5절) |

### 구조

```
게임 스레드 (코어 1)  m42Frame → m42_log_pop 으로 꺼낸 줄 → 로그 고리 4 KB (PSRAM, critical section)
                      play.* (프레임 · 시간 · 힙) ──────────→ gameGetStat()
cmd 스레드 (코어 0)  cmdDevProcess → cmdFileProcess → cmdGameProcess → cmdBootProcess
                      매 바퀴: cmdDevUpdate (이벤트 — GAME_END 앞에서 로그를 비운다) → cmdGameUpdate (로그 · 통계 이벤트)
```

- 로그 고리가 차면 새 줄을 버리고 센다 (`log_drop`). 붙은 PC 가 없으면 cmd 스레드가 꺼내 버린다 — 고리가 막히지 않는다.
- 이벤트 순서: GAME_START → (그 게임의 로그) → 마지막 로그 → GAME_END. 이벤트 검사를 20 ms 마다에서 매 바퀴로 바꾸고, GAME_END 를 보내기 직전에 로그를 비운다 (처음엔 `init()` 의 print 가 GAME_START 보다 먼저 갔다).

## 2. 명령

| 번호 | 이름 | 요청 | 응답 |
|---|---|---|---|
| 0x0300 | RUN | id | — (NOT_FOUND · 다른 게임이 돌면 GAME_RUNNING — 먼저 STOP) |
| 0x0301 | STOP | — | — (끝날 때까지, 최대 3 초. 안 돌면 바로 OK) |
| 0x0302 | SHOT | offset u16 · len u16 | total u16 (15000) · offset u16 + data (offset 0 이면 새로 찍는다) |
| 0x0303 | KEY | mask u8 · ms u16 | — |
| 0x0304 | STAT | — | game_stat 68 B (아래) |
| 0x0305 | STAT_EVENT | period_ms u16 (0 = 끔) | — |
| 0x0306 | TOUCH | mode u8 · x i16 · y i16 · ms u16 (7 B) | — (짧으면 BAD_ARG 0x0068) |
| 0x0307 | TILT | mode u8 · x · y · z i16 (mg) · ms u16 (9 B) | — |

TOUCH · TILT: mode 0 = 풀기 (실제 값으로 돌아감), 1 = 넣기. ms 0 = 풀 때까지, 아니면 ms 뒤 저절로 풀린다. 게임이 돌지 않을 때도 받지만 효과는 없고, 게임을 시작하면 지운다. 터치 횟수 (`touch_cnt`) 는 넣은 값이든 실제 값이든 앞 프레임과 견줘 누른 순간에 센다.

KEY mask 비트: 0 up · 1 down · 2 left · 3 right · 4 a · 5 b · 6 start · 7 select (`m42_btn_set` 과 같다). 일시정지는 SELECT+START (0xC0) 를 같이 누른다.

### game_stat (68 B, 뒤에 더하기만)

| 자리 | 형 | 이름 | |
|---|---|---|---|
| 0 | u8 | state | 0 없음 · 1 도는 중 · 2 일시정지 · 3 오류 화면 |
| 1 | u8 | hold | KEY 로 누르고 있는 버튼 |
| 2 | u16 | fps_x10 | 시작부터 평균 |
| 4 | char[32] | id | |
| 36 | u32 × 5 | frames · run_ms · avg_us · max_us · late | 프레임 시간 = `m42_vm_frame` (update + draw). late = 40 ms 넘은 프레임 |
| 56 | u16 × 4 | heap_kb · sram_kb · psram_kb · log_drop | Lua 힙 (SRAM 몫 · PSRAM 으로 넘친 것) |
| 64 | u32 | snd_under | 소리가 모자란 프레임 |

update · draw 를 나눈 시간과 Lua 명령 수 (ops) 는 없다 — 기기는 명령 수 세기 hook 을 걸지 않는다 (2 배 느려짐, studio docs/12).

### 이벤트 (DEV_EVENT 0x0130)

| code | 이름 | 내용 |
|---|---|---|
| 5 | GAME_LOG | UTF-8 줄들, 줄마다 `\n` 끝 (한 이벤트에 여러 줄, 최대 ~1000 B) |
| 6 | GAME_STAT | game_stat 68 B |

## 3. 검증 (2026-12-19, V261219R4 · R5)

| 시험 | 결과 |
|---|---|
| 런처에서 SHOT → PNG, `lcd_shot.py` (CLI) 와 견줌 | 화소까지 같음. 52 ms (CLI 0.5 s) |
| gildong RUN → 1 초 STAT 이벤트 → KEY a ×4 → SHOT → STAT → STOP | 대사가 넘어감 (힙 129 → 135 KB), 26.7 fps · 평균 2.2 ms, SHOT 50 ms, STOP 51 ms, GAME_END reason stop |
| 도는 중에 다른 게임 RUN | GAME_RUNNING |
| 모르는 0x03FF | CMD_NO_CMD |
| 시험 게임 m42log (1 초마다 print · log, 4 초 뒤 `error()`) | GAME_LOG 로 `init` · tick · log 줄, 오류 + traceback, STAT state = error, GAME_END 에 오류 글자 |
| KEY 로 일시정지 → 나가기 (timer · m42log 오류 화면) | GAME_END reason **exit** · **error** — 60 에서 남긴 확인 |
| 이벤트 순서 (R5) | GAME_START → `m42log init` → … → 오류 줄 → GAME_END |
| 오류 순간 PING (100 ms 마다) | 최악 1 ms |
| 리셋 직후 RUN · 로그 (포트를 혼자 쓸 때) ×2 | GAME_START · 로그 · 오류 · STOP 모두 정상 |

| TILT (R6) tiltball, 600 0 800 mg 2.5 초 | 공이 오른쪽 벽까지 굴러감. `m42 stat` 입력 줄 `tilt OK 600 0 800` → 2.5 초 뒤 실제 IMU (-11 -11 -974) |
| TOUCH (R6) bugtap, 120 ms 탭 × 3 → ms 0 누르고 있기 → off | 횟수 3 → 4 → 4 (뗄 때 그대로), 좌표 50,60 |

시험 게임 `/games/m42log` 는 지웠다.

기울기 넣기 전 · 후: ![](images/62-tilt.png)

화면: ![](images/62-pause.png)

## 3-1. 컨트롤러 입력 INPUT · INPUT_EVENT (2026-12-19, V261219R10 ~ R12)

studio 요청: 기기를 PC 시뮬레이터의 패드로 쓴다. 기기의 **실제** 버튼 · 터치 · 기울기를 읽어 보내고, 원하면 그동안 기기 자신은 그 입력을 쓰지 않는다 (GRAB).

| 명령 | 번호 | 요청 | 응답 |
|---|---|---|---|
| INPUT | 0x0308 | — | `input_wire` 14 B |
| INPUT_EVENT | 0x0309 | `[period_ms u16 (0 끔)][flags u8]` | — (짧으면 0x0068 BAD_ARG) |

- flags: b0 **GRAB**, b1 **바뀔 때만** (버튼 · 터치 · 기울기 30 mg 넘게 바뀌었을 때만, 그래도 1 초마다 한 번).
- 주기는 16 ms 아래면 16 ms. 켜면 바로 한 번 보낸다.
- 이벤트는 `DEV_EVENT` code 7 **INPUT** + `input_wire`. DEV_INFO flags b8 **INPUT** 이 지원 표시.

`input_wire` (14 B, little endian, 뒤에 더하기만):

| 자리 | 형 | 뜻 |
|---|---|---|
| 0 | u16 seq | 읽을 때마다 +1 (이벤트를 놓쳤는지) |
| 2 | u8 buttons | KEY 와 같은 비트 — up down left right a b start select |
| 3 | u8 flags | b0 터치 눌림 · b1 기울기 읽힘 · b2 GRAB 중 |
| 4 | i16 touch_x, touch_y | 화면 좌표, 뗐으면 마지막 자리 |
| 8 | i16 tilt_x, tilt_y, tilt_z | mg, 런타임과 같은 축. 실제 IMU 값 (TILT 로 넣은 값이 아님) |

GRAB 동안:
- 런처 · 게임 버튼 (`inputGet`) 에서 실제 버튼을 뺀다. KEY · CLI `key` 로 넣은 버튼은 그대로 들어간다 (studio 가 받은 입력을 되돌려 넣을 수 있다).
- 게임에는 터치 뗌 · 기울기 0,0,-1000 (평평) 을 준다. TOUCH · TILT 로 넣은 값은 그대로.
- 런처 상단 제목이 **Studio 컨트롤러**.
- 풀리는 때: `INPUT_EVENT` period 0 · PING 이 3 초 끊김 · CDC 1 닫힘. 켠 뒤 3 초는 첫 PING 을 기다린다.
- CLI `input grab on|off` 로도 켜고 끈다 (시험용 — 이것은 PING 과 상관없이 남는다).

CLI: `input` (한 번 읽기 · 읽는 시간), `game info` 의 `input` 줄 (주기 · GRAB · 보낸 수 · seq). 도구: `tools/game.py input` · `input-watch [-t 10] [--ms 33] [--grab] [--changes]`.

검증 (V261219R12):
- `INPUT` — 평평하게 둔 기기 tilt −9 −16 −972 mg.
- 33 ms → 3 초에 94 개 (31 Hz), 16 ms → 190 개 (63 Hz). 한 번 읽는 데 약 0.5 ms (I2C 터치 + IMU).
- 기기를 기울이면 `--changes` 에서 기울기가 바뀔 때마다 옴.
- `--grab` — 이벤트 123 개 모두 GRAB 표시, 끝나면 풀림. CLI 로 켜 상단 제목 「Studio 컨트롤러」 확인 (화면 캡처).
- 패킷으로 GRAB 을 켜고 끄지 않은 채 포트를 닫음 → 풀림.

막혔던 곳:
- 처음 판 (R10) 은 이벤트가 하나도 오지 않았다 — 도구가 PING 보다 INPUT_EVENT 를 먼저 보내, 기기가 「PING 없음」 으로 보고 바로 껐다. 켠 뒤 3 초 기다림 (R11) + 도구는 PING 먼저.
- CLI 로 켠 GRAB 도 PING 이 없다고 바로 풀렸다 (R11) — 자동 풀기는 패킷으로 켠 것에만 (R12).

확인 필요: GRAB 중 실제 버튼을 손으로 눌러 런처가 움직이지 않는지 (손으로 볼 것), studio 쪽 사용.

## 3-2. 화면 미러 MIRROR (2026-12-19, V261219R13 ~ R17)

studio 요청 (원격 플레이): SHOT 을 매번 묻지 않고, 화면이 그려질 때 기기가 바뀐 줄만 밀어 보낸다. 런처 화면도.

| 명령 | 번호 | 요청 | 응답 |
|---|---|---|---|
| MIRROR | 0x030A | `[mode u8 (0 끔 · 1 켬)][max_fps u8 (0 = 30)]` | — (짧으면 BAD_ARG, 버퍼를 못 받으면 NO_MEM) |
| MIRROR_STAT | 0x030B | — | `mirror_stat` 28 B |

- 이벤트: `DEV_EVENT` code 8 **MIRROR** = `mirror_head` 6 B + 줄 자료. DEV_INFO flags b9 **MIRROR**.
- `mirror_head`: `[frame u16][y u16][n u8][flags u8]` — 줄 y 부터 n 줄. flags b0 FULL (켠 뒤 첫 장 · 전체), b1 **END** (이 프레임의 마지막 조각 — 받으면 그린다).
- 줄 자료: n × 50 B 를 **PackBits** 로 줄인 것. 풀면 SHOT 과 같은 형식 (한 줄 50 B, MSB 왼쪽, 1 = 검정, 반전 반영). `c < 0x80` → 뒤 c+1 B 그대로, `c ≥ 0x80` → 뒤 1 B 를 c − 0x7E 번. 줄마다 따로 줄여 이어 붙였다 (최악 한 줄 51 B). 한 이벤트에 들어가는 만큼 (최대 255 줄).
- 켜면 지금 화면 전체 한 장 (FULL) 부터. 켬을 다시 보내면 다시 전체. 그 뒤는 그려질 때 이전에 보낸 것과 해시가 다른 줄만, max_fps 까지.
- 꺼지는 때: mode 0 · PING 3 초 끊김 (켠 뒤 3 초는 기다림) · CDC 1 닫힘.
- 밀리면: 한 조각 보내기가 50 ms 넘게 걸리면 그 프레임은 그만둔다 (`drops`). 못 보낸 줄은 해시가 그대로라 다음 프레임에 간다 — 전체를 다시 보낼 필요가 없다. 보내는 동안 새로 그려진 프레임은 복사하지 않고 건너뛴다 (`skips`, 게임은 기다리지 않는다).
- `mirror_stat`: `[mode u8][max_fps u8][fps u16][frames u32][rows u32][bytes u32][drops u32][skips u32][copy_us u16][send_ms u16]`.

구조:
- `st7305Write` (그리는 쪽) 가 fb 를 미러 버퍼 (PSRAM 15 KB) 로 복사한다. 게임 fb (SRAM) 는 **DMA 로, 캐시를 거치지 않는 PSRAM 주소** (`XIP_NOCACHE_NOALLOC`) 에 — 게임 스레드는 시작만 하고 (2 µs), SPI 를 시작한 뒤 끝났는지만 본다. 런처 fb (PSRAM) 는 memcpy.
- cmd 스레드 (코어 0) 가 잠그고 (그동안 복사는 건너뜀) 캐시 없이 줄을 읽어 해시 · 압축 · 이벤트.
- 줄 해시 · 작업 버퍼 (4.5 KB) 는 켤 때 malloc — 정적으로 두면 부팅 때 Lua SRAM 몫이 8 KB 준다 (R16 에서 136 KB 가 되어 R17 에서 고침).

CLI: `dev game` 의 `mirror` 줄. 도구: `tools/game.py mirror [-t 10] [--fps 30] [--out m.png]` — 받은 줄로 화면을 맞추고 끝에 SHOT 과 견준다.

검증 (V261219R17):
- 런처 (그리지 않는 화면): 켜자 전체 한 장 7 KB (압축 전 15 KB), 받은 화면 = SHOT (`same`).
- 게임 중 (끔 · 켬 · 끔 6 초 구간마다 평균 프레임 ms, 미러 30 fps 요청):

| 게임 | 끔 | 켬 | 받은 fps | 보낸 양 |
|---|---|---|---|---|
| molly (눈 — 화면 전체가 바뀜) | 17.5 | 21.7 | 21 | 107 KB/s |
| cube | 11.3 | 13.8 | 21 | 47 KB/s |

  게임 fps 는 26.6 그대로 (화면 박자 37 ms 안). 끝에 SHOT 과 다른 것은 그사이 게임 화면이 바뀐 것.
- PING 도 읽기도 없이 켜 두기 → 꺼짐.

막혔던 곳 · 알게 된 것:
- **미러를 켜면 게임이 느려진다 — 원인은 코어 0 이 USB 로 보내는 코드 (플래시) 가 XIP 캐시 16 KB 를 밀어내는 것** (55 와 같은 현상). 차례로 잰 것:
  - 처음 (R13, 게임 스레드가 PSRAM 으로 memcpy 0.7 ~ 2 ms) molly +5.4 ms. 1 fps 로 거의 안 보내도 +3.4 ms → 복사가 캐시를 밀어냄.
  - 버퍼를 SRAM 에 두는 시험 — 복사 30 µs 가 됐지만 여전히 느림, 게다가 Lua 힙 19 KB 가 PSRAM 으로 밀려 끈 상태도 느려짐 → 버림.
  - DMA + 캐시 없는 주소 (R14) — 복사 비용 0, 그래도 molly +5.3 · cube +2.4 ms.
  - **미러 없이 SHOT 을 계속 받아도 똑같이 느려진다** (Super Mario Land 4.4 → 8.2 ms, 252 KB/s) — USB 로 많이 보내는 일 자체가 원인.
  - USB 경로 (TinyUSB · cdc · uart · cmd, 약 15 KB) 를 SRAM 실행으로 (R15) — molly +5.3 → +3.0 ms. 하지만 Lua SRAM 몫이 144 → 128 KB. **미러는 보조 기능이라 Lua RAM 을 줄이지 않는다 (사용자 결정)** → 되돌림.
  - PackBits 압축 (R16) — 보내는 양 35 % 줄었지만 부담은 비슷 (이벤트 수가 거의 같아서).
- 도구가 켜기를 PING 보다 먼저 보내면 바로 꺼졌다 (INPUT 과 같은 것) — 켠 뒤 3 초 기다림.

확인 필요: studio 쪽 사용 (원격 플레이에서 받은 fps · 지연), 로그가 많을 때 미러 · 로그 이벤트가 같이 갈 때.

## 4. 막혔던 곳

- **PING 응답이 사라짐** (오류 순간 · 리셋 직후 시험에서 몇 번) — 펌웨어가 아니라 **studio 가 같은 CDC 1 을 열고 있었다** (lsof). macOS 는 두 쪽이 데이터를 나눠 가진다. studio (Rust serialport) 는 독점 열기지만 PC 도구 (pyserial) 는 아니어서, 도구가 먼저 열면 studio 가 뒤에 열 수 있었다 → `dev.py` (files · game 이 씀) · `download.py` 를 `exclusive=True` 로. 이제 겹치면 바로 Resource busy (「studio 가 쥐고 있을 수 있음」).
- **TOUCH 를 넣어도 터치 횟수가 늘지 않음** (R6 첫 판) — 넣은 값으로 `host.touch_down` 을 덮어쓴 뒤에 실제 값 기준으로 누른 순간을 세고 있었다. 실제 · 넣은 값을 먼저 고른 뒤 앞 프레임과 견줘 세도록 바꿨다.
- `game_stat` 의 `host` (소리 통계) 가 `gameGetStat` 보다 뒤에 정의돼 있어 함수를 파일 끝으로 옮겼다.

## 5. 확인 필요

- 로그가 많은 게임 (매 프레임 print) 에서 고리 4 KB · 이벤트 크기로 버려지는 줄 (`log_drop`).
- ~~SHOT 이 게임 프레임을 늦추는지~~ → 늦춘다 (3-2: 계속 받으면 Super Mario Land 4.4 → 8.2 ms). 가끔 찍는 것은 상관없다.
- studio 쪽 TOUCH · TILT 사용 (시뮬레이터 패드 · 마우스를 기기로).
- studio Push & run (63).
