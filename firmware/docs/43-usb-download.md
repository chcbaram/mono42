# 43 — USB 다운로드 (부트로더로 앱 · 자산 받기)

> 2026-12-19, 부트로더 B261219R3 · 앱 V261219R44. 첫 보드 (SER 4FA650B94175F3E0). PC 도구 `tools/download.py` 가 CDC 1 의 cmd 패킷으로 부트로더에 앱과 자산 (글꼴) 을 보낸다. 64 KB 블록마다 CRC 를 먼저 견줘 **바뀐 블록만** 지우고 쓴다. 앱이 돌고 있으면 앱에서 먼저 견줘, 바뀐 것이 없으면 리셋도 하지 않는다.
> 굽기 (앱, UF2 BOOTSEL) **14.9 초 → 9.3 초**, 바뀐 것이 없으면 **0.25 초**. 같은 단계에서 RTOS 없는 부트로더의 `delay()` 가 USB · 모듈을 멈추던 것을 고쳤다 (qmk-link 방식, 4절).
> 관련: [42](42-app-jump.md) 앱 점프 · [41](41-boot-skeleton.md) 골격 · [02](02-memory-map.md) 배치 · [21](21-usb-cdc-cli.md) CDC

---

## 1. 쓰는 법

```bash
cd firmware/mono42-fw
cmake --build build                  # mkapp.py 가 build/src/mono42-fw-app.uf2 와 .bin (TAG + 이미지) 을 만든다
python3 tools/download.py            # 앱 + 자산, 바뀐 블록만
python3 tools/download.py --app      # 앱만   (--asset 자산만)
python3 tools/download.py --info     # INFO · VERSION 만
python3 tools/download.py --full     # 견주지 않고 모두 쓴다
python3 tools/download.py --no-jump  # 쓰고 부트로더에 머문다
python3 tools/download.py -v         # 보드의 LOG 패킷도 찍는다
```

VS Code: `usb-download` 태스크 (빌드 → download.py). CDC 1 만 쓰므로 baram-term (CDC 0) 은 포트를 놓지 않아도 된다.
포트는 `CAFE:4D42` (앱) 이나 `CAFE:4D43` (부트로더) 중 번호가 큰 쪽 (`…03` = CDC 1). macOS 는 인터페이스 이름을 주지 않아 번호로 가른다.

## 2. 흐름

```
PC (download.py)                          보드
─ INFO ───────────────────────────────▶   앱 (mode APP) 또는 부트로더 (mode BOOT)
─ FW_CRC [ofs][64 KB][target] × 블록 ─▶   앱에서도 답한다 (읽기만)
   모두 같으면 여기서 끝 (리셋 없음)
─ FW_UPDATE ──────────────────────────▶   앱: 부팅 요청 (scratch) 남기고 리셋 → 부트로더가 머문다 (4D43 로 다시 나타남, 0.7 s)
대상마다 (앱 FW → 자산 ASSET):
─ FW_BEGIN [size][target] ────────────▶   FW 면 TAG 섹터 (4 KB) 를 먼저 지운다 — 도중에 끊기면 부트로더가 머문다
─ FW_ERASE [ofs][64 KB]  (바뀐 블록) ─▶   블록 지우기 ~260 ms
─ FW_WRITE [ofs][4 KB] × 16 ──────────▶   0xFF 뿐인 조각은 보내지 않는다. FW 의 TAG 조각은 맨 마지막
─ FW_END ─────────────────────────────▶   FW: bootCheckApp() (TAG · CRC · 벡터) → [size][crc]. ASSET: [len][crc]
─ FW_JUMP ────────────────────────────▶   리셋 → 부트로더가 TAG 를 보고 점프 → 4D42 로 다시 나타나면 버전 확인
```

- **TAG 를 마지막에 쓴다**: BEGIN 이 TAG 를 지우고, 이미지를 다 쓴 뒤 TAG 를 쓴다. 중간에 끊기면 TAG 가 없어 부트로더에 머물고 다시 받으면 된다. BOOTSEL ROM 도 늘 살아 있다.
- **비교는 BEGIN 앞에서**: BEGIN 이 TAG 섹터를 지우면 블록 0 이 늘 달라 보인다 (처음엔 바뀐 것이 없어도 1 블록을 썼다).
- 자산은 블록마다 견줘 바뀐 블록만 쓴다. 글꼴을 고치지 않으면 0 블록 (0.17 ~ 0.31 s 비교만).
- 앱 코드를 고치면 뒤가 밀려 12 블록이 모두 바뀐다. 블록 비교가 버는 것은 "같은 것을 다시 굽기" 와 자산이다.

## 3. 패킷 명령 (`common/hw/include/boot_cmd.h`)

xiao-stm32c5 판 그대로에 ★ 세 가지를 더했다 (공용 헤더, 사용자 확인 2026-12-18). 패킷은 `02 FD` (21 · xiao 61). 데이터 최대: 부트로더 4100 B (4 KB + offset), 앱 1024 B.

| cmd | 이름 | 데이터 → 응답 | 부트로더 | 앱 |
|---|---|---|---|---|
| 0x00 | INFO | → `boot_info_t` (mode · 주소 · 크기 · 자산 자리 · cmd_ver) | ✔ | ✔ |
| 0x01 | VERSION | → `boot_version_t` (TAG 의 크기 · CRC · 버전) | ✔ | ✔ (CRC 는 다시 세지 않는다) |
| 0x02 | FW_BEGIN | [size:4][target:1] | ✔ FW 면 TAG 지움 | – |
| 0x03 | FW_ERASE | ★ [offset:4][len:4] (없으면 size 전체) | ✔ 4 KB 정렬 | – |
| 0x04 | FW_WRITE | [offset:4][data] | ✔ 256 B 정렬 | – |
| 0x05 | FW_READ | [offset:4][len:4] → data (≤ 512) | ✔ | – |
| 0x06 | FW_END | → [size:4][crc:4] | ✔ | – |
| 0x07 | FW_VERIFY | → img_type (TAG 3) | ✔ | – |
| 0x08 | FW_UPDATE | | ✔ (리셋) | ✔ 부트로더로 |
| 0x09 | FW_JUMP | | ✔ | – |
| 0x0A | ★ FW_CRC | [offset:4][len:4][target:1] → [crc:4] (zlib). target 0 앱 · 1 부트로더 (앱은 V261224R18 부터) · 3 자산 | ✔ | ✔ |
| 0x21 | RESET | | ✔ | ✔ |

target: FW 0 (`0x040000`, TAG 포함 2944 KB) · BOOT 1 (읽기만) · DATA 2 (없음) · ★ ASSET 3 (`0x620000`, 2 MB). 범위를 벗어나면 `ERR_BOOT_WRONG_RANGE`.
앱이 모르는 명령은 `ERR_CMD_NO_CMD` — studio 명령은 60 번대에서 같은 채널에 더한다.

## 4. delay() 가 USB · 모듈을 멈추던 것 (부트로더)

부트로더는 RTOS 가 없어 `delay()` 가 바쁜 대기였다. 그동안 `tud_task()` 도 다른 모듈도 돌지 않았다. `button show` 같은 CLI 반복 명령 (`cliKeepLoop()`) 안에서도 마찬가지 — USB · 화면 · cmd 패킷이 모두 멈췄다. 43 의 `cmd_boot.c` 는 응답을 내보내려고 `waitUsb()` 라는 우회를 따로 두었다.

qmk-link 에서 같은 문제를 푼 방식을 가져왔다 (사용자 확인, 공용 부분 포함):

| 어디 | 바꾼 것 |
|---|---|
| 공용 `cli.h` · `cli.c` (앱 · 부트로더 같게) | `cliLoopIdle()` 선언 + 빈 weak 기본. `cliKeepLoop()` 이 처음에 부른다 |
| 공용 `ap/modules/module.c` (앱 · 부트로더 같게) | `moduleUpdate()` 가 모듈마다 실행 중 표시로 **재진입을 막는다** (qmk-link 이슈 001 B-3 의 `is_busy` 를 모듈마다). init 이 끝나기 전에는 돌지 않는다 |
| 부트로더 `bsp.c` | `delay()` 가 기다리는 동안 `cliLoopIdle()` 을 돌린다 |
| 부트로더 `ap.c` | `cliLoopIdle()` = `moduleUpdate()` 하나. 계속 돌 것은 모두 모듈 update 에 있어 목록이 한 군데다 (qmk-link 가 두 벌 목록에서 하나를 빠뜨렸던 실수) |
| 부트로더 `cmd_boot.c` | `waitUsb()` 를 지우고 `delay()` |

앱은 FreeRTOS 의 `osDelay` 라 weak 기본 (아무것도 안 함) 그대로다.
확인: 부트로더에서 `button show` 를 돌리는 동안 CDC 1 의 INFO 가 0 ~ 1 ms 에 답한다.
막지 못하는 것: 같은 자원 (플래시 등) 을 두 모듈이 번갈아 쓰는 것. 예) CLI `flash` 명령이 기다리는 사이 cmd 가 플래시를 쓰면 섞인다. 지금은 그럴 일이 드물다.
`cdcWrite()` 의 기다림은 `delay()` 가 아니라 `tud_task()` 만 직접 부른다 — 출력 중에 다른 모듈의 출력이 끼지 않게.

## 5. 받기 속도 — CDC 받기 캐시 (앱 · 부트로더 `cdc.c`)

명령별로 재 보니 4 KB 패킷을 받는 데만 21.5 ms (190 KB/s) 였다. `cmd.c` 는 1 바이트씩 `available()` · `read()` 를 부르고, `tud_cdc_n_read(ch, &b, 1)` 은 부를 때마다 OUT 엔드포인트를 다시 걸지 보느라 잠금을 잡는다 (바이트당 ~5 µs).
→ `cdc.c` 에 채널마다 64 B 받기 캐시를 두고 몰아 읽는다. 공용 API · `cmd.c` 는 그대로.
부트로더 CDC 받기 FIFO 도 1 → 8 KB (4 KB 패킷이 통째로 들어가게). 이것만으로는 빨라지지 않았다.

| 측정 (부트로더) | 전 | 캐시 뒤 |
|---|---|---|
| INFO 왕복 | 0.4 ms | 0.4 ms |
| 빈 명령 + 4 KB | 21.5 ms | **9.3 ms** (~440 KB/s) |
| FW_WRITE 4 KB (받기 + 쓰기) | 29.5 ms | **19.3 ms** |
| FW_ERASE 64 KB | 256 ms | 261 ms |

앱 (cmd 스레드, `delay(1)` 로 살핌): 빈 패킷 왕복 1.0 ms, 1 KB 2.7 ms.
USB Full Speed bulk 의 이론 상한은 약 1.2 MB/s (보통 0.9 ~ 1 MB/s). 받기는 그 40 ~ 45 % 다. 그러나 전체에서 받기 몫은 작다 (6절).

## 6. 시간 (앱 718 KB · 자산 1.6 MB)

| | 시간 | |
|---|---|---|
| UF2 (BOOTSEL, 42) | 14.9 s | 앱만, 늘 전체 |
| download.py — 앱 바뀜 (12/12 블록) | **9.3 s** | 앱 비교 0.1 · 부트로더로 0.8 · 쓰기 6.7 (지우기 3.3 · 받기 ~1.6 · 쓰기 ~1.8) · 확인 0.13 · 앱으로 1.4 |
| download.py — 바뀐 것 없음 | **0.25 s** | 앱에서 비교만, 리셋 없음 |
| 자산 (글꼴) 25 블록 다시 쓰기 | 어림 ~12 s | 이번에 고치지 않아 재지 않았다 |

더 줄일 수 있는 곳 (안 했다):
- **보내기 겹치기**: PC 가 응답을 기다리지 않고 다음 4 KB 를 미리 보내면 받기 (~1.6 s) 가 플래시 쓰기 뒤로 숨는다. 받기 FIFO 8 KB 라 하나 앞서 보낼 수 있다.
- **지우기 3.3 s** 는 칩 시간 (W25Q128 64 KB 블록 ~150 ms 표준 + 왕복). 이미지 크기만큼은 피할 수 없다.
- 리셋 두 번 + 다시 연결 ~2.2 s.

지우는 동안 (블록 ~260 ms) 은 XIP 가 멈춰 `tud_task()` 가 돌지 못한다. USB 하드웨어가 NAK 로 버텨 PC 쪽 끊김 · 오류는 없었다 (로드맵의 「지우는 동안 USB 가 멈추지 않는지」 — 멈추지만 문제 없음).

## 7. 그 밖에 바꾼 것

- `tools/mkapp.py` — UF2 와 같은 묶음 (TAG 섹터 + 이미지) 을 `mono42-fw-app.bin` 으로도 낸다.
- `tools/cmdproto.py` — xiao 판 + FW_CRC · TARGET_ASSET · crc32 · 패킷 최대 4200 B.
- 부트로더 `flash.c` 표에 app · asset 자리를 더했다 (`FLASH_TBL_MAX 3`).
- 부트로더 `boot.c` — `bootCheckApp()` · `bootCrc32()` 를 cmd 가 쓰게 밖으로.
- `bsp.h` (앱 · 부트로더) — `pico/bootrom.h` 를 뺐다. SDK 의 `boot_info_t` 가 `boot_cmd.h` 의 것과 이름이 겹친다. `reset.c` 는 직접 포함한다.
- **부트로더 화면에 `?` 가 찍히던 것**: 앱 버전을 그릴지를 부팅 때 판정 (`boot_result`) 으로 정했다. 다운로드 요청으로 머문 뒤 BEGIN 이 TAG 를 지우면 버전 자리가 0xFF 라 `?????` 로 찍혔다 (사용자 발견). 그릴 때마다 TAG magic 을 직접 본다. 받는 동안은 `APP : none`, TAG 를 쓰면 새 버전.

## 8. 막혔던 지점

- `boot_info_t` 이름 충돌 — 위 7절. `bsp.h` 에서 bootrom 을 빼니 `__dmb` 가 없어져 `hardware/sync.h` 를 더했다.
- 앱 `.bin` 이 안 생겼다 — `mkapp.py` 를 고친 뒤 앱이 다시 링크되지 않으면 POST_BUILD 가 돌지 않는다. 앱 코드를 하나 바꾸면 생긴다.
- 시험 스크립트에서 `button show` 를 `q` 로 끝낸 뒤 `boot info` 가 비어 보였다 — `q` 가 다음 입력 줄에 남아 `qboot info` 가 되었다. CLI 방식이 원래 그렇다 (앱도 같다). 버그 아님.

## 9. 검증 (보드)

| 시험 | 결과 |
|---|---|
| 앱 V41 → V42: 앱 실행 중 download.py | FW_UPDATE → 부트로더 0.7 s → 12/12 블록 · 자산 0/25 → CRC 같음 → 앱 V42 (합 11.7 s, 캐시 전) |
| 같은 것 다시 (`--app --no-jump`) | 비교를 BEGIN 앞으로 옮기기 전 1/12 블록 → 옮긴 뒤 0 |
| 부트로더에서 `button show` 중 INFO × 5 | 0 ~ 1 ms 응답 |
| 캐시 뒤 V43 → V44 | 9.3 s, CRC CBCE786A 같음, 앱 V44 |
| 바뀐 것 없음 | 0.25 s, 리셋 없음 |
| 앱 CLI (CDC 0, 캐시를 같이 탄다) | `info flash` · `cmd info` 정상 |
| `download.py --info` (부트로더 · 앱) | 자리 · cmd_ver 1 정상 |

## 확인 필요

- 도중에 USB 를 뽑았을 때: TAG 가 없어 부트로더에 머무는지, 다시 받으면 되는지 (설계상 그렇다, 손으로는 안 해 봤다).
- 자산 전체를 다시 쓰는 시간 (글꼴을 바꿀 때 잰다).
- Windows · Linux 에서 포트 고르기 — 지금은 번호가 큰 쪽 (macOS 기준). 인터페이스 이름 (`MONO42 DATA`) 으로 고르는 길을 더할 것.
- SELECT 를 누른 채 켜기 (42 부터 남음).
- studio 쪽 다운로드 (Device 업데이트 창) — 이 명령 표로 만든다. 표는 studio 에 보냈다.
