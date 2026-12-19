# 55 — 성능

> 2026-12-18, V261218R34. 첫 보드 (SER 4FA650B94175F3E0). 런타임 mono42-studio `dbebbc2`. studio 와 같이 한다 (studio 는 게임 · 런타임 쪽).

## 1. 무엇을 왜

CUBE 의 배경이 스크롤되는 스테이지 (3 ~ 7) 가 느리고 (사용자), 방 돌리기 프레임이 37 ms (27 fps 한 프레임) 를 넘는다.
먼저 시간이 어디에 쓰이는지 재고, 펌웨어 쪽에서 할 수 있는 것부터 한다.

## 2. 재는 도구

| | |
|---|---|
| `m42 bench <sram_kb> <psram_kb> scroll5 \| scroll6 \| scroll7` | studio 가 준 스크롤 입력 (스테이지 고르기 → A 뒤 80 프레임부터 UP 120 → RIGHT 100). **스크롤 구간만** 센다 |
| `m42 prof start [hz] / stop / dump` | 코어 1 PC 표본 프로파일러 (타이머 1 알람, 기본 10 kHz, PSRAM 에 20 만 개). PC 비트 0 에 "m42_vm_frame 안" 을 적는다 |
| `tools/prof.py dump.txt` | 기기가 내보낸 PC 에 elf 의 함수 이름을 붙여 묶음 · 함수별로 더한다 |
| `m42 pin on\|off` | 다른 스레드를 코어 0 에 묶을지 (비교용, 기본 on) |
| `m42 info` | SRAM 몫 · malloc 여유 · FreeRTOS 힙 |

받는 법 (baram-ctl):

```
m42 prof start → m42 bench 200 2048 scroll6 → m42 prof stop
baram-ctl send "m42 prof dump" --until 'prof end' ; baram-ctl read --since <mark> > dump.txt
python3 tools/prof.py dump.txt
```

## 3. 찾은 것 · 한 것

### 프로파일 (scroll6, 스크롤 구간)

| 묶음 | 몫 |
|---|---|
| Lua VM (`luaV_execute` 30 %, `l_draw` 7.3 %, call · return 5 %, 표 5 %) | 66 % |
| m42 그리기 (`m42_poly_fx` 3.8, `fb_bits` 1.6, fog 1.4, line 1.3, spr 1.2) | 12 % |
| GC (`propagatemark` 3.3) | 6 % |
| 메모리 풀 (TLSF · `l_alloc`) | 4 % |

`l_draw` 는 iso 그리기 (`m42_iso.c`) — studio 가 칸 훑기 캐시를 만들었다 (본체 `draw_cell` 이 큰 몫).

### 다른 스레드가 코어 1 을 먹고 있었다

처음 프로파일에 게임 프레임 안인데 `i2c_read_blocking` · `_vsnprintf` · 인터럽트 마스크가 약 9 % 있었다. 메인 스레드 (런처 상단 바의 배터리 · RTC 읽기) · usb · vibrator · cli 가 어느 코어에서나 돌 수 있어 코어 1 로 와서 게임을 밀어냈다.
→ 게임 · 측정을 시작할 때 게임 스레드 말고는 모두 코어 0 에 묶는다 (`pinOthers`, IDLE 은 그대로).

### Lua 힙 SRAM 몫 160 → 200 KB

게임의 살아 있는 힙은 약 280 KB (studio) 라 SRAM 몫을 넘은 것이 PSRAM 에 놓여 느리다 (50 에서 몫에 따라 25 ~ 35 %).
- 측정 버퍼 (`res` · `trace_us` · `snd_buf`, 약 10 KB) 를 PSRAM 으로
- FreeRTOS 힙 64 → 44 KB (64 KB 일 때 26 KB 남았다. 지금 남는 것 6 KB)
- 부팅 때 malloc 여유에서 8 KB 를 남기고 Lua 몫으로 (`M42_SRAM_MARGIN_KB`, 8 KB 단위). 남는 malloc 은 28 KB

### 결과 (평균 / 최대 ms)

| | 처음 | 코어 묶기 | + SRAM 200 KB |
|---|---|---|---|
| scroll6 | 32.3 / 47.7 | 28.1 / 43.5 | **25.2 / 37.7** |
| scroll5 | | | 26.9 / 40.4 |
| scroll7 | | | 24.6 / 39.5 |
| cube5 (방 돌리기) | 28.6 / 56.1 (50) | | 25.8 / 49.1 |

측정마다 ±1 ms 쯤 흔들린다 (같은 펌웨어로 4 번: 28.7 ~ 30.5).

### studio 판 · 런타임 버퍼 자리 (평균 / 최대 ms, 힙 최고 KB = SRAM + PSRAM)

| | SRAM 몫 | scroll5 | scroll6 | scroll7 | cube5 | 힙 최고 |
|---|---|---|---|---|---|---|
| A `280cd9d` (2 px 카메라 · iso 캐시 · fog raw 없앰) | 216 | 25.5 / 35.1 | 24.9 / 37.4 | 21.3 / 32.7 | 23.4 / 44.0 | 215 + 347 |
| B A + log · spr 표 PSRAM (`M42_COLD_PSRAM`) | 240 | 24.7 / 33.7 | 22.2 / 30.2 | 20.7 / 29.7 | 22.5 / 40.8 | 239 + 323 |
| C B + screen_save PSRAM (`M42_SAVE_PSRAM`) | 256 | 24.9 / 34.8 | 22.7 / 32.1 | 21.5 / 31.9 | 22.7 / 41.7 | 255 + 307 |
| **D B + `8469bbf` (지역 이름 버림 · 입자 배열)** | 240 | **23.2 / 31.5** | **20.6 / 29.0** | **19.5 / 27.2** | **21.3 / 38.1** | 237 + 271 |

- C 는 SRAM 몫이 16 KB 늘어도 screen_save · load 의 memcpy 가 PSRAM 이라 조금 손해 → **B 를 기본** (log · spr 표만 PSRAM, screen_save · fog 는 SRAM)
- D: 스크롤 세 스테이지 모두 최대 37 ms 안. 방 돌리기 (cube5) 최대만 38.1 ms 로 조금 넘는다
- 런처에서 CUBE 첫 스테이지: 힙 173 KB 가 모두 SRAM, 평균 16.7 ms
- `M42_STRIP_LOCALS 1` (m42_config.h) — 오류에 파일:줄은 남고 "(local 'x')" 만 빠진다

### GC 설정 (`m42 gc`, 8469bbf, SRAM 몫 240 KB, 평균 / 최대 ms)

| collectgarbage("incremental", …) | cube5 | scroll6 | scroll5 |
|---|---|---|---|
| 120 400 (게임 값) | **21.7 / 38.5** | **20.6 / 29.4** | **23.3 / 33.0** |
| 110 400 | 22.5 / 40.5 | 21.3 / 29.2 | 24.2 / 33.0 |
| 105 400 | 23.7 / 41.6 | 22.2 / 31.2 | 25.9 / 34.3 |
| 100 400 · 100 200 | 136 / 175 | 120 / 187 | 152 / 177 (GC 가 쉬지 않는다) |

pause 를 낮추면 힙은 줄지만 (시뮬레이터) GC 일이 더 커서 손해. bench 의 힙 최고 (497 KB) 는 설정과 상관없이 같다 — 불러오기 · 스테이지 고르기 때의 값.

### 뜨거운 코드 SRAM 실행 (가장 큰 효과)

`bsp/ldscript/default_text_excludes.incl` (SDK 링커 스크립트가 INCLUDE 하는 파일, 보드 쪽 덮어쓰기) 의 EXCLUDE_FILE 에 넣은 파일의 `.text` 는 플래시가 아니라 `.data` (SRAM) 로 간다. 코드를 올린 만큼 부팅 때 Lua 힙 SRAM 몫이 저절로 줄어든다.

| | 올린 코드 | Lua SRAM 몫 | scroll5 | scroll6 | scroll7 | cube5 |
|---|---|---|---|---|---|---|
| 모두 플래시 (R33) | — | 240 | 23.3 / 33.0 | 20.6 / 29.4 | 19.5 / 27.2 | 21.7 / 38.5 |
| E1 `lvm` | 18 KB | 216 | 16.8 / 24.5 | 15.0 / 21.8 | 14.2 / 21.9 | 15.8 / 32.4 |
| E2 + `ldo ltable lgc ltm lobject lstring lfunc lstate` | 50 KB | 192 | 14.8 / 21.7 | 13.4 / 19.9 | 12.5 / 20.2 | 14.2 / 29.9 |
| **E3 + `lapi m42_lua m42_iso`** | 80 KB | 160 | 13.3 / 19.9 | 12.5 / 18.4 | 10.9 / 18.3 | 13.2 / 27.7 |
| E4 + `m42_fb m42_spr lauxlib lbaselib ltablib lmathlib` | 104 KB | 136 | | 11.9 / 18.9 | | 13.1 / 26.8 |
| **E3 + studio `dbebbc2` (지금)** | 80 KB | 160 | 13.5 / 19.7 | 12.2 / 20.2 | 12.0 / 19.5 | 13.2 / 27.6 |

- **Lua SRAM 몫이 240 → 160 KB 로 줄었는데도 약 40 % 빨라졌다.** 50 단계에서 본 "클럭 2 배에 1.4 ~ 1.7 배뿐" 의 원인이 이것 — 플래시 코드를 기다리는 몫이 PSRAM 힙보다 훨씬 컸다. 플래시 코드와 PSRAM 힙이 XIP 캐시 16 KB 를 같이 써서 서로 밀어냈다
- E4 는 0.5 ms 뿐인데 SRAM 몫 24 KB 를 더 먹어 E3 로 정했다 (힙이 큰 게임에 몫을 남긴다)
- **모든 장면이 37 ms 안** — 방 돌리기 최대 27.6 ms. 55 의 목표를 이뤘다

빠른 측정: 판을 비교할 때는 굽고 → 포트가 응답하면 바로 → scroll6 · cube5 만 (빌드부터 약 1 분, 전에는 2 분 반).

## 4. studio 쪽 (같이 하는 것)

- 떨림: 원인은 카메라가 한 프레임에 1 · 2 · 3 px 로 고르지 않게 움직여 2 px 주기 디더가 홀수 px 마다 뒤집히는 것. `11cec2f` 에서 카메라를 2 px 단위로 (아직 펌웨어에 안 넣음)
- CUBE 힙 300 → 240 KB (가림 표본표), 목표 "플레이 중 살아 있는 힙 200 KB 안" (펌웨어 SRAM 몫에 맞춤, 사용자 결정 대기)
- 런타임 버퍼 속성 훅 (`M42_LOG_ATTR` · `M42_SCREEN_SAVE_ATTR` · `M42_SPR_TABLE_ATTR` · `M42_FOG_ATTR`), `raw` 16 KB 없앰 — 들어오면 차가운 것을 PSRAM 으로 옮겨 SRAM 몫을 더 늘린다
- `l_draw` 칸 훑기 캐시. 디버그 정보 빼기 옵션 · `LUA_32BITS` 는 사용자 결정 대기

## 5. 부팅음 (같이 함)

로고가 BARAM 을 한 글자씩 찍을 때마다 한 음 (C6 D6 E6 G6 A6), 끝에 G6 → C7 — 4 + 2 (MONO42). 멜로디는 사용자 확인.
**기본은 chip 판** — 홀수 배음만의 사각파 (1비트 느낌), 끝음만 종처럼. 신디 판과 들어 보고 사용자가 처음 판을 골랐다.
synth 판 (`logo sound synth`) 은 런타임 신디사이저로 연주한다 (멜로디 epiano + bell, 밑에 strings, 끝 piano 화음 + bell). 런타임은 게임 스레드에서만 부를 수 있어
`gameSynthRequest()` (`game.h`) 로 부팅 직후 만들고 (163 ms, 첫 음이 1.26 초라 넉넉), 로고가 좌우 시차 메아리 (170 · 230 ms) 를 더해
시각에 맞춰 넣는다. CLI `logo sound [on|off|chip|synth]`, `logo play` 로 다시 듣는다 (고른 판은 아직 저장하지 않는다).

## 6. 다음

- [x] studio 2 px 카메라 · 훅 · 캐시 · 지역 이름 버림 (`8469bbf`) 넣고 다시 재기
- [x] 훅으로 log lines · sprs 를 PSRAM 에 (saved 는 재 보니 SRAM 이 낫다)
- [ ] 떨림이 사라졌는지 (사용자 눈으로)
- [x] GC pause 를 낮춰 GC 직전 힙을 SRAM 몫 안에 (studio 와) — 손해. 지금 값 120 400 그대로 (아래 표)
- [x] 방 돌리기 (cube5) 최대 38.5 ms — SRAM 코드로 27.6 ms. 게임 쪽에서 나눌 필요가 없어졌다
- [x] 뜨거운 코드 SRAM 실행 — E3 (80 KB)
- [x] 목표: 스크롤 · 방 돌리기 최대 37 ms 안 — 최대 27.6 ms

## 7. 확인 필요

- [x] 부팅음 — 사용자가 chip 판을 골랐다
- [x] FreeRTOS 힙 6 KB 남음 — 스레드가 더 생기면 모자랄 수 있다 (`m42 info` 의 rtos heap) → 61 에서 cmd 스택이 늘며 2.9 KB 까지 갔다가, 남는 스택을 줄여 8.5 KB (2026-12-19, [61](61-file-transfer.md) 5절)
- [ ] malloc 여유 28 KB 로 다른 기능 (SD · USB) 이 오래 돌아도 괜찮은지


## 다시 재기 (2026-12-19, V261219R33 · 런타임 3dd761f)

`m42 bench <sram> 2048 <장면>` (평균 / 최대 ms). studio 연결 없음.

| | Lua SRAM 몫 | scroll5 | scroll6 | scroll7 | cube5 (방 돌리기) |
|---|---|---|---|---|---|
| 55 끝 (E3 + dbebbc2) | 160 | 13.5 / 19.7 | 12.2 / 20.2 | 12.0 / 19.5 | 13.2 / 27.6 |
| **R33 (3dd761f)** | 144 | 18.0 / 25.8 | 16.2 / 25.8 | 13.9 / 22.6 | 16.6 ~ 16.8 / 34.6 ~ 35.3 |
| R33, 몫 128 (비교) | 128 | | | | 17.7 / 36.4 |

- **모두 37 ms 안이지만 약 25 ~ 30 % 느려졌다.** cube5 최대 35 ms 는 한 박자 경계에 가깝다.
- Lua 몫 16 KB 차이는 약 1 ms (144 → 128 에서 16.6 → 17.7). 160 → 144 몫만으로는 3 ~ 4 ms 를 설명하지 못한다.
- SRAM 실행 목록 (E3) 은 그대로다. 남은 후보: 런타임 변경 (dbebbc2 → 3dd761f, studio 쪽), 그 뒤 더해진 펌웨어 코드가 XIP 캐시 (두 코어가 같이 씀) 를 밀어냄. **확인하지 못했다** — 55 끝 커밋과 같은 벤치로 나눠 재야 한다.
- 시험 도구 주의: CLI 로 `\r\n` 을 보내면 남은 `\n` 이 벤치를 「키 입력 — 중단」 으로 끝낸다 (`aborted`, 모든 장면 ERROR). `\r` 만 보낸다.
