# 64 플래시 게임 설치 · RAM 실행

2026-12-19 · V261219R27 (런처 표기 FLASH) · R29 (런처 게임 관리 상자 7-1절)

studio 가 요청한 두 가지를 했다.

- **플래시 설치**: SD 없이 기기 플래시의 게임 영역 (`0x820000 ~ 0xF80000`, 7552 KB) 에 게임을 넣고, 바꾸고, 지운다.
- **RAM 실행**: 게임을 PSRAM 에 올려 바로 돌린다. 「임시 실행」이라 목록에는 나오지 않는다.

PC 는 61 의 파일 명령을 그대로 쓰고, 경로의 뿌리만 다르다. 같은 때에 DEV_INFO · PING 의 flags 를 u32 로 넓혔다 (proto 2, 4절).

## 1. 무엇을 했나

| | |
|---|---|
| 경로 | `/flash/games/<폴더>/<파일>` = 플래시 설치, `/ram/games/<폴더>/<파일>` = RAM 실행. LS · CRC · PUT · GET · RM · MKDIR (MKDIR 은 할 일 없이 OK) 이 이 경로를 받는다 |
| 확정 | PUT 한 파일은 PSRAM 에 모아 둔다 (stage). **게임 뿌리의 `cart.json` PUT_END 가 확정**이다. 확정하면 앞 판 (같은 폴더) 의 파일에 모은 것을 더하고 지운 것을 빼서 한 묶음을 만든다. 그래서 바뀐 파일만 보내도 된다. 바뀐 것이 없어도 확정하려면 `cart.json` 은 늘 보낸다 |
| 지우기 | 폴더째 RM (b0) 와 GAME_RM 은 바로 지운다. 파일 하나 RM 은 다음 확정에서 빠진다 |
| 버리기 | 모은 것은 60 초 동안 아무것도 오지 않으면 버린다. 다른 게임이나 다른 자리로 PUT 을 시작해도 버린다 |
| 플래시 형식 | 게임 하나 = 이어진 64 KB 블록 덩어리 (2절) |
| 실행 | 플래시 게임은 내장 게임처럼 XIP 에서 바로 읽는다 (복사 없음). RAM 게임은 PSRAM 의 묶음을 그대로 쓴다. 파일이 모두 메모리에 있으므로 흘려 읽는 `.wav` 같은 「추가 파일」 도 내장 게임과 같이 된다. 한도는 크기뿐이다 (3절) |
| 저장 | 플래시 게임은 lfs `save/<id>.m42` 에 저장한다. 같은 id 의 내장 게임과 같은 자리를 쓴다. RAM 게임은 **RAM 에만** 저장한다 (사용자 결정). 같은 게임을 다시 올리면 저장이 남고, 다른 게임을 올리거나 재부팅하면 비워진다 |
| 목록 | GAME_LIST `where` 2 = FLASH. 런처는 내장 → **FLASH** → SD 카드 → 게임보이 구역 순이고, `FLASH` 배지와 보기 거르기 「FLASH」 가 있다 (사용자 요청으로 영문 표기). RAM 게임은 목록 밖이다 |
| `where` 바이트 | RUN 과 GAME_RM 의 id 뒤 `[0][where]` (있으면): 0 내장 · 1 SD · 2 FLASH · 3 RAM. 없으면 목록 순서 (내장 → 플래시 → SD) 의 첫 것. **RUN where=3 은 id 를 비워도 된다** (지금 RAM 묶음) |
| STORE_INFO 0x0213 | 넣기 전에 자리를 본다 (3절). studio 는 이 값으로 「넣을 수 없다」 팝업을 미리 띄운다 |
| DEV_INFO flags | b10 FLASH_GAMES · b11 RAM_RUN |
| CLI | `m42 store` (영역 · 게임마다 자리) · `m42 store files` · `m42 store rm flash\|ram <폴더>`. `m42 list` 의 at 에 `fl` |
| PC | `tools/files.py install --to flash\|ram <폴더>`: 넣기 전에 STORE_INFO 로 자리를 보고, 기기에만 있는 파일은 지운다. `files.py store`, `files.py game-rm --where`, `game.py run [id] --where builtin\|sd\|flash\|ram`. `cmdproto.py` 에 `parse_store_info` · `store_need` |

### 구조

```
cmd 스레드   PUT_BEGIN /flash|/ram → PSRAM 버퍼 (size+1, 끝 0)
             PUT_END   → storeStagePut (모으기) ─ cart.json 이면 확정 ─┬ flash: flashCommit (지우기 → 파일 → 머리 → 읽어 확인 → 앞 판 머리 지우기)
                                                                     └ ram:   ramCommit (버퍼를 그대로 옮긴다)
             확정 · 지우기 → 바로 gameRescan → 게임 스레드 m42EntScan (플래시 → SD 순으로 칸을 만든다, RAM 칸은 목록 밖 M42_ENT_RAM)
게임 스레드   카트 파일 표 (m42_file_t) = 플래시 XIP 주소 · PSRAM 주소 → 내장 게임과 같은 reader
```

`m42_store.c` 가 영역과 묶음을 맡는다. 표는 모두 `PSRAM_BSS` 에 둔다 (정적 SRAM 을 늘리면 Lua 몫이 8 KB 씩 준다). 확정할 때만 4 KB SRAM 쓰기 버퍼를 malloc 한다. 플래시를 쓰는 동안에는 PSRAM 도 읽을 수 없기 때문이다.

## 2. 플래시 형식

```
덩어리 (64 KB 블록 n 개, 이어짐)
 0          store_head_t 96 B   magic "M42G" · fmt 1 · files · seq · head_size · used · dir[48] · rsv · crc
 96         store_ent_t 68 B × files   name[56] · off (덩어리 처음부터) · size · crc (zlib crc32)
 head_size  (4 KB 단위로 올림) 파일들: 4 B 정렬, 각 파일 끝에 0 하나 (Lua 소스를 그대로 쓴다)
```

- 머리 crc 는 「crc 칸을 0 으로 둔 머리 + 표」 의 crc32 다.
- 부팅과 확정 뒤에 64 KB 블록 머리를 훑어 magic · crc 가 맞는 것만 게임으로 본다.

쓰는 차례는 다음과 같다. **도중에 꺼져도 앞 판이나 새 판 하나가 남는다.**

1. 빈 자리를 고른다 (best fit). 64 KB 블록을 지운다.
2. 파일들을 쓴다.
3. 머리를 쓴다. magic 이 든 첫 4 KB 를 마지막에 쓴다.
4. 다시 읽어 머리 crc 와 파일 crc 를 확인한다. 틀리면 새 판의 첫 4 KB 를 지운다.
5. 앞 판의 첫 4 KB 를 지운다.

같은 폴더가 둘 남았으면 (5 직전에 꺼짐) seq 가 큰 것을 쓴다.

## 3. 크기 한도 · STORE_INFO

STORE_INFO 0x0213 은 요청 DATA 없이 83 B 를 돌려준다:

| 자리 | 형 | 이름 | |
|---|---|---|---|
| 0 | u32 | flash_total | 게임 영역 (7552 KB) |
| 4 | u32 | flash_free | 빈 블록 합 |
| 8 | u32 | flash_max | **가장 큰 이어진 빈 자리** — 한 판이 들어갈 수 있는 크기 |
| 12 | u32 | block | 65536 |
| 16 | u16 | flash_games | |
| 18 | u32 | stage_max | 한 번에 보내는 새 파일 합 (4 MB, PSRAM 에 모은다) |
| 22 | u32 | ram_max | 3 MB |
| 26 | u32 | ram_used | 지금 RAM 묶음 (0 = 없음) |
| 30 | u8 | ram_loaded | |
| 31 | char[48] | ram_dir | RAM 묶음 폴더 |
| 79 | u32 | last_ms | 마지막 확정 · 지우기 시간 |

플래시 한 판에 드는 자리는 다음 식으로 구한다 (점 파일 · `save.m42` 는 넣지 않는다):

```
need = align( align(96 + 68 × 파일 수, 4096) + Σ align(파일 크기 + 1, 4), 65536 )
```

| 조건 | 어기면 |
|---|---|
| need ≤ flash_max (바꿔 넣을 때도 그렇다 — 새 판을 다 쓴 뒤에 앞 판을 지운다) | `cart.json` PUT_END 가 NO_SPACE 0x0063, 모은 것은 버린다 |
| 새로 보내는 파일 합 ≤ stage_max, 파일 하나 ≤ stage_max | PUT_BEGIN / PUT_END 가 NO_SPACE |
| RAM: 파일 합 ≤ ram_max | NO_SPACE |
| 파일 수 ≤ 128, 이름 (폴더 안 경로) < 56, 폴더 < 48, 플래시 게임 ≤ 32 | BAD_ARG · NO_SPACE |

- 플래시 빈 자리는 조각날 수 있다. 시험에서는 free 2880 KB 일 때 flash_max 1792 KB 였다. 그래서 판단은 flash_free 가 아니라 **flash_max** 로 한다. 모으기 (조각 정리) 는 하지 않았다.
- 펌웨어 업데이트는 앱 영역 (0x041000 ~) 만 쓴다. 게임 영역은 따로라 업데이트 뒤에도 남는다. 내장 게임은 앱 안에 있어 겹치지 않는다.

## 4. DEV_INFO · PING flags u32 (proto 2)

flags 를 16 비트 중 12 개까지 써서, 앞으로 늘릴 자리를 위해 u32 로 넓혔다. studio 도 배포 전이라 칸을 제자리에서 넓혔다 (사용자 결정).

- DEV_INFO 는 174 B 이고 flags 뒤 칸이 모두 +2 B 밀린다.
- PING 은 `flags u32 · uptime u32 · event_seq u32` 12 B 다.
- proto 1 → 2 이므로 studio 는 proto 가 2 가 아니면 옛 펌웨어로 본다.
- 표는 [60](60-device-protocol.md) 에 있다.

## 5. 막혔던 지점

| 증상 | 원인 · 해결 |
|---|---|
| 설치 확정 중 보드 리셋, `fault info` = MallocFailed (cmd) | SMP 에서 SDK `flash_safe_execute` 는 부를 때마다 다른 코어에 "flash lockout" 태스크 (스택 1 KB + TCB) 를 RTOS 힙에서 만든다. 그 태스크는 스스로 지워져서 **idle 태스크가 돌 때에야** 메모리가 돌아온다. 4 KB 쓰기를 쉬지 않고 이어 가니 남은 힙 8 KB 가 바닥났다. → `flashExecute()` 가 힙이 6 KB 아래면 1 틱씩 (최대 20) 양보한다 (`hw/driver/flash.c`). lfs · nvs 처럼 드물게 쓰는 곳도 같은 길을 지난다 |
| 확정 (3.5 MB 에 20 초 남짓) 동안 CLI · 런처가 멈춤 | cmd 스레드가 지우기 · 쓰기를 쉬지 않고 이어 같은 코어의 낮은 태스크가 굶었다 → 64 KB 지울 때마다 · 16 KB 쓸 때마다 1 ms 양보 |
| 같은 id 가 내장 · 플래시에 있으면 GAME_LIST 의 「도는 중」 이 둘 다 켜짐, 도는 SD 게임 판단도 id 로 | 도는 게임의 목록 번호 (`gameRunningIndex`) 로 비교 |
| 설치 확정 바로 뒤 RUN 이 NOT_FOUND | 목록 다시 읽기가 1 초 조용함을 기다리고 게임 스레드에서 따로 돌아, RUN 이 옛 목록을 봤다 → 저장소가 바뀌면 바로 `gameRescan`, RUN 은 다시 읽기가 끝날 때까지 (최대 5 초) 기다린다 |
| RAM 게임이 "no main.lua (sd ready)" | `m42EntOpen()` 이 목록 밖 번호 (M42_ENT_RAM) 를 -1 로 막아 SD 쪽으로 갔다 → `m42EntGet()` 으로 판단 |
| 4 MB 넘는 파일이 NO_MEM | SD 와 같은 `FILE_PUT_MAX` 검사가 앞에 있었다 → 저장소 경로는 NO_SPACE (studio 가 「자리가 없다」 로 보인다) |
| 부팅 직후 3.7 MB 파일 하나가 NO_MEM | **확인 못 함.** 다시 보내니 받았다. PSRAM 최고 사용량이 7.9 MB (힙 전부) 였다. 부팅 때 GB 표지를 만들며 롬 (최대 4 MB) 을 PSRAM 에 올린 시간과 겹친 것으로 추정한다. studio 는 NO_MEM 이면 잠시 뒤 다시 보내면 된다 |

## 6. 재 본 값 (V261219R24 ~ R26)

| | |
|---|---|
| cube (7 파일 88 KB → 128 KB 자리) | 설치 1.3 s (확정 1.0 s: 지우기 532 ms · 쓰기 466 ms). 프레임 11.04 ms (내장판과 같다) |
| 갱신 (파일 1 개 바꿈 · 1 개 지움) | 0.8 s, 새 자리에 쓰고 앞 판 지움 |
| 3.5 MB 게임 | 34.8 s = USB 약 12 s (276 ~ 343 KB/s) + 확정 22 s (지우기 54 블록 14 s · 쓰기 7.5 ~ 9 s) |
| 확정 중 리셋 (지우기 단계 · 쓰기 단계 각각) | 둘 다 앞 판이 그대로 (crc 같음), 실행됨 |
| RAM 실행 molly | 올리기 0.1 s, 프레임 16.6 ms (SD 판 17.5) |
| RAM 저장 | 세 번 켜면 3 (`save.get/set` 시험 카트). 같은 게임을 다시 올려도 남음 |
| 플래시 저장 | lfs `save/<id>.m42` 57 B, `files.py save-get` 으로 읽힘 |
| 자리 없음 | 도구 사전 검사로 막고 (baram 11 MB: "needs 11520 KB, largest free 7296 KB"), 기기에서도 확정 NO_SPACE · 모은 3.7 MB 를 풀었다 |
| RTOS 힙 최저 | 3 KB (양보 기준 4 KB 일 때) → 기준 6 KB 로 올렸다 |
| Lua SRAM 몫 | 144 KB 그대로 (정적 RAM 345,028 B) |

## 7. 검증 방법

```bash
cd firmware/mono42-fw
python3 tools/files.py store
python3 tools/files.py install --to flash <게임 폴더> [이름]     # 두 번째는 바뀐 것만
python3 tools/game.py run <id> --where flash
python3 tools/files.py games                                    # FLASH 줄 · RUN 표시
python3 tools/files.py install --to ram <게임 폴더> && python3 tools/game.py run --where ram
python3 tools/files.py game-rm <id> --where flash
```

CLI: `m42 store files`. 확정 중 리셋은 `install` 을 돌리고 CDC 0 에 `reset reset` 을 보낸다.

## 7-1. 런처 게임 관리 상자 (V261219R28 ~ R29)

사용자 제안: 게임을 고른 채 키를 누르면 오른쪽에 관리 상자가 뜨고, 게임 정보를 보거나 지운다. 기기에서도 게임을 지울 수 있게 했다.

| | |
|---|---|
| 여는 키 | 카드 보기 **B**, 목록 보기 **▶ · B** (사용자 결정. 카드 보기의 ◀▶ 는 게임 넘기기라 B 를 같이 쓴다. ▶ 는 써 보고 남길지 정한다). 안내줄에 「B 관리」 |
| 항목 | 그 칸에 되는 것만: 게임 정보 · 저장 지우기 (저장이 있을 때) · 게임 지우기 (내장이 아닐 때) · 닫기 |
| 게임 정보 | id · 버전 · 제작 · 위치 (내장 / FLASH / SD 카드 / 게임보이) · 경로 · 크기 · 저장 크기. GB 는 종류 (GB · GBC) |
| 지우기 확인 | 「게임을 지울까요? (저장도)」 — 지우기 · 게임만 (저장 남김) · 취소. 저장만이면 지우기 · 취소. **처음 커서는 「취소」** |
| 지우는 곳 | 런처 (main 스레드) 는 요청만 하고 **cmd 스레드가 지운다** (`cmdFileRemoveStart` · `cmdFileRemoveDone`). studio 의 GAME_RM 과 같은 함수 (`gameRemove`) · 같은 스레드라 정적 버퍼 · 지우기가 겹치지 않는다. 그동안 「지우는 중...」, 실패하면 이유 (SD 없음 · 게임이 도는 중 · 내장) |
| 저장 지우기 | 고른 **그 칸** 의 저장만 (`gameSaveDelItem`). 전에는 id 로 찾아 같은 id 의 내장 · SD 가 있으면 다른 쪽 저장을 지울 수 있었다. 내장 · FLASH = lfs `save/<id>.m42` (둘이 같은 자리), SD = `save.m42`, GB = `.sav`, RAM = RAM 저장 |
| 메모리 | 칸 · 요청 구조체는 `PSRAM_BSS` (정적 SRAM +96 B, Lua 몫 144 KB 그대로) |

확인 (R29):
- SD 시험 게임 (저장 57 B) 에서 목록 ▶ → 게임 정보, 저장 지우기 (목록의 저장이 없어짐).
- 카드 B → 게임 지우기 · 게임만 → 폴더에 `save.m42` 만 남음.
- FLASH 시험 게임 → 지우기 (저장도) → 목록 · lfs 저장 모두 없음.
- 내장 cube 는 정보 · 닫기만, 저장 없는 FLASH cube 는 저장 지우기가 없다.

### 같이 고친 것

- **GAME_LIST (첫 쪽) · GAME_RM 도 목록 다시 읽기를 기다린다** (최대 5 s). studio 가 확정 직후 GAME_LIST 에 새 게임이 1 ~ 2 초 늦게 나와 GAME_RM 이 NOT_FOUND 인 것을 짚었다. studio 는 GAME_LIST 타임아웃을 10 s 로 늘렸다.
- **런타임 mono42-studio 3dd761f** (`upstream.json`). molly 가 2017 프레임째 `draw()` 안 `poly` 에서 「frame too long」 (1 s 한도) 으로 멈췄다. 런타임 `m42_line` 이 화면을 가로지르는 선을 먼 끝점 (큐브 꼭짓점 투영이 카메라 면 가까이에서 아주 큼) 까지 점마다 따라갔다. 펌웨어가 원인을 짚어 studio 에 보냈고, studio 가 먼 선을 먼저 자르게 고쳤다. `m42_fb.c` 는 SRAM 실행 코드라 정적 SRAM 이 2 KB 늘었지만 (347,172 B) Lua 몫은 144 KB 그대로다. molly 2807 프레임까지 오류 없이 돌았다 (최대 19.8 ms). 드문 경우라 고친 것을 같은 장면으로 확인하지는 못했다 (studio 는 시험 `far_lines_are_clipped_not_walked` 로 확인).

## 8. 확인 필요 · 하지 않은 것

- **런처에서 같은 id 를 한 줄로 합치고 A 로 「어디서 실행」 팝업** (TODO 로 보류, 2026-12-19 사용자 결정). 지금은 구역마다 따로 나온다. 하게 되면 관리 상자 (7-1절) 에 한 줄로 넣는 것이 자연스럽다.
- 관리 상자의 ▶ 키를 남길지 (사용자가 써 보고 정한다). 게임 정보에 FLASH 가 차지한 자리 (KB) 는 넣지 않았다.
- 처음 R29 를 굽고 `game.py run molly` 30 초 뒤 게임이 꺼져 있었다 (idle). 다시 돌리니 2807 프레임까지 정상. 원인 확인 못 함.
- 플래시 빈 자리 조각 모으기는 하지 않았다. flash_max 로만 판단한다.
- 부팅 직후 큰 PUT 의 NO_MEM (5절) 원인 확정.
- 확정 중 실제 전원 끊기 (CLI 리셋으로만 봤다).
- 보기 거르기의 nvs 번호가 하나씩 밀렸다 (「FLASH」 가 SD 앞에 들어감). 전에 「SD 카드」 로 걸어 두었으면 한 번 「FLASH」 로 보인다.
- RAM 게임이 도는 동안 RAM 묶음을 다시 올리면 GAME_RUNNING 으로 막는다. 끝낸 뒤 올린다.
