# 60 장치 프로토콜 — DEV_INFO · PING · 이벤트

2026-12-19 · V261219R49

studio (PC) 가 CDC 1 의 `02 FD` 패킷으로 기기를 알아보고, 붙어 있는 동안 기기 상태가 바뀌면 바로 듣게 했다.
xiao `61-device-protocol.md` 의 패킷을 그대로 쓰고, 명령은 **게임기에 필요한 것만** 골랐다 (사용자 결정 「게임기용 최소판」).
xiao 의 MOD_LIST · PARAM · STREAM 은 필요해지면 더한다.

## 1. 무엇을 했나

| | |
|---|---|
| `DEV_INFO` 0x0100 | 기기가 자기를 알린다: 판 · 런타임 · 게임 수 · SD · lfs · 자산 · 배터리 · 도는 게임 (174 B) |
| `PING` 0x0101 | studio 가 1 초마다 보낸다. **3 초 안에 받았으면 「연결됨」** → 런처 상단 바 studio 아이콘 (사용자 결정, 전에는 CDC 1 DTR) |
| `DEV_EVENT` 0x0130 | 요청 없이 보드 → PC (TYPE EVENT): 게임 시작 · 끝, SD 꽂음 · 뺌, 게임 목록 바뀜 |
| 번호 대역 | 0x01xx 장치 · 0x02xx 파일 (61) · 0x03xx 게임 (62). 모르는 0x01xx 는 `ERR_CMD_NO_CMD` |
| 런처 | 상단 바 「MONO42」 뒤에 **SD 카드 아이콘** (인식됐을 때) · studio 아이콘 (PING 이 살아 있을 때) — 사용자 요청 |
| CLI | `dev info` (DEV_INFO 내용 · 만드는 시간) · `dev host` (PING 횟수 · 마지막 · 보낸 이벤트 수) |
| PC | `tools/cmdproto.py` 에 DEV 상수 · `parse_dev_info` · `parse_event` · EVENT 받기 (`on_event` · `poll`), `tools/dev.py info / ping / listen / nocmd` |

![상단 바 SD · studio 아이콘](images/60-status-icons.png)

### 구조

```
cmd 스레드 (cmd_m.c)
  cmdReceivePacket → cmdDevProcess (0x01xx) ─ 아니면 → cmdBootProcess (0x00xx)
  매 바퀴 cmdDevUpdate: 20 ms 마다 상태를 보고 바뀌었으면 EVENT 를 보낸다
게임 스레드 (m42_game.c) — gameGetStatus(): 시작 · 끝 횟수 · 끝난 까닭 · 오류 글자 (critical section)
런처 — cmdDevIsHostAlive() · storageIsReady() 로 아이콘
```

- **이벤트는 cmd 스레드만 보낸다.** 게임 · storage 모듈이 `cmdSend` 를 부르면 `cmd_t` 보내기 버퍼를 두 스레드가 같이 쓴다. 그래서 모듈은 상태만 내놓고 (시작 · 끝 **횟수**), cmd 스레드가 20 ms 마다 견줘 보낸다. 횟수로 보니 20 ms 안에 시작 · 끝이 같이 일어나도 둘 다 나간다.
- 처음 본 상태는 알리지 않는다. 부팅 직후 SD 가 늦게 붙으면 `SD_IN` · `LIST_CHANGED` 가 한 번씩 나간다 (실제로 바뀐 것이라 맞다).
- 포트가 닫혀 있으면 이벤트는 버려지고 `event_seq` 만 오른다. PC 는 PING 응답의 `event_seq` 로 놓친 것을 알고 `DEV_INFO` 를 다시 받는다.

## 2. 패킷과 번호

패킷은 43 과 같다: `02 FD` · TYPE u8 · CMD u16 · ERR u16 · LEN u16 · DATA · 체크섬 u8 (little endian). TYPE: CMD 0 · RESP 1 · EVENT 2 · LOG 3.
앱이 받는 DATA 최대는 `max_data` (지금 1024 B).

| 대역 | 쓰임 | |
|---|---|---|
| 0x0000 ~ 0x00FF | 부트 · 업데이트 (`boot_cmd.h`, 43) | 그대로 |
| 0x0100 ~ 0x01FF | 장치 공통 | **이번** |
| 0x0200 ~ 0x02FF | 파일 · 게임 관리 | 61 (아래 4절은 예약) |
| 0x0300 ~ 0x03FF | 게임 실행 · 화면 · 입력 | 62 (예약) |
| 0x0400 ~ 0x04FF | 무선 모듈 상태 · 굽기 | [35](35-ble.md) 8절 |

부트로더는 DEV_INFO 를 받지 않는다 (`ERR_CMD_NO_CMD`). 부트로더인지는 43 의 `INFO.mode` 로 안다 (studio 확인).

## 3. 명령

### DEV_INFO 0x0100 — 요청 DATA 없음, 응답 202 B (proto 2. 66 R31 부터, R30 178 B, 그 전 174 B)

| 자리 | 형 | 이름 | |
|---|---|---|---|
| 0 | u16 | proto | 2 (64 에서 flags 를 u32 로 넓히며 올림. 1 = flags u16 · 172 B) |
| 2 | u32 | flags | 아래 표 |
| 6 | u8[8] | uid | 플래시 고유 ID |
| 14 | char[32] | model | "MONO42" |
| 46 | char[32] | version | "V261219R49" |
| 78 | char[16] | runtime_rev | studio 런타임 커밋 ("82b1d2d") |
| 94 | u16 | api | `M42_API_VERSION` |
| 96 | u16 · u16 | screen_w · screen_h | 400 · 300 |
| 100 | u8 | fps | 27 |
| 101 | u8 | battery | % , 0xFF = 모름 |
| 102 | u16 · u16 | game_count · game_builtin | 전체 · 내장 |
| 106 | u32 · u32 | sd_total_kb · sd_free_kb | SD 없으면 0. 빈 양은 5 초 캐시 (SD 를 꽂고 빼면 다시) |
| 114 | char[32] | cur_game | 도는 게임 id, 없으면 "" |
| 146 | u32 | uptime_ms | |
| 150 | u16 | max_data | PC → 보드 DATA 최대 |
| 152 | u16 · u16 | lua_heap_kb · lua_sram_kb | 1024 · 152 |
| 156 | u16 | rsv | |
| 158 | u32 · u32 | lfs_total_kb · lfs_free_kb | 내장 저장 · 설정 자리 |
| 166 | u32 · u32 | asset_ver · asset_crc | 자산 (M42A) 머리, 없으면 0 |
| 174 | u16 | model_id | 66: 제품 번호 (MONO42 = 1). 174 B 응답 (66 전) 이면 0 으로 본다 |
| 176 | u8 · u8 | hw_rev · hw_rev_src | 66: 기판 판 (0 = 모름) · 어디서 읽었나 (0 기본값 (보드 헤더) · 1 ID 핀 · 2 OTP · 3 공장 설정) |
| 178 | char[24] | serial | 66 R31: 공장 설정의 생산 일련번호, 없으면 "" |

구조는 **뒤에 더하기만** 한다. PC 는 아는 길이보다 길면 앞부분만 읽고, 짧으면 없는 필드를 기본값으로 둔다. proto 가 2 가 아니면 옛 펌웨어 — 업데이트를 권한다.

| flags 비트 | 이름 | |
|---|---|---|
| 0 | BOOTLOADER | 부트로더 (앱은 0) |
| 1 | FW_UPDATE | 부트 · 업데이트 명령을 받는다 |
| 2 | FILES | 61 파일 명령 |
| 3 | GAME | 62 게임 명령 |
| 4 | SD_READY | |
| 5 | GAME_RUNNING | |
| 6 | CHARGING | |
| 7 | HOST | PING 을 3 초 안에 받았다 |
| 8 | INPUT | 컨트롤러 입력 (63) |
| 9 | MIRROR | 화면 미러 (62) |
| 10 | FLASH_GAMES | /flash/games · STORE_INFO (64) |
| 11 | RAM_RUN | /ram/games · RUN where=RAM (64) |
| 12 | HW_INFO | DEV_HW · DEV_INFO model_id · hw_rev (66) |
| 13 | BLE | 무선으로 붙을 수 있는 기기다 (모듈이 답하고 기능이 있다). 켜져 있는지는 아니다 ([35](35-ble.md) 14절) |
| 14 | WIFI | WiFi 를 쓸 수 있다 (66 자리, 지금 모델에는 없다) |
| 15 | RF_UPDATE | 무선 모듈 굽기 0x04xx ([35](35-ble.md) 8절) |

**BLE 로 붙으면** (67, [35](35-ble.md) 14절) 같은 패킷을 쓰되 펌웨어 · RESET · DEV_HW_SET · 모듈 굽기는 `0x0079 USB_ONLY`. PC 는 한 번에 하나라 다른 길로 붙은 PC 가 쓰는 중이면 `0x0078 CH_BUSY`.

(2026-12-19, 66: 이 표의 4 ~ 7 이 6 ~ 9 로 잘못 적혀 있던 것을 코드 `cmd_dev.h` 에 맞게 고쳤다.)

### PING 0x0101 — 요청 DATA 없음, 응답 12 B (proto 2)

`flags u32 · uptime_ms u32 · event_seq u32` (flags 는 DEV_INFO 와 같다. proto 1 은 u16 · 10 B). 받으면 3 초 동안 「연결됨」.
studio 는 CDC 1 을 열어 둔 동안 1 초마다 보낸다. 포트를 열기만 하고 PING 이 없으면 (download.py 등) 아이콘은 켜지지 않는다.

### TIME_SET 0x0102 (61 에서 더함)

epoch u32 (UTC) · tz_min i16 → RTC. 형식 · 오류는 [61](61-file-transfer.md) 2절.

### DEV_HW 0x0103 — 요청 DATA 없음, 응답 = 머리 40 B + 부품 항목 (66)

자세한 것은 [66](66-device-identity.md). 머리 `ver u8 · count u8 · model_id u16 · hw_rev u8 · hw_rev_src u8 · model char[32] · rsv u16`,
항목 `[kind u8][len u8][chip u16 · state u8 · rev u8 · attr u32 · 이름 NUL]`. 모르는 kind · 늘어난 본문은 len 으로 건너뛴다.

### DEV_HW_SET 0x0104 — 요청 36 B, 응답 DATA 없음 (66 R31)

`magic u32 (0x4632344D "M42F") · model_id u16 · hw_rev u8 · rsv u8 · serial char[24] · epoch u32` → 플래시 맨 끝 4 KB 공장 설정에 쓴다. model_id 0 = 지우기. magic 이 다르거나 짧으면 PARAM_RANGE, 쓰기 실패 0x000E. 생산 · 처음 굽기 도구용 ([66](66-device-identity.md) 7절).

### DEV_EVENT 0x0130 — TYPE EVENT, DATA = code u8 + 내용

| code | 이름 | 내용 |
|---|---|---|
| 0 | GAME_START | id char[32] |
| 1 | GAME_END | id char[32] · reason u8 (0 나가기 · 1 Lua 오류 · 2 멈춤 `gameStop`) · 오류 글자 (없으면 0 B) |
| 2 | SD_IN | — |
| 3 | SD_OUT | — |
| 4 | LIST_CHANGED | gen u32 · count u16 |
| 5 | GAME_LOG | 62 에서 (런타임 print · 오류) — 예약 |

## 4. 61 · 62 예약 (studio 제안, 2026-12-19)

studio 세션에 「더 필요한 명령」 을 물어 받은 것. 번호 · 형식은 그 단계에서 정하고, 여기는 자리만 잡는다.

- **61 파일 · 게임 관리 (0x02xx)**: LS · FILE_CRC · PUT_BEGIN / PUT_DATA / PUT_END (임시 파일 → 이름 바꾸기) · GET_BEGIN / GET_DATA · RM (폴더째 플래그) · GAME_LIST (폴더마다 id · title · version · 크기 · 저장 있음 · 내장) · SAVE_GET / SAVE_PUT / SAVE_DEL (내장 저장은 lfs — 기기가 `M4SV` 머리를 벗겨 게임 데이터만 준다).
  오류: NO_SD · NOT_FOUND · EXISTS · NO_SPACE · BUILTIN_PROTECTED · GAME_RUNNING · CRC.
- **62 게임 (0x03xx)**: RUN · STOP · SHOT (15 000 B 를 off · len 으로 나눠) · KEY (mask · ms) · EVENT 5 GAME_LOG · STAT (프레임 평균 / 최대 · Lua / 그리기 ms · 힙 · ops, 1 초 EVENT 선택). 나중에 TOUCH · TILT.

## 5. 막혔던 곳

- `cmdproto.py` 의 `request()` 는 LOG · 응답이 아닌 패킷을 그냥 버렸다 → EVENT 를 `on_event` 로 넘기고, 요청 없이 듣는 `poll()` 을 더했다.
- DEV_INFO `model` 에 처음엔 `_DEF_BOARD_NAME` ("MONO42-FW", 펌웨어 이름) 을 넣었다 → 기기 이름 `_DEF_BOARD_MODEL` ("MONO42").
- 게임 상태는 게임 스레드 (코어 1) 가 쓰고 cmd 스레드가 읽는다 → pico `critical_section` 으로 짧게 복사. 문자열이 섞여 깨지지 않게.

## 6. 검증 (2026-12-19, V261219R49)

```
$ python3 tools/dev.py info
port      : /dev/cu.usbmodem1412103, 172 B, 2.6 ms
proto     : 2, flags 0x00000012 (FW_UPDATE SD_READY)
model     : MONO42 V261219R49
runtime   : 82b1d2d, api 1, 400x300 27 fps, lua heap 1024 KB (sram 152)
games     : 10 (builtin 7), running ''
sd        : 30423 / 30510 MB free
lfs       : 492 / 508 KB free
asset     : ver 1 crc 60FC74FA
battery   : 92 %
$ python3 tools/dev.py nocmd
cmd 0x0102: err 0x0023 (CMD_NO_CMD), 0 B
```

- 부팅 5 초에는 `games 7` — SD 목록은 게임 스레드가 놀 때 읽어 조금 뒤 10 이 된다 (`LIST_CHANGED` 가 그때 나간다).
- `dev.py listen` 을 띄우고 CLI 로 `m42 run timer` → `m42 stop`: `GAME_START id='timer'` · `GAME_END id='timer' reason='stop'`. `dev host` → `seq 5 (start 1, end 1, sd in 1, out 0, list 2)`.
- PING 중 `launcher info` → `studio : connected (ping)`, 화면에 아이콘 (위 그림). PING 을 멈추고 4 초 뒤 `studio : -`.
- `dev info` 를 만드는 데 1.3 ms (SD 빈 양 캐시가 맞을 때 31 µs).

## 7. 확인 필요

- SD 를 실제로 뺐다 꽂아 `SD_OUT` · `SD_IN` · SD 아이콘이 꺼졌다 켜지는지 (부팅 때 `SD_IN` 만 봤다).
- `GAME_END reason=exit` (일시정지 메뉴 나가기) · `error` (Lua 오류 + 글자) — 버튼으로.
- studio 쪽 연결 (63): CDC 1 을 열어 두고 1 초 PING, 포트를 못 열면 「studio 가 쥐고 있을 수 있음」 을 PC 도구가 알린다 (`dev.py` 는 그렇게 한다). studio 가 포트를 계속 쥐면 download.py 는 열지 못한다 — studio 가 「Release port」 를 둔다고 했다.
