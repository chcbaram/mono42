# 66 기기 모델 · 판 · 부품 알리기 (DEV_HW)

2026-12-19 · V261219R30 · R31 (공장 설정 영역, 7절) · 부트로더 B261219R2

부품이 바뀐 파생 모델이 나올 수 있다 (예: BLE 모듈을 nRF52840 → ESP32 로 바꿔 BLE · WiFi 를 같이). studio 가 기기마다 인터페이스를 맞출 수 있도록, 기기가 자기를 **세 겹**으로 알린다 (사용자 결정, 2026-12-19).

| 겹 | 무엇 | 어디 | studio 가 쓰는 곳 |
|---|---|---|---|
| 1. 모델 · 판 | `model_id` u16 · `hw_rev` u8 · `hw_rev_src` u8 | DEV_INFO 뒤 (174 → 178 B) · DEV_HW 머리 | 줄 펌웨어 고르기, 표시 |
| 2. 기능 | `flags` (u32) | DEV_INFO · PING | **UI 를 켜고 끄는 판단은 여기서만** |
| 3. 부품 | 항목 목록 (기능마다 한 항목) | 새 명령 `DEV_HW` 0x0103 | 부품마다 다른 일 (예: 무선 모듈 업데이트 방식) |

studio 는 모델 이름 · 번호로 분기하지 않는다. 기능이 같으면 부품이 달라도 같은 UI 다. 펌웨어는 부품을 감싸 USB 쪽 명령을 같게 지킨다 — 무선 모듈이 바뀌어도 BLE 명령은 그대로.

## 1. 무엇을 했나

- 보드 헤더 `bsp/board/mono42.h` 에 `MONO42_MODEL_ID 0x0001` · `MONO42_HW_REV 1` (V0.1 기판).
- DEV_INFO 뒤에 `model_id u16 · hw_rev u8 · hw_rev_src u8` (뒤에 더하기만 — proto 는 2 그대로).
- `DEV_HW` 0x0103: 머리 40 B + 항목. 응답 버퍼는 PSRAM (정적 SRAM 을 늘리지 않는다).
- flags b12 `HW_INFO` (DEV_HW 있음) · b13 `BLE` · b14 `WIFI` (자리. 지금은 BLE 도 0 — 35 에서 펌웨어가 다루면 1).
- CLI `dev hw`, `dev info` 에 id · rev. `tools/dev.py hw`, `cmdproto.parse_dev_hw()` (174 B 옛 응답도 읽음).
- 60 문서의 flags 표가 비트 4 ~ 7 을 6 ~ 9 로 잘못 적고 b8 ~ b11 이 빠져 있던 것을 고쳤다.

## 2. DEV_HW 형식

머리 `dev_hw_head_t` (40 B):

| 자리 | 형 | 이름 | |
|---|---|---|---|
| 0 | u8 | ver | 1 |
| 1 | u8 | count | 항목 수 |
| 2 | u16 | model_id | |
| 4 | u8 · u8 | hw_rev · hw_rev_src | 0 빌드 (보드 헤더) · 1 ID 핀 · 2 OTP |
| 6 | char[32] | model | "MONO42" |
| 38 | u16 | rsv | |

항목: `[kind u8][len u8][본문 len B]`, 본문 = `chip u16 · state u8 · rev u8 · attr u32` (8 B) + 칩 이름 (NUL 끝).
**모르는 kind · 늘어난 본문은 len 으로 건너뛴다** — 새 부품 종류가 생겨도 proto 를 올리지 않는다. 이름이 있어서 studio 가 칩 표를 몰라도 보여 줄 수 있다.

| kind | | attr | | state | |
|---|---|---|---|---|---|
| 1 mcu | RP2350B | 클럭 MHz | | 0 none | 이 모델에 없다 |
| 2 display | ST7305 | 폭 \| 높이 << 16 | | 1 ok | 펌웨어가 확인 (응답함) |
| 3 touch | FT3269 | 최대 점 수 | | 2 fail | 있어야 하는데 응답 없음 |
| 4 imu | LSM6DS3TR-C | | | 3 unknown | 기판에 있지만 펌웨어가 아직 안 다룬다 |
| 5 rtc | RV-8803-C7 | | | | |
| 6 fuel | MAX17048 | | | | |
| 7 audio | MAX98357A | 표본 Hz | | | |
| 8 vibrator | ERM 모터 | | | | |
| 9 sd | microSD 4비트 | | | | |
| 10 psram | APS6404L | KB | | | |
| 11 flash | W25Q128JV | KB | | | |
| 12 ble | nRF52840 (지금 unknown) | | | | |
| 13 wifi | (자리) | | | | |

칩 번호 (`dev_chip_t`) 는 kind 와 따로 센다: 1 RP2350B · 2 ST7305 · 3 FT3269 · 4 LSM6DS3TR · 5 RV8803 · 6 MAX17048 · 7 MAX98357A · 8 ERM · 9 SD · 10 APS6404L · 11 W25Q128 · 12 nRF52840 · 13 ESP32 (자리).

### WiFi · 한 칩이 여러 기능 (ESP32)

항목은 **칩마다가 아니라 기능마다** 하나다. ESP32 모델이면 `ble` 항목과 `wifi` 항목에 같은 chip 13 이 온다 — studio 는 같은 칩임을 알고 (모듈 업데이트를 한 번만), UI 는 flags `BLE` · `WIFI` 로 켠다.
studio 와 주고받는 패킷 (`02 FD`) 은 전송과 상관없는 형식이라, 나중에 WiFi 로 studio 와 붙더라도 같은 명령을 TCP 위에 그대로 실을 수 있다 (전송 층만 더한다).

## 3. 새 모델을 만들 때

1. 보드 헤더 (새 파일 또는 같은 헤더의 판 분기) 에 새 `MONO42_MODEL_ID` · 핀.
2. `cmd_dev.c` `devHwMake()` 의 항목을 `_USE_HW_*` 에 맞게. 새 칩이면 `dev_chip_t` 에 번호를 더한다 (studio 와 같이).
3. 새 기능이면 flags 비트를 더한다. 기능이 같으면 studio 는 고칠 것이 없다.

## 4. 막혔던 곳

- 없다. 응답 버퍼 1 KB 를 처음에 정적 SRAM 에 두었다가 PSRAM_BSS 로 옮겼다 (Lua SRAM 몫 규칙).

## 5. 검증

V261219R30, 보드 SER 4FA650B94175F3E0.

- 빌드 경고 0. Lua SRAM 몫 144 KB 그대로, cube 실행 정상.
- CLI `dev hw` · `tools/dev.py hw`: 281 B, 12 항목 — 11 개 ok, ble unknown. display attr 19661200 = 0x012C0190 (400 × 300), audio 16000, psram 8192 KB, flash 16384 KB, mcu 300 MHz.
- `dev info` · `tools/dev.py info`: 178 B, id 0x0001 rev 1 (src 0), flags 0x00001F1E (HW_INFO 켜짐).
- `tools/dev.py nocmd`: 0x01FE · 0x01FF → CMD_NO_CMD (0x0102 는 TIME_SET 이라 시험 번호를 바꿨다).

## 6. 확인 필요

- 옛 펌웨어 (174 B DEV_INFO) 에 새 `dev.py` 를 붙였을 때 model_id 0 으로 읽히는지 — 코드로만 봤다.
- ~~판을 기판에서 읽는 방법~~ → 공장 설정 영역으로 정했다 (7절). ID 핀 · OTP 는 쓰지 않는다 (GPIO 0 ~ 47 이 모두 쓰여 빈 핀도 없다).
- 이미지는 하나라 이미지 model_id 검사는 필요 없다. 부트로더 모드에서도 공장 기록을 읽어 답하게 하는 일은 남았다.
- 무선 모듈 감지 (35): 모듈 펌웨어끼리 같은 UART 규약에 「누구냐」 명령, 공장 기록과 견주기. ESP32 판 기판: IO0 외부 풀업, 감지 전 모듈 핀 high-Z.
- studio 쪽: DEV_HW 읽기 · 기기 정보 창 (studio 세션에 형식 전달).


## 7. 공장 설정 영역 (R31)

이미지는 하나로 둔다 (사용자 결정). 모델 · 판은 **생산 · 처음 굽기 때 도구가 플래시의 공장 설정 영역에 한 번 써 두고**, 펌웨어가 부팅 때 읽는다.
모듈 (nRF52840 / ESP32) 이 비어 있어도 모델을 알 수 있어서 기판 ID 핀 · EEPROM 이 필요 없다. 무선 모듈이 정상이면 나중에 (35) 모듈의 답과 견줘 다르면 알린다.

- 자리: 플래시 맨 끝 `0xFFF000` 4 KB (`MONO42_FLASH_FACTORY_OFS`, 사용자 선택). 앱 · 부트로더 · 자산 · 게임 업데이트, lfs, 설정 초기화가 지우지 않는다. 칩 전체 지우기 (picotool erase) 만 지운다.
- 그 자리를 쓰던 `flash test` 시험 섹터는 비어 있는 업데이트 슬롯 끝 `0x61F000` 으로 옮겼다 (앱 · 부트로더 둘 다 — 옛 부트로더의 flash test 는 0xFFF000 을 지우므로 B261219R2 로 바꿨다). lfs 는 그대로 0xF80000 ~ 0xFFF000 508 KB (크기가 바뀌면 빌드가 멈추게 `_Static_assert`).
- 형식 `factory_t` 112 B (`hw/driver/factory.h`): magic "M42F" · ver 1 · size · model_id · hw_rev · serial[24] · made_epoch · write_cnt · rsv[64] · crc32. 뒤에 더하기만 한다 (size 로 판단).
- 기록이 없거나 깨졌으면 보드 헤더 값 (모델 1 · 판 1), `hw_rev_src` 0 (default). 기록이 있으면 3 (factory).
- DEV_INFO 끝에 `serial[24]` (178 → 202 B).
- `DEV_HW_SET` 0x0104: `[magic u32 "M42F"][model_id u16][hw_rev u8][rsv u8][serial 24][epoch u32]` 36 B. model 0 = 지우기. magic 이 다르거나 짧으면 PARAM_RANGE, 쓰기 실패면 0x000E.
- CLI `factory info | set <model> <rev> [serial] yes | clear yes`, `tools/dev.py hw-set MODEL REV [--serial S]`.

### 검증 (V261219R31 · B261219R2, SER 4FA650B94175F3E0)

- 기록 없을 때: `factory info` none (FFFFFFFF), DEV_INFO id 1 rev 1 (src 0).
- `dev.py hw-set 1 1 --serial TEST-0001` → OK, DEV_INFO · DEV_HW src factory, serial 'TEST-0001'. 잘못된 magic · 짧은 요청 → PARAM_RANGE.
- 리셋 뒤 · 앱 전체 다시 굽기 (`download.py --app --full`) 뒤 · 부트로더 BOOTSEL 굽기 뒤 · 부트로더 `flash test` 뒤 기록 그대로 (crc 695976D7).
- 앱 · 부트로더 `flash test` 는 0x61F000. lfs 508 KB, 빈 양 492 KB 그대로 (설정 · 저장 지워지지 않음). cube 실행 정상.
- 시험 뒤 `factory clear yes` 로 시험 기록을 지웠다 — 보드는 기록 없음 (기본값 모델 1 · 판 1).


## 8. 무선 모듈을 바꿀 때의 원칙 (35 에서 지킨다)

이미지 하나로 nRF52840 판과 ESP32 판 (BLE + WiFi) 을 함께 돌리기 위한 두 원칙 (사용자 결정, 2026-12-19).

1. **모듈과의 규약은 하나다.** nRF52840 · ESP32 의 모듈 펌웨어는 둘 다 우리가 만든다. RP2350 ↔ 모듈 UART 규약을 같게 정해, RP2350 쪽 평소 코드 (BLE 패드 · WiFi 데이터 · 「누구냐」 명령) 는 모듈 종류와 상관없이 하나로 둔다. WiFi · TCP/IP 스택은 ESP32 안에서 돈다 — RP2350 이 lwIP 같은 스택을 돌리면 SRAM 을 100 KB 단위로 써서 Lua 몫과 부딪힌다.
   모델마다 다른 것은 **모듈을 굽는 코드뿐** (nRF = SWD, ESP32 = 롬 부트로더 시리얼 + EN · IO0). 둘 다 이미지에 넣어도 플래시 코드 몇 KB 씩이다.
2. **모델마다 다른 메모리는 감지 뒤에 잡는다.** 모듈별 버퍼 · 상태를 정적 변수로 두지 않는다. 공장 설정 (7절) 과 모듈의 답으로 종류를 안 뒤 malloc · PSRAM 으로 잡고, 모듈 굽기 버퍼는 굽는 동안만 잡았다 푼다. 새 스레드는 RTOS 힙 (여유 약 8.5 KB) 을 먹고, 힙을 키우면 정적 SRAM 이 늘어 Lua 몫이 8 KB 단위로 줄 수 있다 → 지금 있는 cmd 스레드에 얹거나 스택을 작게. 이 둘을 지키면 이미지가 하나여도 RAM 차이는 거의 없고 플래시 코드 크기만 늘어난다 (플래시는 앱 자리 2940 KB 중 약 840 KB 사용).

같이 지킬 것: 감지 전에는 모듈 핀 (SWD 자리 GPIO 12 · 13 등) 을 high-Z 로 둔다 — nRF 용 SWD 클럭이 ESP32 의 IO0 · EN 을 흔들면 리셋 · 다운로드 모드로 빠질 수 있다. ESP32 판 기판은 IO0 에 외부 풀업 (RP2350 핀 리셋 기본 풀다운 여부는 데이터시트 확인 필요). 모듈이 답하면 공장 기록과 견줘 다르면 DEV_HW 상태 · 로그로 알린다.
위 크기 (플래시 몇 KB · 버퍼 몇 KB) 는 추정이다. 35 에서 잰다.
