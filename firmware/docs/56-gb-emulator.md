# 56 GB 에뮬레이터 — 게임보이 · 컬러 롬

2026-12-19 · V261219R7 · R8 (런처 구역 · GBC)

SD 카드의 게임보이 롬을 런처에서 고르면, Lua 게임과 같은 게임 스레드가 에뮬레이터로 돌린다. 코어는 이전 게임기 (11_game) 에서 가져왔다.

## 1. 무엇을 했나

| | |
|---|---|
| 코어 | Walnut-CGB (MIT) — 11_game 이 고친 판 그대로 (ROM 직접 읽기 · 타이밍 일괄 · 대기 루프 건너뛰기 · 배경 타일 그리기). **`GB_CGB_SUPPORT 1`**: 한 코어가 .gb · .gbc 를 다 돌린다 (롬 머리 0x143 으로 스스로 고름) |
| 소리 | minigb_apu (MIT), 16 kHz 스테레오 (I2S 와 같은 표본율), 게임 전용 채널 `HW_I2S_CH_GAME` |
| 롬 자리 | SD `/roms/gb/*.gb\|gbc` 와 11_game 처럼 `/roms` 바로 아래. 목록 순서는 SD 게임 뒤에 롬 이름순. `version` 칸 = `GB` · `GBC`. id = 확장자를 뺀 파일 이름 31 자까지 (게임 상태의 id[32]), 제목은 전체 |
| 런처 (R8) | **구역을 「내장」「SD 카드」「게임보이」 로** (사용자 결정 — SD 카드 구역에 롬이 섞이면 어색하다). 구역마다 접기, 보기 거르기에 「게임보이」, 이름 옆 표는 SD 게임 `SD` · 롬 `GB` / `GBC`. 거르면 상단 제목이 `MONO42 · 게임보이` 처럼 어느 구역인지 보인다. 다른 기종이 들어오면 구역을 더한다. 긴 이름은 말줄임만 (오른쪽 정보에 제목이 있다, 사용자 결정) |
| 롬 읽기 | 파일 → PSRAM (`memMalloc`) 에 통째로. 코어는 포인터로 바로 읽는다 (512 KB 에 101 ~ 107 ms) |
| 메모리 | 코어 상태 (GBC 빌드 49,972 B) · 화면 15,000 B · 카트 RAM 32 KB 를 **Lua 힙 SRAM 몫 (부팅 때 받아 둔 147 KB) 에서 빌린다** — Lua 는 이때 돌지 않는다. 정적으로 두면 그만큼 Lua SRAM 몫이 줄어 CUBE 가 느려진다 (61 5절) |
| 화면 | 160×144 4 단계 → 2 배 (320×288) + 2x2 무늬 (흰 · 25 % · 50 % · 검정), 400×300 가운데 (40, 6) 에 테두리. 4 화소 → 위 · 아래 1 바이트 표 (256 × 2) |
| 박자 | 시간 기준: 지난 시간만큼 GB 프레임 (59.727 Hz) 을 돌리고 **마지막 것만 그린 뒤** 화면을 보낸다 (TE 기다림, 26.7 Hz). 화면 한 장에 GB 2 ~ 3 프레임. 늦으면 한 번에 4 프레임까지만 따라잡고 나머지는 버린다 (`late`) |
| 저장 | 카트 RAM ↔ 롬 옆 `<이름>.sav`. 일시정지 · 끝날 때 **바뀌었을 때만** `storageSave` (FNV 해시로 견줌) |
| 표지 | 소리 없이 240 프레임 (4 초) 돌려 마지막 화면을 줄인다 — 2x2 에 검정 2 개 이상이면 검정 (무늬 회색이 뭉개지지 않게). 저장은 읽기만. SD 에 남기지 않는다 (부팅마다 찍는다, 하나 0.2 ~ 1.2 초) |
| 일시정지 | Lua 게임과 같은 SELECT+START 메뉴 (계속 · 다시 시작 · 나가기). 62 명령 RUN · STOP · SHOT · KEY · STAT 이 그대로 된다 |
| 61 명령 | GAME_LIST 에 GB 롬 (size = 롬, save = .sav), GAME_RM = 롬 파일 + .sav (keep_save 면 .sav 남김), SAVE_GET / PUT / DEL = .sav. `/roms` 아래를 바꾸면 목록을 다시 읽는다 |
| CLI | `m42 list` (GB 는 롬 경로), `m42 run <id\|#>` (띄어쓰기 있는 id · 목록 번호), `m42 stat` 의 `gb` · `screen` 줄 |

`game.h` 는 `game_kind_t` (LUA · GB) 를 `game_info_t` · `game_item_t` 에 더하는 것만 했다. `app_api.h` 는 다시 미뤘다 (C 네이티브 앱이 더 생길 때, 00-context).

### 파일

```
ap/modules/ui/app/game/gb/
├── gb.cmake            헤더 자리 · 코어 정의 (MINIGB_APU_AUDIO_FORMAT_S16SYS, AUDIO_SAMPLE_RATE=16000) · -O2
├── gb_config.h         GB_CGB_SUPPORT 1, 화면 크기, 카트 RAM 32 KB
├── gb_core.h           코어 경계 (11_game + p_state · gbCoreSaveSize · gbCoreTitle)
├── gb_game.c/h         한 판: 롬 → PSRAM, 빌린 자리 나누기, 줄 → 무늬, 소리, 저장, 표지
├── core/walnut/        walnut_cgb.h (11_game 판) · core_walnut.c (상태를 받은 자리에) · LICENSE
└── apu/minigb_apu/     minigb_apu.c/h
```

게임 스레드 쪽 (`m42/m42_game.c`): `runPlayGb` (박자 · 일시정지 · 통계), `gbSound`, `gbCoverMake`. 목록 (`m42/m42_cart.c`): `scanRoms`.

## 2. 검증 (2026-12-19, V261219R7)

| 시험 | 결과 |
|---|---|
| 목록 (SD `/roms` 에 롬 5 개) | 16 게임 (내장 7, SD 4 + GB 5). 표지 Bubble Bobble 347 ms · Donkey Kong 1041 · Zelda 1190 · Super Mario Land 236 |
| Super Mario Land (64 KB, DMG) — 시작 · 오른쪽 4 초 · 점프 | **59.6 fps (제 속도)**, 프레임 평균 4.0 ms · 최대 9.8 ms, 화면 26.6 fps, 버린 프레임 0 |
| Donkey Kong (512 KB) — 11_game 에서 37 % 속도였던 것 | **59.5 fps**, 평균 6.0 ms · 최대 19.3 ms, 버린 0 |
| Zelda (Link's Awakening, 카트 RAM 8 KB) — 이름 넣고 시작 → 일시정지 | 일시정지 전에는 .sav 없음 → 일시정지 때 `Legend of Zelda.sav` 8192 B |
| Zelda 나가기 → 굽고 리셋 → 다시 켜기 | 파일 선택에 1 번 "AAAAA" 하트 3 개 — 저장이 남았다 |
| 짧은 KEY (100 ms) 로 일시정지 → 아래 · 아래 → A | 「나가기」, state idle |
| **Wario Land II** (GBC, 2 MB, 카트 RAM 32 KB) — R8 | 컬러 모드 (CGB), **59.5 fps**, 평균 8.4 ms · 최대 22 ms, 롬 읽기 359 ms, 소리 끊김 0 |
| **Harry Potter 2** (GBC, 4 MB) — R8 | **59.3 fps**, 평균 12.0 ms · 최대 25 ms (예산 72 %, 가장 무겁다), 버린 프레임 1, 롬 읽기 712 ms |
| 런처 (R8) | 목록 보기 구역 3 개 · 「게임보이 게임 7 개」, 거르기 게임보이 → 제목 `MONO42 · 게임보이`, 카드에 `GBC` 표 |
| 소리 20 초 (고친 뒤) | 비어 있던 횟수 0, 가장 적게 남은 양 38 ms, 앰프 계속 켜짐. 사용자가 들어 보고 괜찮다고 함 |

화면 (Super Mario Land · Donkey Kong · Zelda 파일 선택 · 일시정지): ![](images/56-gb.png)

런처 구역 · 게임보이 거르기 · Wario Land II · Harry Potter 2: ![](images/56-launcher-gbc.png)

## 3. 막혔던 곳

- **소리가 깨짐** (사용자가 들음) — 처음엔 16 초에 3 ~ 4 번 버퍼가 비었다. 처음에 쌓은 것이 한 프레임 (16 ms) 뿐인데 화면을 보낼 때 TE 를 최대 37 ms 기다리고, 프레임당 267 표본 × 59.73 = 초당 15,947 이라 16 kHz 보다 0.3 % 모자랐다. 비면 앰프가 꺼졌다 켜져 틱 소리도 났다 (앰프는 소리가 있을 때만 켠다, 33). → 처음 · 비었을 때 조용한 소리를 60 ms 깔고, 목표보다 모자라면 마지막 표본을 최대 64 개 이어 낸다.
- **일시정지 메뉴가 짧은 누름을 놓침** — 일시정지 동안 매 바퀴 메뉴를 다시 그리고 TE 를 기다려 보내서 한 바퀴가 100 ms 가까웠다. 100 ms KEY 가 두 번의 입력 읽기 사이에 끼었다. → 고른 줄이 바뀔 때만 그리고, 나머지는 10 ms 마다 입력만 본다. **Lua 게임의 일시정지 (runPlay) 도 같이 고쳤다.**
- `m42 run` 이 띄어쓰기 있는 id (`Super Mario Land (World)`) 를 받지 못했다 → 낱말을 이어 붙이고 목록 번호도 받는다.

## 4. 확인 필요

- **GBC 색 → 밝기** — 11_game 그대로 (밝기 6 비트 → 4 단계) 라 Wario Land II 가 꽤 어둡다. 밝기 구간을 다듬을지 본다.
- **GBC 표지** — 시작 4 초 뒤라 로고 · 안내문이 찍힌다 (Wario Land II, Harry Potter 2). 찍는 때를 늘리거나 고를 수 있게 할지.
- **SELECT+START 를 쓰는 게임** — 일시정지가 가로챈다. Zelda 의 저장 메뉴 (A+B+SELECT+START) 는 들어갈 수 없다 (나갈 때 · 일시정지 때 .sav 는 써진다). 길게 누르기 등으로 바꿀지 정한다.
- MBC3 시계 (포켓몬 금 · 은 등) 는 RTC 와 잇지 않았다.
- 롬 첫 뱅크 (16 KB) 를 SRAM 에 두는 것은 하지 않았다 — 이미 제 속도라 필요 없었다.
- `m42 stat` 의 `sound` 줄 target 은 Lua 값 (80 ms) 을 보인다 (GB 는 60 ms).
- 설정 · 정보 화면에 GB 항목 (무늬 · 소리) 은 없다.
