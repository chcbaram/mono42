# 61 파일 주고받기 — SD 파일 · 게임 관리 · 저장 · 시계

2026-12-19 · V261219R2

studio 가 CDC 1 패킷으로 게임을 SD 에 넣고 · 바뀐 파일만 다시 보내고 · 지우고 · 저장을 가져오고 넣게 했다.
명령은 studio 가 「기기 게임 관리」 (studio docs/14) 로 부탁한 것과, 61 을 하는 동안 더 부탁한 세 가지 (끊김 정리 · 설치 중 감추기 · 시계) 다.
패킷 · 대역은 [60](60-device-protocol.md) 과 같다.

## 1. 무엇을 했나

| | |
|---|---|
| SD 파일 0x0200 ~ | LS · CRC · PUT (BEGIN / DATA / END / ABORT) · GET (BEGIN / DATA) · RM (폴더째) · MKDIR |
| 게임 0x0210 ~ | GAME_LIST (내장 + SD, 크기 · 저장 · 도는 중) · GAME_RM (저장 남기기 고름, 내장은 막음) · GAME_SCAN |
| 저장 0x0218 ~ | SAVE_GET · SAVE_PUT · SAVE_DEL — 내장 게임은 lfs `save/<id>.m42` (머리 12 B 를 기기가 떼고 붙인다), SD 게임은 `/games/<폴더>/save.m42` |
| TIME_SET 0x0102 | PC 시각 (UTC epoch) + 시간대 → RTC (studio 요청, 장치 대역) |
| DEV_INFO | flags b2 FILES = 1 |
| CLI | `dev file` (PUT · GET 상태, 횟수 · 바이트, 버린 수, 다시 읽은 수, 마지막 오류) |
| PC | `tools/files.py` (ls · put · install · get · rm · mkdir · games · game-rm · scan · save-get / put / del · time · abort-test), `cmdproto.py` 에 61 상수 · 오류 이름 |

`tools/sd_put.py` (53, CLI 로 날 바이트, 약 20 KB/s) 는 남겨 두지만 이제 `files.py install` (약 300 KB/s, 바뀐 파일만) 을 쓴다.

### 구조

```
cmd 스레드: cmdDevProcess (0x01xx) → cmdFileProcess (0x02xx) → cmdBootProcess (0x00xx)
            매 바퀴 cmdDevUpdate (이벤트) · cmdFileUpdate (버리기 · 다시 읽기)
cmd_file.c ─ SD: FatFs 직접 (재진입 가능 FF_FS_REENTRANT) · 저장은 storageSave (원자적)
           ─ 게임 · 저장: game.h 의 gameItem · gameSaveGet / Put / Del → m42_cart.c
```

- **PUT 은 PSRAM 에 모았다가 END 에서 crc 가 맞을 때만 `storageSave`** (.tmp 에 쓰고 이름 바꾸기, 32). SD 에는 다 받은 파일만 생기고 앞 파일은 끝까지 남는다. 그래서 끊겨도 SD 에 치울 임시 파일이 없다 — 쓰다 전원이 꺼진 .tmp · .bak 은 storage 가 다음에 열 때 정리하고 되돌린다 (32 부터).
- **끊김 정리**: PUT_ABORT, 10 초 동안 아무것도 오지 않음, CDC 1 이 닫힘 (DTR 이 켜져 있다가 꺼짐) — 셋 다 모은 것을 버린다. GET 도 같다.
- **도는 게임은 건드리지 않는다**: 그 폴더 (또는 안) 에 PUT · RM, 그 게임의 GAME_RM · SAVE_PUT · SAVE_DEL 은 `GAME_RUNNING`. 업데이트할 때 studio 는 cart.json 을 먼저 지우지 않고 덮어쓰므로 이것으로 충분하다 (studio 확인).
- **설치 중인 게임 감추기**: cart.json 이 없는 폴더는 게임이 아니다 (53 부터). `/games` 아래를 바꾸면 1 초 조용해진 뒤 (PUT 이 열려 있지 않을 때) 게임 스레드에 다시 읽기를 부탁하고, 바뀌었으면 `LIST_CHANGED`. studio 는 cart.json 을 맨 끝에 보낸다 → 다 받은 뒤에 나타난다. GAME_RM 뒤에는 바로 다시 읽는다.
- **cmd 스레드 스택 2 → 3 KB**, 큰 구조체 (게임 칸 · 상태 · FILINFO · 경로) 는 정적 (cmd 스레드만 쓴다). 5절.

## 2. 명령

모두 little endian. 글자 = 0 으로 끝나는 UTF-8 (경로는 `/` 로 시작, `..` 없음, 120 B 아래). 응답 DATA 최대는 DEV_INFO `max_data` (1024 B).

| 번호 | 이름 | 요청 | 응답 |
|---|---|---|---|
| 0x0200 | LS | start u16 · path | start u16 · count u16 · more u8 + 칸 [attr u8 (b0 폴더) · size u32 · fdate u16 · ftime u16 · nlen u8 · name]. more = 1 이면 start + count 로 다시 |
| 0x0201 | CRC | path | size u32 · crc32 u32 (zlib) |
| 0x0202 | PUT_BEGIN | size u32 · crc32 u32 · path | — (최대 4 MB) |
| 0x0203 | PUT_DATA | offset u32 · data | got u32. offset 은 받은 양 이하 (같은 조각 다시 보내기 됨), 앞질러 오면 BAD_ARG + got |
| 0x0204 | PUT_END | — | size u32 · crc u32 · ms u32 (BEGIN 부터). 폴더는 만든다 |
| 0x0205 | PUT_ABORT | — | — |
| 0x0206 | GET_BEGIN | path | size u32 · crc32 u32 (통째로 PSRAM 에 읽어 둔다) |
| 0x0207 | GET_DATA | offset u32 · len u16 | data (끝이면 0 B) |
| 0x0208 | RM | flags u8 (b0 폴더째) · path | — (`/` · `/games` 는 막는다) |
| 0x0209 | MKDIR | path | — (중간 폴더도, 있으면 OK) |
| 0x0210 | GAME_LIST | start u16 | gen u32 · total u16 · start u16 · count u16 + 칸 [where u8 (0 내장 · 1 SD · 2 FLASH — [64](64-flash-ram-games.md)) · flags u8 (b0 저장 있음 · b1 도는 중) · size u32 · save_size u32 · id · title · version · dir (글자마다 len u8 + 글자)]. gen 이 쪽 사이에 바뀌면 처음부터 |
| 0x0211 | GAME_RM | flags u8 (b0 저장 남김) · id | — |
| 0x0212 | GAME_SCAN | — | — (곧 LIST_CHANGED) |
| 0x0218 | SAVE_GET | offset u32 · id | total u32 + 조각 |
| 0x0219 | SAVE_PUT | total u32 · offset u32 · id_len u8 · id · data | got u32. 다 모이면 쓴다 (16 KB 까지) |
| 0x021A | SAVE_DEL | id | — (없어도 OK) |
| 0x0102 | TIME_SET | epoch u32 (UTC) · tz_min i16 | — (시간대는 15 분 단위, −12 ~ +14 시간. 아니면 0x0052 PARAM_RANGE) |

size (GAME_LIST) 는 게임 파일 합: 내장은 펌웨어에 박힌 파일, SD 는 폴더 안 (점 파일 · save.m42 빼고).

### 오류 (ERR 칸)

공용 `err_code.h` 는 0x0055 까지라 이 보드 것은 `cmd_file.h` 의 0x0060 대역에 두었다 (공용 헤더를 바꾸지 않는다).

| 값 | 이름 | |
|---|---|---|
| 0x0060 | NO_SD | |
| 0x0061 | NOT_FOUND | 파일 · 게임 · 저장 |
| 0x0062 | EXISTS | |
| 0x0063 | NO_SPACE | SD 빈 곳 < 크기 + 64 KB |
| 0x0064 | BUILTIN | 내장 게임은 지울 수 없다 (저장만) |
| 0x0065 | GAME_RUNNING | |
| 0x0066 | CRC | PUT_END |
| 0x0067 | IO | FatFs · lfs 실패 |
| 0x0068 | BAD_ARG | 경로 · 길이 · 차례 |
| 0x0069 | NO_MEM | 4 MB 넘음 · PSRAM 모자람 |
| 0x006A | NOT_EMPTY | 폴더째 없이 RM |
| 0x006B | NO_SESSION | BEGIN 없이 (또는 버려졌다) |
| 0x0023 | CMD_NO_CMD | 모르는 0x02xx |

## 3. install (PC 쪽 흐름 — studio 가 따를 것)

1. 보낼 파일을 고른다: 점 파일 · `*.md` · `save.m42` 빼기. **cart.json 은 맨 끝**.
2. 파일마다 CRC (0x0201) → (크기 · crc) 가 같으면 건너뛴다.
3. 다르면 PUT_BEGIN → PUT_DATA (1000 B 조각) → PUT_END.
4. 끝. 1 초 뒤 기기가 목록을 다시 읽고 `LIST_CHANGED`.

## 4. 검증 (2026-12-19, V261219R2)

| 시험 | 결과 |
|---|---|
| `files.py put` 300 KB 무작위 → `get` → cmp | 같음. 0.97 s (303 KB/s), 폴더 `/m42test/a/b` 를 만들었다 |
| `install` studio `games/baram` (파일 105 개, 11.8 MB) | 39.2 s (약 300 KB/s). 끝나고 1 초 뒤 `LIST_CHANGED gen=3 count=11` |
| 같은 install 다시 | 105 개 모두 같음, 0 B 보냄, 3.9 s (CRC 만) |
| `games` | 내장 7 + SD 3 (+ baram), 크기 · 저장 (timer 74 B lfs · jukebox 60 B SD), 10 개 25 ms |
| `save-get` · `save-put` · `save-del` | SD (jukebox) · 내장 (timer, lfs 86 B = 머리 12 + 74) 모두. 지운 뒤 `no save`, 되돌려 같음 |
| `game-rm cube` | BUILTIN |
| jukebox 실행 중 save-put · 그 폴더 put · game-rm · rm -r | 넷 다 GAME_RUNNING, `games` 에 RUN |
| `game-rm --keep-save m42blank` | 폴더에 save.m42 만 남고 목록에서 빠짐 → `rm -r` 로 지움 |
| `abort-test` | ABORT 뒤 PUT_DATA → NO_SESSION, 파일 없음 · 앞지른 조각 → BAD_ARG (got 1000) · crc 틀림 → CRC · 11 초 방치 → NO_SESSION. `dev file` → dropped 2 |
| `time` | RTC `2026-12-19 01:21:04 UTC+9:00` |
| cmd 스레드 스택 | 3072 중 최소 1640 남음 (GAME_LIST · install 뒤) |

SD 에 남긴 것: `/games/baram` (studio 예제 게임, 11.8 MB). 시험 폴더 `/m42test` · `/games/m42blank` 는 지웠다.

## 5. 막혔던 곳

- **GAME_LIST 에서 리셋** — 처음엔 HardFault (CFSR 0x00100000 STKOF, 레지스터가 스택 채움 값 A5A5…), FILINFO 를 정적으로 옮긴 뒤에도 `StackOverflow:cmd`. cmd 스레드 스택 2 KB 위에 게임 칸 (220 B) · 게임 상태 (208 B) · 경로 (128 B) · 폴더 단계마다 DIR · FatFs 안쪽이 쌓였다. FILINFO 는 UTF-8 긴 이름이라 약 290 B.
  → 큰 것은 정적으로 (cmd 스레드만 쓴다), 스택 3 KB. FreeRTOS 힙 (44 KB) 남은 양 3.9 → 2.9 KB — 4 KB 로는 키울 수 없었다.
- 처음 `abort-test` 가 4000 B 를 한 조각으로 보냈다 (최대 1024) → 시험 쪽을 고쳤다.

### RTOS 힙 — 키우지 않고 스택을 줄였다 (V261219R3)

cmd 스택을 3 KB 로 늘리자 FreeRTOS 힙 (44 KB) 이 2.9 KB 남았고, `m42 info` 는 `rtos heap min 0 KB` (한때 1 KB 아래) 였다.

**힙을 52 KB 로 키우는 안을 재 보고 버렸다.** Lua 힙의 SRAM 몫은 부팅 때 남은 SRAM 이라 힙 +8 KB = SRAM 몫 −8 KB (152 → 144). 같은 펌웨어에서 `m42 bench <sram_kb> 2048 scrollN`:

| 구간 | 152 KB 평균 / 최대 | 144 KB 평균 / 최대 | spill (PSRAM 으로 넘친 할당) |
|---|---|---|---|
| scroll5 | 15.08 / 22.45 ms | 16.71 / 24.31 ms | 8550 → 40884 |
| scroll6 | 13.73 / 22.42 ms | 15.07 / 25.56 ms | 7719 → 31540 |
| scroll7 | 12.59 / 21.16 ms | 13.43 / 21.85 ms | 6613 → 30207 |

CUBE 의 자주 쓰는 메모리가 150 KB 언저리에 걸쳐 8 KB 에 7 ~ 11 % 느려진다. 대신 (사용자 제안) **CUBE 벤치 · 파일 명령 · storage test 뒤의 스택 최대 사용량을 보고 남는 것을 줄였다**:

| 스레드 | 전 | 최대 사용 | 후 | 줄인 뒤 최소 여유 |
|---|---|---|---|---|
| Tmr Svc (FreeRTOS 타이머) | 4096 B | 144 B | 1024 B | 880 B |
| usb | 2048 B | 360 B | 1024 B | 688 B |
| cli | 4096 B | ~1.1 KB | 3072 B | 1928 B (storage test 뒤) |
| storage | 2048 B | 504 B | 1536 B | 1032 B |
| cmd · log · vibrator · main · IDLE · m42 | | | 그대로 | cmd 1192 B (install 뒤) · m42 16 KB 중 10.4 KB |

→ RTOS 힙 여유 2.9 → **8.5 KB** (최소 7 KB), SRAM 몫 152 KB 그대로, scroll6 13.53 ms. m42 (Lua) 16 KB 는 게임마다 C 재귀 깊이가 달라 그대로 둔다.

## 6. 확인 필요

- 게임이 SD 에서 소리를 읽는 (stream) 동안 다른 폴더로 install — FatFs 재진입이라 될 것이나 소리 끊김은 재지 않았다.
- SD 를 PUT 중에 뺐을 때 (NO_SD · IO 로 끝나야 한다).
- 4 MB 넘는 파일 (지금은 NO_MEM). 큰 자산이 생기면 PUT 을 SD 에 바로 쓰는 길 (임시 파일 + 이름 바꾸기) 을 더한다.
- baram 을 기기에서 돌려 보기 (11.8 MB 의 소리 파일 — stream).
- studio 쪽 연결 (63).
