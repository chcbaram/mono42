# tlsf — 출처

Two-Level Segregated Fit 할당기 3.1. **고치지 않은 원본**이다. 설정은 컴파일 정의로만 바꾼다 (`src/CMakeLists.txt`).

| 파일 | 출처 | 판 |
|---|---|---|
| `tlsf.c` · `tlsf.h` | [mattconte/tlsf](https://github.com/mattconte/tlsf) | `0f69696` (2026-12-11, "optional used size") |
| `README.upstream.md` | 같은 저장소의 README.md | |

라이선스: BSD-3-Clause (`tlsf.h` 머리 주석에 전문).

## 쓰는 곳 (30)

- `hw/driver/mem.c` — 공용 `mem.h` 의 PSRAM 범용 힙
- `hw/driver/mpool.c` — 두 단계 풀 (SRAM 먼저 → PSRAM), 50 의 Lua 할당기 (`M42_REALLOC`)

## 설정

- `TLSF_USED_SIZE_SUPPORT=1` — `tlsf_used_size()` (쓴 양) 를 켠다.
- 32 비트 (`TLSF_64BIT` 없음): 정렬 4 B, 블록 최대 1 GB.
- `tlsf_assert` 는 기본 `assert` → 폴트 기록 (23).
