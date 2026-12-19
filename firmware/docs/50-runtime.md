# 50. Lua 런타임 이식

> 2026-12-17, V261217R25. 첫 보드 (SER 4FA650B94175F3E0). 런타임 mono42-studio `e489383`.
> studio 세션과 같이 했다 — 입력 · 계약은 studio 가 정하고, 측정 결과는 studio 가 기기 어림 (studio 12) 에 쓴다.

## 1. 무엇을 왜

studio 의 Lua 런타임 (C 엔진 + Lua 5.4.9) 을 펌웨어에 넣고, pico-bench (Pico 2, 150 MHz, PSRAM 없음) 와 같은 측정을 기기에서 돌렸다. 화면 출력은 51, 카트 실행은 53 이다.

### 런타임은 복사하지 않고 리비전을 고정해 받는다

```
firm-sdk/upstream.json              mono42-studio 커밋 고정, sparse: runtime · games · tools/pico-bench
firm-sdk/tools/fetch_upstream.py    qmk-link 것 그대로 (설명만 바꿈)
firm-sdk/upstream/mono42-studio/    받은 것 (.gitignore, 3.6 MB)
```

- 런타임은 시뮬레이터와 기기가 같이 쓰는 소스 한 벌이다. 펌웨어에 복사본을 두면 갈라진다. 고칠 일은 studio 저장소에서 한다.
- 클론한 뒤 `python3 firmware/firm-sdk/tools/fetch_upstream.py` 한 번. 받은 리비전이 `upstream.json` 과 다르면 CMake 가 멈추고 이 명령을 알려 준다.
- 같이 개발할 때: `cmake -S . -B build -DM42_RUNTIME_DIR=~/hdd/git/mono42-studio/runtime` — studio 작업 트리를 바로 쓴다. `m42 info` 의 리비전에 `-dirty` 가 붙는다.
- 리비전을 올릴 때: `upstream.json` 의 `rev` 를 바꾸고 `fetch_upstream.py`.

### 폴더 (2026-12-17 사용자 확정, 2026-12-18 `ui/app/` 아래로 옮김)

```
ap/modules/ui/app/game/
├── game.h           (52) 런처가 보는 게임 목록 · 실행 · 표지
├── m42/             Lua 게임
│   ├── m42.cmake        런타임 소스 · 측정 파일을 빌드에 넣는다 (src/CMakeLists.txt 가 include)
│   ├── m42_config.h     기기용 설정 — 런타임의 m42.h 가 __has_include 로 부른다
│   ├── m42_game.c       (52) 게임 스레드 · 실행 · 일시정지 · 표지 · CLI `m42`
│   ├── m42_bench.c      측정 (`m42 bench · frames · gc`)
│   ├── m42_host.h       (52) 위 둘이 같이 쓰는 것
│   ├── m42_assets.S.in  측정 lua · 예제 게임 · 글꼴을 .incbin (경로는 configure_file 이)
│   └── m42_app.c        (53) SD 의 카트 실행
└── gb/              (56) GB 에뮬레이터 — 여기 둘지 ui/app/gb/ 로 둘지는 56 에서. app_api.h 도 그때
```

런처는 `ui/launcher/`, 그리기는 `ui/gfx/` (52). 처음 (2026-12-17) 에는 `ap/modules/game/` 에 두었다가, "화면을 차지하면 `ui/app`" 규칙 (2026-12-16) 에 맞춰 옮겼다 (00-context).

### 기기 설정 (`m42_config.h`)

| 항목 | 값 | 까닭 |
|---|---|---|
| `M42_COUNT_INSTR` | 0 | 명령 수 hook 이 Lua 를 2 배 느리게 한다 (studio 12). 대신 한 프레임이 1 초를 넘으면 코어 1 의 알람이 `m42_vm_interrupt()` |
| `M42_REALLOC` · `M42_FREE` | `mpool` (SRAM 몫 → PSRAM 몫, [30](30-psram.md)) | 작은 게임은 SRAM 안, 큰 게임도 돈다 |
| `M42_SPR_POOL_ATTR` | `.psram_bss` (128 KB) | 그리기 시간이 SRAM 과 같다 (아래). 그만큼 Lua 힙 SRAM 몫이 는다 |
| `LUA_32BITS` | 0 (원본 그대로) | 시뮬레이터와 같아야 한다 |

### 내장 게임 목록은 studio 가 정한다 (2026-12-19)

펌웨어에 박는 게임은 **studio `cart.json` 의 `"builtin": true`** 다 (studio 82b1d2d 요청). 펌웨어는 목록을 손으로 적지 않는다.

```
studio tools/builtin-games.py  ─▶  build/src/m42/builtin-games.json   (구성 때, m42.cmake)
mono42-fw tools/mkgames.py     ─▶  build/src/m42/m42_games.S           게임 파일마다 .incbin
                                    build/src/m42/m42_games.inc         extern · 파일 표 (files[0] = entry) · carts[]
                                    build/src/m42/m42_games.S.deps      넣은 파일 (OBJECT_DEPENDS)
m42_game.c                     ◀─  #include "m42_games.inc"
```

- 기호는 `g<게임>_<파일>` — 파일 이름이 무엇이든 C 이름이 깨지지 않는다. 파일 목록은 studio 도구가 고른다 (Lua · 표지 · 자료, `*.md` · `*.py` · `save.m42` 는 뺀다).
- `cart.json` 이 바뀌거나 게임 폴더에 파일이 생기면 다시 구성된다. 게임 파일 내용만 바뀌면 `m42_games.S` 만 다시 어셈블한다 (`.incbin` 은 컴파일러가 의존을 몰라 `OBJECT_DEPENDS` 를 건다 — 앞서 손으로 적던 `m42_assets.S` 는 Lua 를 고쳐도 다시 빌드되지 않았다).
- 순서는 폴더 이름순이다 (blocks · bricks · bugtap · cube · **piano · tiltball** · timer). 앞서 손으로 적은 순서에서 piano 가 tiltball 앞으로 왔다. 런처 · `m42 list` 순서가 이것이다.
- `m42 bench` 의 게임 측정 (cube · blocks · … · scroll7) 은 카트 id 로 찾는다. builtin 이 꺼진 게임은 `ERROR … is not builtin` 으로 건너뛴다. 측정 lua (pico-bench) 는 `m42_assets.S.in` 그대로.
- 이 도구가 들어간 studio `82b1d2d` 로 upstream 을 올렸다 (`firm-sdk/upstream.json`, sparse 에 `tools/builtin-games.py`). 런타임 변화는 `87ce642` (CUBE 스테이지 3 안내 문구) 뿐.
- 2026-12-19 (64): studio `3dd761f` 로 올렸다 — `m42_line` 이 먼 끝점을 점마다 따라가던 것 (molly 「frame too long」) 고침. `m42_fb.c` 는 SRAM 실행이라 정적 SRAM +2 KB, Lua 몫 144 KB 그대로 ([64](64-flash-ram-games.md) 7-1절).
- 확인 (V261219R46): `m42 list` 7 개 · 표지, `m42 run cube` 26.3 fps, `m42 bench 0 2048 blocks` 평균 4.03 ms, `lua` 7.43 ms.

### 게임 스레드

- `m42` 스레드는 코어 1 에 묶인다 (스택 16 KB, 측정 중 쓴 양 약 5.5 KB). 화면 · SD · 소리 · USB 는 코어 0.
- 런타임은 전역 상태 하나라 `m42_*` 는 모두 이 스레드에서만 부른다 (`m42_snd_mix` 도). 예외는 `m42_vm_interrupt` 하나 — 알람을 이 스레드가 코어 1 에서 만든 alarm pool 에 걸고, `m42_vm_load` · `m42_vm_frame` 직전에 켜고 직후에 끈다 (studio 권고).
- 불러오기 (`init` 까지) 한도는 10 초 따로 둔다. CUBE 는 불러오는 데 0.8 ~ 1.2 초 걸린다.
- **Lua 힙 SRAM 몫은 부팅 때 한 번 받아 둔다** (160 KB, 안 되면 16 KB 씩 줄여). `mpoolCreateWith()` 로 게임마다 그 버퍼에 풀을 만든다. 게임마다 `malloc` 하면 SRAM 이 쪼개져 받을 수 있는 크기가 매번 줄었다 (아래).

## 2. 막혔던 지점

- **`malloc` 이 모자라면 멈췄다** — SDK 기본 `PICO_MALLOC_PANIC` 이 `panic("Out of memory")` (폴트 기록 `m42@c1`). pico-bench 처럼 `PICO_MALLOC_PANIC=0` 으로 바꿔 NULL 을 돌려주게 했다. 펌웨어 전체에 걸리지만, 지금 `malloc` 을 부르는 곳은 모두 NULL 을 확인한다 (확인함).
- **SRAM 이 모자랐다** — 런타임 정적 RAM (화면 버퍼 · 글자 · 기록 등 약 64 KB) 에 스프라이트 공간 128 KB 를 SRAM 에 두니 RAM 85 %, `malloc` 으로 남은 것 59 KB. Lua 힙 SRAM 몫은 48 KB 밖에 못 줬다. 스프라이트 공간을 PSRAM 으로 옮겨 RAM 60 %, 남은 것 187 KB.
- **남은 187 KB 를 한 덩어리로 못 받았다** — 받을 수 있는 크기가 120 → 96 KB 로 측정할 때마다 줄었다 (다른 것들이 받고 돌려주며 쪼갬). 부팅 때 한 번 받아 두는 것으로 풀었다. 그 대신 게임이 없을 때도 160 KB 를 쥐고 있다 → 53 에서 게임을 시작할 때 받을지 다시 본다.
- **CUBE 불러오기가 1 초를 넘었다** — 프레임 알람 (1 초) 에 걸려 `frame too long`. 불러오기 한도를 따로 10 초로.
- baram-term 이 꺼져 있을 때 포트를 직접 열어 재다가, baram-term 이 켜지자 멈추고 baram-term 으로 다시 쟀다 (한 포트를 둘이 열면 받는 글자가 나뉜다).

## 3. 잰 값 (300 MHz, -O3, 코어 1)

### 일마다 (평균 / 최대 ms)

| 일 | Pico 2 xip 150 MHz (studio 12) | **기기** 힙 SRAM 160 KB | 힙 SRAM 48 KB |
|---|---|---|---|
| int | 12.0 | **6.95** / 7.03 | 6.88 |
| tab | 6.5 ~ 10.8 | **3.90** / 5.00 | 3.91 |
| flt | 3.8 | **2.70** / 2.84 | 2.71 |
| lua (섞음) | 8.9 ~ 11.1 | **6.28** / 8.05 | 7.22 |
| blocks | 5.1 / 8.4 | **3.53** / 5.85 | 4.21 |
| bricks | 5.7 / 8.0 | **3.88** / 6.77 | 4.35 |
| bugtap | 3.0 / 5.0 | **2.30** / 4.16 | 2.33 |
| tiltball | 2.9 / 3.4 | **2.13** / 2.86 | 2.17 |
| CUBE 스테이지 1 (흉내 입력) | 메모리 모자람 | **17.3** / 29.1 | 23.2 / 37.3 |
| CUBE 스테이지 4 | — | **24.5** / 45.9 | 31.5 / 53.1 |
| CUBE 스테이지 5 | — | **29.3** / 55.6 | 36.6 / 65.5 |
| CUBE 스테이지 7 | — | **22.8** / 46.0 | 30.2 / 56.2 |

- 작은 예제 넷은 힙이 SRAM 안 (PSRAM 으로 넘침 0). 27 fps 한 프레임 37 ms 에 넉넉하다.
- **CUBE 는 평균은 들어오지만 방 돌리기 프레임 (A + 좌우) 이 46 ~ 56 ms 로 37 ms 를 넘는다.** 힙 최고 543 KB (SRAM 159 + PSRAM 399 KB). 힙 SRAM 몫을 48 KB 로 줄이면 25 ~ 35 % 느려진다 → PSRAM 에 놓인 힙이 느린 몫이 크다.
- CUBE 스테이지는 studio 가 준 메뉴 입력으로 골랐다 (START → 아래 둘 → 오른쪽 n-1 → A, 70 프레임 뒤부터 A 를 누른 채 30 프레임마다 RIGHT). 프레임마다 시간은 `m42 frames cube4` — studio 가 시뮬레이터 어림과 맞춘다.
- **클럭은 2 배인데 1.4 ~ 1.7 배.** 컴파일 옵션은 pico-bench 와 같고, 코어 0 의 화면 갱신을 꺼도 (`info off`) 같다. 플래시 XIP 캐시를 놓칠 때 기다리는 클럭이 300 MHz 에서 두 배라서로 본다 (pico-bench 에서 SRAM 실행이 예제를 2 배 빠르게 했다) → 55 에서 뜨거운 코드 SRAM 실행으로 잰다.
- CUBE 불러오기 0.81 ~ 0.84 초 (힙 SRAM 48 KB 면 1.17 초).
- studio 가 같은 입력을 시뮬레이터에 넣어 프레임마다 맞춰 봤다: **같은 장면** (A 다음 프레임이 격자 채우기, 무거운 프레임이 방 돌리기 자리). 작은 게임은 시뮬레이터 어림이 25 ~ 30 % 넉넉하다 (Lua 명령 하나 0.49 us). CUBE 는 어림의 1.75 배 — 그리기는 어림보다 빠르고 Lua (+ GC) 만 명령 하나 1.3 ~ 1.4 us 로 느리다 → PSRAM 힙.

### CUBE 힙 SRAM 몫 · GC 설정 (studio 요청 실험)

| 힙 SRAM 몫 | cube4 | cube5 | cube7 | 불러오기 |
|---|---|---|---|---|
| 48 KB | 31.0 / 52.3 | 36.5 / 64.7 | 30.0 / 53.9 | 1.13 초 |
| 96 KB | 27.8 / 49.8 | 32.9 / 60.8 | 26.9 / 51.1 | 0.97 초 |
| 160 KB | 24.7 / 46.1 | 28.6 / 56.1 | 22.8 / 46.6 | 0.83 초 |

- 더 큰 몫 (studio 가 바란 288 KB) 은 SRAM 이 모자라 못 쟀다.
- GC (cube5, 160 KB): 게임의 `collectgarbage("incremental", 120, 400)` 를 바꿔 봤다 — (200, 200) 28.7 / 61.9, generational (20, 100) 29.7 / 58.7. **나아지지 않는다.** `m42 gc` 로 시험한다.

### C 쪽 (한 번, us)

| | Pico 2 150 MHz | 기기 |
|---|---|---|
| `snd_mix` 533 샘플 조용 · 8 음 | 610 · 3,620 | 380 · 2,010 |
| 'int' 를 C 로 | — | 202 |
| `cls` · 회색 | 56 · 205 | 28 · 161 |
| `rect` 채우기 400×300 검정 · 회색 | 320 · 392 | 190 · 276 |
| `text` 28 자 기본 · galmuri11 | 300 · 295 | 198 · 201 |
| `spr` 16×16 | 106 | 82 |

- 스프라이트 공간 SRAM ↔ PSRAM: `spr` 81 ↔ 82 us, 나머지도 같다. 스프라이트 하나가 작아 캐시에 든다.
- `snd_mix` 8 음이 2 ms — 54 에서 게임 프레임마다 게임 스레드가 부른다 (프레임 예산에서 뺀다).

## 4. CLI

```
m42 info                              런타임 리비전 · 설정 · SRAM 힙 · 남은 SRAM
m42 bench [sram_kb] [psram_kb] [일]   모두 또는 한 일. 키를 누르면 멈춘다
m42 frames cube4|cube5|cube7          마지막 측정의 프레임마다 us, 넣은 버튼 (CSV)
m42 gc incremental|generational a b   시험: 게임의 collectgarbage("incremental", …) 를 이 값으로 (off 면 원래대로)
```

## 5. 검증 방법

1. `python3 firmware/firm-sdk/tools/fetch_upstream.py` → 빌드 → 굽기.
2. `m42 info` — `runtime e489383`, `spr pool 128 KB PSRAM`, `sram heap 160 KB`.
3. `thread info` — `m42` 의 core mask `0x2`.
4. `m42 bench` (2 분 남짓) → 위 표와 비교. `loop` 의 `frame too long` 은 정상 (끝없는 반복을 1 초에 멈추는지 보는 일).
5. `fault info` — 기록 없음.

## 확인 필요

- [ ] 뜨거운 코드 SRAM 실행 · 클럭 · `LUA_32BITS` 로 CUBE 방 돌리기를 37 ms 안에 (55). studio 에서 게임 쪽으로 줄일 거리도 (`games/cube/design.md`)
- [ ] 게임이 없을 때도 쥐고 있는 Lua 힙 SRAM 160 KB — 53 에서 게임 시작 때 받을지
- [ ] 남은 `malloc` SRAM 24 KB 로 52 런처 · 53 실행기가 충분한지
- [ ] 30 의 `mpool bench` 는 SRAM 경우 (256 KB · 64 KB) 를 이제 못 만든다 (`create fail`) — 게임 스레드가 160 KB 를 쥐고 있어서. PSRAM 경우만 돈다. 53 에서 SRAM 몫을 게임 시작 때 받게 되면 다시 된다
- [ ] 화면에 내보내기 (51) — 같은 입력의 화면이 시뮬레이터와 같은지
- [ ] pico-bench SDK 2.1.1 과 펌웨어 2.3.0 차이 — 같은 코드를 Pico 2 에서 2.3.0 으로 재지는 않았다
