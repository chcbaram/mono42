# 42 — 앱 점프 (부트로더 → 앱)

> 2026-12-18, 부트로더 B261218R4 · 앱 V261218R40. 첫 보드 (SER 4FA650B94175F3E0). 앱을 `0x041000` 으로 옮기고 앞 4 KB 에 TAG (크기 · CRC · 버전) 를 붙였다. 부트로더는 `main()` 처음, 아무것도 켜기 전에 TAG · CRC · 벡터 표를 보고 앱으로 점프한다. 앱의 `reset boot`, SELECT 를 누른 채 켜기, 앱이 없거나 깨졌을 때는 부트로더에 머문다. 세 길 (점프 · 요청으로 머묾 · `boot jump` 로 돌아감) 을 보드에서 확인했다.
> 관련: [41](41-boot-skeleton.md) 골격 · [02](02-memory-map.md) 배치

---

## 1. 배치

| 플래시 | 크기 | 내용 |
|---|---|---|
| `0x000000` | 256 KB | 부트로더 (66 KB) |
| `0x040000` | 4 KB | **앱 TAG** — 나머지는 0xFF |
| `0x041000` | ~ 2940 KB | 앱 이미지 (벡터 표가 맨 앞). 링커 `FLASH` = `0x10041000`, 길이 `0x2DF000` (넘으면 링크 실패) |

TAG (`mono42-boot/src/ap/modules/boot/boot.h` `app_tag_t` = `mono42-fw/tools/mkapp.py`):

| | |
|---|---|
| magic | `"M42P"` |
| fmt | 1 |
| addr | 이미지 XIP 주소 `0x10041000` |
| size · crc | 이미지 크기 · CRC32 (zlib) |
| ver[32] | `_DEF_FIRMWATRE_VERSION` (hw_def.h 에서 읽는다) |
| tag_crc | 위 52 B 의 CRC32 |

## 2. 부트로더가 정하는 것 (`bootUp`, main 처음)

| 순서 | 보는 것 | 결과 |
|---|---|---|
| 1 | watchdog scratch — 앱이 남긴 부트 모드 `MODE_BIT_BOOT` (매직 "M4" 일 때만) | 머묾 `request from app` |
| 2 | SELECT 버튼 (GPIO 43, 누르면 Low) | 머묾 `SELECT key` |
| 3 | TAG: magic (0xFFFFFFFF 면 `no app`) · fmt · tag_crc · addr · size 범위 | 머묾 `no app` / `bad tag` |
| 4 | 이미지 CRC | 머묾 `bad crc` |
| 5 | 벡터 표: 스택이 SRAM 안, 리셋 처리기가 이미지 안 · Thumb | 머묾 `bad vector` |
| | 모두 맞음 | **점프** |

- `resetInit()` 을 부르지 않는다 — 앱이 리셋 원인을 그대로 읽어야 한다. 머물 때만 hwInit 의 `resetInit()` 이 모드를 지운다
- 점프: SysTick 끄기 · NVIC 모두 끄고 대기 지우기 (SDK 런타임이 켠 알람 등) → `VTOR` = 앱 → `MSPLIM` 0 → `MSP` = [0] → `bx` [1]. USB · LCD 를 켜기 전이라 정리할 것이 거의 없다. 클럭은 부트로더 SDK 런타임의 150 MHz 그대로 넘기고 앱이 다시 맞춘다
- 머물다 앱으로 갈 때 (`boot jump`) 는 켜 둔 USB · LCD · 타이머를 정리하는 대신 **리셋**한다 (원인 `JUMP` 를 남김). 리셋 뒤 bootUp 이 TAG 를 보고 넘어간다
- RESET 두 번 → BOOTSEL (`pico_bootsel_via_double_reset`) 은 앱에만 둔다. 부트로더에도 두면 부팅마다 200 ms 기다림이 두 번

## 3. 앱 쪽 바꾼 것

| | |
|---|---|
| `bsp/ldscript/pico_flash_region.ld` | `FLASH` 를 `0x10041000` 에서 시작 |
| `src/CMakeLists.txt` | `pico_add_extra_outputs` 대신 dis · hex · bin · map 만. 빌드 뒤 `tools/mkapp.py` → **`build/src/mono42-fw-app.uf2`** (TAG + 이미지, absolute 가족) |
| `hw/driver/reset.c` | `resetToBoot()` = 부트 모드 세우고 리셋 (전에는 BOOTSEL). CLI `reset boot` (우리 부트로더) · `reset uf2` (BOOTSEL) 를 나눴다. 부트로더 복사본도 같이 |
| `.vscode/tasks.json` · `flash.py` 도움말 | `mono42-fw-app.uf2` 로 |
| 정보 화면 FLASH 탭 | 자동으로 BOOT `boot`, APP `@0x041000` |

## 4. 막혔던 지점

- **picotool 이 UF2 를 만들지 못했다** — `ERROR: Memory segment 11000000->11028780 is outside of valid address range`. `.psram_bss` (PSRAM, 파일 크기 0) 구역을, 앱이 플래시 처음에 있을 때는 넘겼는데 `0x10041000` 이면 거부했다 (까닭은 확인 못 함). 굽는 UF2 는 mkapp.py 가 .bin 으로 만들므로 picotool UF2 단계를 뺐다
- `reset boot` 뒤 포트가 4 초 안에 안 보였다 — 몇 초 더 걸려 `MONO42-BOOT` 로 나왔다. 앱 → 리셋 → 부트로더 USB 열거가 macOS 에서 4 ~ 7 초. 시험 스크립트는 포트를 기다리게 한다
- 부트로더 제목: 16×26 × 1 은 작고 × 2 는 컸다 (사용자) → 11×18 × 2 (22×36). `font_16x26` 을 안 쓰게 되어 이미지 72 → 66 KB

## 5. 검증 (보드)

```
cd firmware/mono42-boot && cmake --build build && python3 ../firm-sdk/tools/flash.py build/src/mono42-boot.uf2
cd firmware/mono42-fw   && cmake --build build && python3 ../firm-sdk/tools/flash.py build/src/mono42-fw-app.uf2
```

| 시험 | 결과 |
|---|---|
| 부트로더만 (앱 자리에 옛 이미지 조각) | 머묾 `bad tag`, `app : none` |
| 앱 UF2 굽기 | BOOTROM 이 0 의 부트로더를 띄우고 → 점프 → 앱 (`MONO42-FW`, 4D42). 런처 · 글꼴 그대로 (캡처) |
| 앱 `info flash` | BOOT `boot` · APP `0x040000 … @0x041000` |
| 앱 `reset boot` | 부트로더에 머묾 `request from app`, `app : V261218R40, 0x10041000, 716312 B`, `app crc OK (132 ms at 150 MHz)`, 화면 (캡처) |
| 부트로더 `boot jump` | 앱으로, 앱 `reset info` 에 `JUMP` |
| 앱이 돌 때 부트로더 UF2 굽기 | 1200 bps 터치 → 굽기 → 부트로더 → 앱으로 점프 (앱은 그대로) |

**굽기 시간은 아직 같다** — 앱은 여전히 BOOTSEL 디스크 복사 (14.9 초). 줄이는 것은 43 (CDC 1 로 받아 쓰기).
부팅은 CRC 검사만큼 늦어진다: **132 ms** (716 KB, 150 MHz, 바이트 표 CRC).

## 확인 필요

- [ ] SELECT 를 누른 채 켜면 머무는지 (손으로)
- [ ] 부팅 CRC 132 ms 줄이기 — DMA 스니퍼 CRC32 또는 업데이트 직후에만 전체 검사 (43 에서)
- [ ] 앱에서 `reset boot` 대신 RESET 두 번은 여전히 BOOTSEL — 사용자 쪽 안내는 43 뒤에 정리
- [ ] picotool 이 `.psram_bss` 를 거부한 까닭
