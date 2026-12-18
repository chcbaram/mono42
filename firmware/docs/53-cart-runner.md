# 53 카트 실행기 — SD 카드 게임

2026-12-19. V261219R47 → R48 (내장 게임 저장 lfs · 구역 접기 · 폴트 기록 자리), 부트로더 B261219R8.

SD 카드 `/games/<폴더>/cart.json` 의 게임이 내장 게임 뒤에 붙어 런처에서 그대로 돈다. 저장 (`save.m42`) 은 SD 게임은 SD, 내장 게임은 플래시 lfs 에 남는다.
런처는 내장 · SD 를 한 목록에서 구분하고 (머리줄 · SD 표 · 보기 거르기), 상단 바에 studio 연결 아이콘을 띄운다.
시험하다 **SD 에 폴더를 만들면 (`f_mkdir`) 보드가 리셋되는 버그** (55 부터) 를 찾아 고쳤다.

![목록 보기](images/53-list.png) ![카드 보기](images/53-card.png)

## 1. 무엇을 왜

### 목록 (`m42_cart.c`)

- 목록 = 내장 (`m42_games.inc` 의 `carts[]`) 먼저, 그 뒤 SD 를 **폴더 이름순**. 내장 i 는 목록 i 와 같아 측정 (`m42 bench`) 은 그대로 내장 번호를 쓴다.
- 한 칸 `m42_ent_t` 는 `game_info_t` 를 품는다. 내장은 펌웨어 글자를 가리키고, SD 는 자기 안의 글자 (id · title · version · author · entry · cover) 를 가리킨다. 전에는 `m42_cart_t` 를 `game_info_t` 로 바꿔 보던 것을 없앴다.
- **다시 읽기는 게임 스레드가 놀 때**: 부팅 때 한 번, 그 뒤 `gameRescan()` (런처가 SD 를 꽂고 빼는 것을 보고 부른다, CLI `m42 scan`). 임시 표에 다 읽은 뒤 **잠금 안에서 한 번에 바꾸고** `gameListGen()` 을 올린다.
- 목록을 읽는 쪽 (런처 그리기 · CLI) 은 `gameListLock()` 안에서. 잠금은 재귀 뮤텍스다 — 런처가 잠근 채 `gameRun()` 을 부르고 그 안에서 또 잠근다.
- 실행 요청은 번호가 아니라 **id** 로 넘긴다. 요청과 실행 사이에 다시 읽기가 끼어 번호가 바뀌어도 그 게임이 돈다.
- `cart.json` 은 평평한 JSON 이라 `"키": "글자"` 만 찾는 작은 해석기로 읽는다 (`\" \\ \n \uXXXX` → UTF-8). `id` · `title` 이 없으면 폴더 이름, `entry` 가 없으면 `main.lua`.
- `cart.json` 이 없는 폴더는 건너뛴다 (`m42 list` 의 skipped). 내장 게임의 저장 폴더 (`/games/blocks/save.m42` 만 있는 폴더) 가 그렇다.
- 최대 64 개 (내장 16 몫 + SD 48). 한 칸 약 460 B, 표는 PSRAM.

### 파일 읽기 · 쓰기 (런타임 호스트 함수)

| 런타임이 부르는 것 | 내장 게임 | SD 게임 |
|---|---|---|
| reader (`require` · `save.m42` 읽기) | 펌웨어 파일 표. `save.m42` 는 lfs `save/<id>.m42` (R48) | SD `/games/<폴더>/` 를 통째로 PSRAM 에 올려 두고 게임을 끝낼 때 비운다 (돌려준 버퍼는 그 `require` 가 끝날 때까지 유효해야 한다 — `m42.h`) |
| writer (`save.m42`) | lfs `save/<id>.m42` — RAM 에 모았다가 나중에 (아래 6절) | SD `/games/<폴더>/save.m42` |
| stream (음성 WAV) | 펌웨어 파일 표에서 복사 | SD 파일을 열어 두고 offset 으로 읽는다 |

- 처음 (R47) 에는 내장 게임 저장도 SD 에 두었다 — SD 가 없으면 남지 않아 R48 에서 lfs 로 옮겼다 (6절, 사용자 결정). SD 게임은 SD 가 없으면 어차피 돌지 않는다.
- 측정 (`m42 bench`) 과 표지 찍기는 **저장을 쓰지 않는다** (`m42EntOpen(i, false)`).
- 경로에 `..` 나 `/` 로 시작하는 것은 거절한다 (카트 밖으로 나가지 않게). 폴더는 쓰기 전에 차례로 만든다.
- SD 는 게임 스레드 (코어 1) 에서 읽고 쓴다. SD 드라이버가 부르는 태스크를 잠시 코어 0 으로 옮겨 처리한다 (32).

### 표지

1. 카트의 표지 — 내장은 `cover.pbm`, SD 는 `cart.json` 의 `"cover"` (PBM P4 200 × 150, 00-context 2026-12-18).
2. SD 게임은 찍어 둔 표지 `/games/<폴더>/.cover.pbm`. 머리 주석 `# m42 <진입 파일 크기> <날짜><시각>` 이 지금 진입 파일과 같을 때만 쓴다 — **게임을 고치면 다시 찍는다**.
3. 없으면 30 프레임 돌려 찍고, SD 게임은 2 의 파일로 남긴다. 다음 부팅부터는 찍지 않는다 (찍기 0.2 ~ 0.6 s → 읽기 10 ~ 27 ms).

`.` 으로 시작하는 이름이라 studio 도구 (`builtin-games.py`) 는 건너뛴다. `m42 list` 의 cover 칸: `cart` · `sd` (찍어 둔 것) · `shot` (이번에 찍음).

### 런처

- 목록 보기 — 전체 보기에 SD 게임이 있으면 「내장」「SD 카드」 머리줄. 고르기는 머리줄을 건너뛰고, 구역 첫 게임을 고르면 머리줄까지 보이게 올린다.
- 카드 보기 · 목록 오른쪽 — SD 게임은 **이름 오른쪽에 SD 표**. 처음에 표지 왼쪽 위에 두었더니 게임이 표지에 그린 제목을 가려 옮겼다.
- START 메뉴 첫 줄 「보기 ◀ 전체 ▶」 — ◀▶ · A 로 전체 / 내장 / SD. 메뉴는 열린 채 아래 목록이 바뀐다. nvs `ui_filter`.
- 보이는 게임이 없으면 안내 (SD 카드가 없습니다 / SD 카드에 게임이 없습니다 / 게임이 없습니다).
- 긴 이름은 글자 경계에서 잘라 `..` (`fitText`). 목록 · 카드 · 오른쪽 정보 · 표지 없을 때 · 불러오는 중 팝업 모두.
- 목록이 바뀌면 (`gameListGen`) 고른 게임을 **id 로 다시 찾는다**. SD 를 뺐다 꽂으면 그 게임으로 돌아온다.
- **studio 연결 아이콘** — 상단 바 MONO42 오른쪽에 작은 모니터. CDC 1 (studio 패킷 포트) 의 DTR 이 켜져 있으면 보인다. studio · `download.py` 는 포트를 열 때 DTR 을 켠다.

![studio 아이콘](images/53-studio-icon.png)

(위 그림은 SD 표를 옮기기 전 것. 아이콘만 본다.)

### SD 에 게임 넣기 (시험용)

정식 파일 주고받기는 61 (CDC 1 패킷, studio) 이다. 그 전에 시험하려고:

- CLI `storage recv <len> <crc32hex>` — `ready` 뒤에 `"/경로\n"` + 내용을 CLI 포트로 받아 crc 가 맞으면 `storageSave` (원자적). 폴더는 만든다. **경로를 명령줄에 넣지 않는 까닭**: CLI 한 줄 (공용 `cli.h`) 이 짧아 긴 경로에서 crc 칸이 잘렸다.
- CLI `storage rm <path>`.
- `tools/sd_put.py <게임 폴더> …` → `/games/<폴더이름>/`. `.` 파일 · `design.md` · `CLAUDE.md` · `save.m42` 는 건너뛴다. 약 20 KB/s (파일마다 원자적 저장 · 바이트 단위 CLI 읽기) — 작은 게임은 몇 초, baram (음성 11 MB) 은 10 분쯤이라 아직 올리지 않았다.

### 6. 내장 게임 저장 → 플래시 lfs (R48)

- 저장은 작다 — 최고 점수 하나 약 50 B, cube 61 B, timer 74 B, 가장 큰 baram (RPG) 302 B. 런타임 한도 16 KB.
- **lfs 를 64 → 512 KB** (`0xF80000` ~, 게임 영역 끝에서 뗌, [02](02-memory-map.md)). 자리가 바뀌어 첫 부팅에 포맷되고 설정이 초기화됐다 (사용자 허락). lookahead 8 → 16 B.
- 파일 `save/<id>.m42` = 머리 (magic · 길이 · crc) + 내용. 처음부터 덮어쓰고 닫을 때 한꺼번에 바뀐다 — nvs 와 같은 방식이라 공용 `fs.h` 를 고치지 않았다 (자르기 · 이름 바꾸기가 없다).
- **바로 쓰지 않는다**: lfs 쓰기는 두 코어를 멈춘다 (지우기가 끼면 수십 ms). 런타임 writer 는 RAM 에 받아 두고, 일시정지 메뉴를 열 때 · 게임을 끝낼 때 · 10 초 동안 바뀌지 않았을 때만 쓴다. 갑자기 전원이 꺼지면 마지막 10 초 안의 저장은 잃는다.
- 실측: timer 설정을 바꾸고 10 초 뒤 `[OK] m42 save save/timer.m42 74 B, 63187 us`, 그 사이 늦은 프레임 1. 리셋 두 번 뒤 `fs list save` → `86 timer.m42`, 다시 실행하니 바꾼 값 (04:00) 그대로.
- CLI: `m42 stat` 의 `save : lfs|sd, lfs writes N, last N us, pending`. `fs list [dir]` 이 폴더도 보인다.

### 7. 목록 보기 구역 접기 (R48)

게임이 많을 때를 위해 (사용자 요청). 목록 보기에서 ▲▼ 가 「내장」「SD 카드」 머리줄에도 선다. 머리줄에서 A = 그 구역 접기 / 펴기 (nvs `ui_fold`). 접힌 머리줄은 `▶ SD 카드 (3)`, 오른쪽에 「SD 카드 게임 3 개 · A 로 펼칩니다」. 카드 보기는 접기와 상관없이 모두 보인다. 고른 게임이 접히면 커서는 그 머리줄로.

![접기](images/53-fold.png)

### 8. 폴트 기록 자리 (R48 · B261219R8)

2절의 「폴트 기록이 부트로더를 지나면 사라진다」 를 고쳤다 (사용자가 A 안을 골랐다).

- 원인: 앱의 기록은 `.uninitialized_data` (`0x20000110`) 인데, 부트로더의 `.data` 가 바로 그 주소에서 시작한다.
- 고침: 두 프로젝트 모두 `pico_set_linker_script_var(… RAM_LENGTH 0x7FF00)` — SRAM 맨 끝 256 B 를 링커가 쓰지 않는다. 기록은 `MONO42_FAULT_LOG_ADDR` (`0x2007FF00`, 보드 헤더). 링커 파일을 따로 두지 않는다 (SDK 변수).
- 다른 안: POWMAN scratch 8 개 (32 B — panic 글자를 잃는다), PSRAM (힙에서 자리를 빼야 하고 캐시를 비워야 한다).
- 확인: `fault test udf` → 워치독 리셋 → 부트로더 → 앱 `fault info` 에 HardFault · PC · CFSR 이 남았다. RESET 버튼 · 전원은 아직 (23 처럼 리셋 종류마다 잴 것).

## 2. 막혔던 지점

### SD 에 폴더를 만들면 보드가 리셋된다 (55 부터, 고침)

`sd_put.py` 가 첫 파일에서 USB 가 끊겼다. `storage test` (32 에서 모두 OK) 도 똑같이 리셋되고, 지난 판 R46 도 같았다 — 53 이 아니라 그 전부터다.

- `reset info` 는 FAULT 인데 `fault info` 는 기록이 없다 — 폴트 기록은 앱 RAM (`.uninitialized_data`, 0x20000110) 에 있는데 **42 부터는 리셋하면 부트로더가 먼저 돌며 그 RAM 을 덮는다** (아래 확인 필요).
- 임시로 폴트 기록을 PSRAM 끝에도 복사하게 해서 (`xip_cache_clean_all()` 을 해야 남는다 — PSRAM 은 쓰기 저장 캐시) 읽었다: `MallocFailed`, `cli@c0`.
- 원인: FatFs `f_mkdir` → `dir_clear` 는 지우기 버퍼를 클러스터 크기 (최대 32 KB) 부터 받아 보고 **실패하면 반씩 줄인다 — 실패가 정상 흐름**. 그런데 `ff_memalloc` 이 RTOS 힙 (`pvPortMalloc`) 이었고, RTOS 힙은 실패하면 `MallocFailed` 훅이 리셋한다. 55 에서 RTOS 힙을 44 KB 로 줄여 (남은 3.9 KB) 첫 시도부터 실패했다.
- 고침: `ff_memalloc` · `ff_memfree` 를 PSRAM 힙 (`memMalloc`, TLSF — 실패하면 NULL) 으로 (`hw/driver/fatfs.c`). 쓰기는 PSRAM 에서 바로 보내도 되고 읽기는 `sd.c` 가 SRAM 을 거친다. `storage test` 모두 OK.

### 표지를 다시 찍는다?

다시 읽은 뒤 SD 표지가 `shot` 으로 나왔다. `sd_put.py` 로 `main.lua` 를 다시 올려 파일 시각이 바뀐 탓 — 바뀐 게임이니 다시 찍는 것이 맞다. 한 번 더 읽으면 모두 `sd` (10 ~ 27 ms).

## 3. 검증 (보드, 2026-12-19)

1. `storage test` — 모두 OK (고친 뒤).
2. `sd_put.py molly jukebox gildong` — 20 파일 260 KB, 13.3 s. `m42 scan` → `10 games (builtin 7, sd 3)`.
3. `m42 run molly` (SD) — 26.6 fps. `m42 run jukebox` — SD 의 `.mid` 를 읽어 재생, 볼륨을 바꾸고 멈추니 `/games/jukebox/save.m42` 60 B 가 생겼다. 곡을 처음 틀 때 한 프레임 110 ms (SD 에서 읽기), 소리 끊김 3.
4. 표지 — 처음 찍고 `.cover.pbm` 저장, 다시 읽으면 `sd` 9 ~ 27 ms.
5. 런처 화면 (위 그림) — 머리줄 · 스크롤 막대 · `길동, 새벽닭이 ..` 줄임 · SD 표 · 쪽 점 10 개. `launcher filter sd` 로 SD 3 개만.
6. studio 아이콘 — CDC 1 을 연 채 `launcher info` → `studio : connected (cdc 1 dtr)`, 화면에 아이콘.

CLI: `m42 list` (at fw/sd · cover 출처 · SD 폴더) · `m42 scan` · `launcher filter all|fw|sd` · `launcher info` (filter · studio) · `storage recv` · `storage rm`.

## 4. 확인 필요

- ~~폴트 기록이 부트로더를 지나면 사라진다~~ → 8절에서 고침. RESET 버튼으로 리셋했을 때도 남는지는 아직.
- 기기 버튼으로: SD 카드를 꽂고 빼며 목록이 바뀌는지, 게임 중 SD 를 빼면 (저장 실패 로그만 나고 게임은 계속), START 메뉴 보기 거르기.
- baram (음성 WAV stream) — 11 MB 라 올리지 않았다. 61 파일 주고받기 뒤에 본다.
- jukebox 첫 곡 110 ms 프레임 · 소리 끊김 — 큰 파일을 SD 에서 읽는 동안. 필요하면 미리 읽기.
- 내장 게임 저장 — 일시정지 · 끝에서 쓰는 것은 실측 (조용할 때 쓰기 63 ms). 게임 중 전원을 끄면 10 초 안의 것은 잃는다 (의도).
- R47 에서 SD `/games/<id>/save.m42` 에 남은 내장 게임 저장은 옮기지 않는다 (하루 쓴 시험 판).
