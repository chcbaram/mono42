# 02 — 메모리 배치 · 플래시 자산 영역

> 2026-12-18, V261218R37. 첫 보드 (SER 4FA650B94175F3E0). 부트로더 (40 번대) 보다 먼저 플래시 배치를 정하고, 글꼴을 펌웨어에서 떼었다 — 굽기가 43.5 초 걸려 시험이 느렸다 (사용자).

## 1. 플래시 배치 (16 MB, 사용자 결정 A안)

| 오프셋 (XIP 0x1000_0000 부터) | 크기 | 내용 | 쓰는 것 |
|---|---|---|---|
| `0x000000` | **256 KB** | 부트로더 `mono42-boot` (41~) | BOOTSEL UF2 |
| `0x040000` | **2944 KB** | 앱 — TAG + 이미지 (42~). **부트로더가 생기기 전까지 앱은 `0x000000` 에서 시작한다** | 부트로더 · BOOTSEL |
| `0x320000` | 3 MB | 업데이트 받는 슬롯 — 앱이 돌면서 받고 부트로더가 옮긴다 (xiao 46, 나중) | 앱 |
| `0x620000` | 2 MB | **자산** — 지금은 글꼴 4 개 (1.6 MB) | `tools/asset_sync.py` |
| `0x820000` | 약 7.3 MB | 게임 영역 — 플래시 게임 (이어진 64 KB 덩어리, [64](64-flash-ram-games.md)) | 앱 (studio 전송) |
| `0xF80000` | 508 KB | lfs: 설정 nvs (36) · 내장 게임 저장 `save/<id>.m42` (53) | 앱 |
| `0xFFF000` | 4 KB | **공장 설정** — 모델 · 판 · 일련번호 (66). 어떤 업데이트 · 초기화도 지우지 않는다. 전에는 `flash test` 자리 → 슬롯 끝 `0x61F000` 으로 | 생산 도구 (`DEV_HW_SET`) |

2026-12-19 (53): lfs 를 64 → 512 KB 로 (게임 영역 끝에서 뗌, 사용자 결정). 자리가 바뀌어 설정이 한 번 초기화됐다.

SRAM: 맨 끝 256 B (`0x2007FF00` ~) 는 앱 · 부트로더 모두 링커에서 뺀다 (`RAM_LENGTH 0x7FF00`) — 리셋 · 부트로더를 지나도 남는 폴트 기록 자리 (53, [23](23-fault.md)).

상수는 보드 헤더 `bsp/board/mono42.h` 의 `MONO42_FLASH_*` (부트로더에도 같은 복사본).

> 2026-12-18 (같은 날) 부트로더 128 → 256 KB, 앱 `0x020000` → `0x040000` (3 MB → 2944 KB). LCD · BLE 복구 · SD 업데이트 자리 (사용자 결정, [41](41-boot-skeleton.md) 1절). 뒤 자리는 그대로.

B안 (예비 슬롯 없이 게임 영역 11 MB) 도 검토했다. 앱이 도는 채로 받아 두는 안전한 업데이트 자리를 남겼다.

## 2. 자산 영역 형식 "M42A"

| | 크기 | 내용 |
|---|---|---|
| 머리 | 48 B | magic `"M42A"` · fmt 1 · count · size (머리 포함 전체) · crc · ver · tag[24] |
| 표 | count × 32 B | name[24] (NUL 끝) · ofs (영역 처음부터) · len |
| 데이터 | | 항목마다 4 B 정렬, 빈 곳 0 |

- crc = 머리 뒤 (표 + 데이터) 전부의 CRC32 (`zlib.crc32` 와 같다)
- **같은 입력이면 같은 바이트** — 항목은 이름순, 파일 시각 같은 것을 넣지 않는다. studio 도 같은 형식을 만들 수 있다 (studio 제안, 미정)
- 항목 이름 = 파일 이름에서 확장자를 뺀 것 (`galmuri11.m42f` → `galmuri11`)

## 3. 무엇을 바꿨나

| 파일 | |
|---|---|
| `ap/modules/service/asset/asset.{h,c}` | 자산 머리 · 표 검사, `assetFind(name)` 이 XIP 주소를 준다 (복사 없음). 부팅 때 머리만 보고 CRC 는 `asset info` 에서 (155 ms). CLI `asset info` |
| `ui/gfx/gfx.c` · `m42_game.c` | 글꼴을 펌웨어에 박은 심볼 대신 `assetFind` 로. 없으면 글자를 그리지 않는다 (게임 글꼴은 로그 `[E_] m42 font`) |
| `m42_assets.S.in` | 글꼴 4 개를 뺐다 |
| `m42.cmake` | 빌드할 때 `tools/mkasset.py` 가 런타임 글꼴로 `build/asset/asset.{bin,uf2,txt}` 를 만든다 |
| `tools/mkasset.py` | 묶음 만들기. UF2 는 RP2350 absolute 가족 (`0xE48BFF57`) — 파티션과 상관없이 그 주소에 쓴다 |
| `tools/asset_sync.py` | 기기 `asset info` 의 crc 와 `asset.txt` 를 견줘 **다를 때만** 굽는다. baram-term 이 있으면 baram-ctl, 없으면 CDC 0 직접 |

### 기기에서 보기 (V261218R38)

런처 START 메뉴 → 정보 → **FLASH 탭** (SELECT 로 탭 넘기기): 16 MB 를 한 줄 막대로, 자리마다 크기 · 쓴 양 · 메모. A = 자산 CRC 검사.
CLI `info flash` 가 같은 표를 찍는다. SLOT · GAME 은 아직 쓰는 것이 없어 앞 256 B 가 비었는지 (`empty` / `data`) 만 본다.

```
area   offset    size      used        note
BOOT   0x000000   128 KB        -        app here
APP    0x040000  2944 KB   700 KB  23%  @0x000000
SLOT   0x320000  3072 KB        -        empty
ASSET  0x620000  2048 KB  1557 KB  76%  fonts v1
GAME   0x820000  8000 KB        -        empty
NVS    0xFF0000    64 KB     8 KB  12%  lfs 60 KB
(53 전 화면. 지금은 GAME 7680 KB · NVS 0xF80000 512 KB)
```

## 4. 결과

| | 펌웨어 | UF2 | 굽기 |
|---|---|---|---|
| 전 (V261218R36) | 2.29 MB | 4.6 MB | 43.5 초 |
| **후 (V261218R37)** | **0.71 MB** | **1.4 MB** | **14.9 초** |
| 자산 (처음 한 번) | 1.59 MB | 3.2 MB | 약 30 초 |

## 5. 막혔던 지점

- CDC 두 포트의 설명이 둘 다 `MONO42-FW` 라 구분되지 않는다 → 같은 기기의 두 포트 중 이름이 앞선 것 (macOS `…01`) 이 CDC 0. 처음에는 찾지 못해 같은 자산을 또 구웠다
- 굽고 나면 포트가 몇 초 사라진다 → 생길 때까지 10 초 기다린다

## 6. 검증

```
cmake --build build                      # build/asset/asset.txt 에 crc
python3 ../firm-sdk/tools/flash.py build/src/mono42-fw.uf2
python3 tools/asset_sync.py              # asset: build 60FC74FA, device 60FC74FA → same, skip
asset info                               # crc 60FC74FA OK, 항목 4 개
```
런처 · 게임 표지의 글자가 그대로 나온다 (화면 캡처).

## 7. 확인 필요

- [ ] 자산이 없는 기기 (새 보드) 에서 펌웨어만 구우면 글자가 없다 — 런처에 "자산 없음" 안내를 그림으로라도 낼지
- [ ] 펌웨어가 커져 0x620000 을 넘지 않게 링커에 앱 크기 한도 (부트로더 41 · 42 에서 앱 자리를 옮길 때 같이)
- [ ] studio 쪽 업데이트 화면 · 자산 만드는 쪽 (studio 제안, 사용자 결정 대기)
