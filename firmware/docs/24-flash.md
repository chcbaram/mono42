# 24. 내장 플래시

> 내장 QSPI NOR (W25Q128, 16 MB) 를 지우고 쓰는 드라이버. qmk-link 의 `flash.c` 를 가져와 공용 `flash.h` (xiao 판, 고치지 않음) 에 맞췄다. 지우기 · 쓰기 시간과 그동안 인터럽트가 막히는 시간을 쟀다 (2026-12-15, `V261215R3`).
> 관련: qmk-link `firmware/docs/06-via.md` · xiao `firmware/docs/25-flash.md`

---

## 1. 무엇을 왜

설정 (밝기 · 소리 · 오버클럭 값 (25) 등) 을 전원이 꺼져도 남기려면 내장 플래시에 써야 한다. 게임과 세이브는 SD (32) 에 둔다.

| 파일 | 내용 |
|---|---|
| `hw/driver/flash.c` | qmk-link 판. 지우기 · 쓰기는 모두 `flash_safe_execute()` (CLAUDE.md 규칙) |
| `hw/hw_def.h` | `_USE_HW_FLASH`, 크기 · 섹터 4 KB · 페이지 256 B, user 영역, 시험 섹터, `_USE_CLI_HW_FLASH`, 버전 R3 |
| `hw/hw.c` · `hw.h` | `swtimerInit()` 뒤에 `flashInit()` (`flash test` 가 swtimer 핸들을 하나 받는다) |

### 주소는 플래시 오프셋

`0` = 플래시 맨 앞. XIP 주소 (`0x1000_0000~`) 가 아니다. SDK 의 `flash_range_erase/program` 이 오프셋을 받기 때문이다. **xiao 는 절대 주소였다** — 그쪽 코드를 옮길 때 주소를 그대로 넘기면 안 된다.

### 지킴

| 거부 | 까닭 |
|---|---|
| 요청 구간이 쓸 수 있는 표 (지금 user `0xFF0000` ~ 끝, 64 KB) 에 **완전히** 들어가지 않으면 | 잘못된 주소로 자기 펌웨어를 지우면 다음 부팅부터 CLI 도 없다. qmk-link 가 본 rp2040_fw 는 "겹치기만 하면" 통과시켰다 |
| 지우기 주소 · 길이가 4 KB 단위가 아니면 | 옆 섹터를 지운다 |
| 쓸 원본 (`p_data`) 이 플래시에 있으면 | 쓰는 동안 XIP 가 멈춰 원본을 못 읽는다 |
| 펌웨어 끝이 user 영역에 닿으면 (`flashInit` 이 `__flash_binary_end` 로 본다) | 지우기 · 쓰기를 모두 끈다 (`is_init 0`, 부팅 로그 `E_`) |

- 읽기는 어디든 된다 (XIP 로 그냥 읽는다).
- 캐시는 SDK 가 끝에서 비운다 (BOOTROM `flash_flush_cache`).
- 공용 `flash.h` 의 `flashWrite` 는 `uint8_t *p_data` (const 아님) 그대로 두었다.

### 코어 1

지금은 코어 1 을 쓰지 않는다. `pico_multicore` 를 링크하지 않았으므로 `flash_safe_execute()` 는 **코어 0 의 인터럽트만 막는다.** 코어 1 을 쓰게 되면 (55 · FreeRTOS SMP 26) 코어 1 을 세우는 길이 필요하다 — SMP 면 SDK 가 FreeRTOS 태스크로, 아니면 코어 1 이 `flash_safe_execute_core_init()` 을 불러 둬야 한다 (qmk-link 06).

## 2. CLI

| 명령 | 내용 |
|---|---|
| `flash info` | JEDEC ID · 크기 · 펌웨어 범위 · 쓸 수 있는 영역 · 마지막 오류 |
| `flash allow <addr> <len>` | 검사만 (쓰지 않는다) |
| `flash read <addr> <len>` | 16 B 씩 덤프 |
| `flash erase <addr> <len>` | 4 KB 단위, 시간 |
| `flash write <addr> <data32>` | 4 B (페이지 경계를 걸쳐도 된다) |
| `flash test` | 시험 섹터 `0xFFF000` 지우기 → 4 KB 쓰기 → 검증 → 다시 지우기 → 빈칸 확인. 1 ms 틱 사이 가장 긴 간격으로 인터럽트가 막힌 시간을 본다 |

## 3. 잰 값 (2026-12-15, 보드에서)

| 항목 | 결과 |
|---|---|
| JEDEC ID | `EF 40 18` — Winbond W25Q128 (16 MB), 회로도와 같다 |
| 펌웨어 | `0x000000` ~ `0x00F8DC` (62 KB) |
| 지우기 4 KB | **50.5 ~ 55.8 ms**, 그동안 인터럽트 최대 간격 50 ~ 55 ms (= 내내 막힘) |
| 쓰기 4 KB (16 페이지 한 번에) | **8.96 ms**, 인터럽트 간격 8.9 ms (≈ 457 KB/s) |
| 검증 · 빈칸 | OK (두 번 돌려 같은 값) |
| 페이지 경계 쓰기 | `0xFFF0FE` 에 4 B → `FE` · `FF` · `100` · `101` 에 `11 22 33 44`, 나머지 그대로 |
| 지킴 | `0x000000` · `0x00F000` · `0xFEF000` · `0xFEFFFF 2` · `0xFFFFFF 2` · `0xFFFFFFFF 2` → REFUSE, `0xFF0000 65536` · `0xFFF000 4096` → ALLOW. `flash erase 0 4096` → FAIL (8 us, 지우지 않음) |
| USB | 시험 내내 붙어 있음 (`usb info` mounted 1), 리셋 없음 |

- 지우기 시간은 W25Q128 데이터시트의 섹터 지우기 (보통 45 ms, 최대 400 ms) 와 맞는다.

## 4. 뜻하는 것

- **지우는 50 ms 동안 코어 0 이 완전히 멈춘다.** USB 는 호스트가 다시 시도해 견뎠다. 하지만 게임 중에 지우면 한 프레임 이상 멈추고, 오디오 (33) 는 DMA 가 돌더라도 버퍼를 채우는 인터럽트가 늦어 끊길 수 있다.
  → **설정 저장은 게임 밖 (설정 화면 · 종료 · 일시정지) 에서만** 한다. 바이트마다 쓰지 말고 RAM 에 모았다가 한 번에 (qmk-link 의 지연 플러시).
- 4 KB 를 지우고 쓰는 데 약 60 ms. 설정처럼 작은 것에는 문제없다.
- 부트로더 (40번대) 가 USB 로 펌웨어를 받으며 쓸 때도 섹터마다 50 ms 멈춘다. 64 KB 블록 지우기 (`0xD8`, SDK 가 64 KB 정렬이면 쓴다) 는 블록당 시간이 더 길지만 바이트당으로는 빠르다 — 그때 잰다.

## 5. 막혔던 지점

- 처음에 `flash test` 가 실행할 때마다 swtimer 핸들을 받게 짰다. swtimer 는 핸들을 돌려줄 수 없어 8 개를 다 쓰면 멈춘다 → `flashInit()` 에서 한 번 받아 두도록 바꿨다 (보드에 올리기 전에).

## 6. 검증 방법

1. `flash info` — JEDEC ID, 펌웨어 범위, user 영역.
2. `flash allow` 로 위 표의 경계들.
3. `flash test` 두 번 — 모두 OK, 시간 · 간격.
4. `flash write 0xFFF0FE 0x44332211` → `flash read 0xFFF0F0 32` → `flash erase 0xFFF000 4096` → 다시 읽어 FF.

## 확인 필요

- ~~설정 저장 형식~~ → 36 에서 정했다: littlefs + `nvs`, user 영역 앞 60 KB ([36](36-settings.md)).
- 펌웨어 영역 배치 — 부트로더가 생기면 (40) user 영역을 그대로 맨 끝에 둘지, RP2350 파티션 테이블을 쓸지. **GB 에뮬레이터 (56) 는 ROM 을 SD → 내장 플래시로 복사해 XIP 로 돌린다** (11_game 문서 03) — 수 MB 의 ROM 영역이 필요하다. 지금 쓸 수 있는 곳은 맨 끝 64 KB 뿐이므로 40 에서 같이 정한다.
- 플래시 클럭 (QSPI 분주) — 오버클럭 (25) 때 지우기 · 쓰기 · XIP 읽기 속도를 다시 잰다.
