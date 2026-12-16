# fatfs — 출처

ChaN 의 FatFs **R0.15**. `ffconf.h` 만 이 보드에 맞췄고 나머지는 **고치지 않은 원본**이다.

| 파일 | 출처 |
|---|---|
| `ff.c` · `ff.h` · `ffunicode.c` · `diskio.h` · `ffconf.h` · `00history.txt` | pico-sdk 2.3.0 의 `lib/tinyusb/lib/fatfs/source` |

라이선스: FatFs license (BSD 1-clause 계열, `ff.c` 머리 주석).

## ffconf.h 에서 바꾼 것

| 설정 | 원본 → 지금 | 이유 |
|---|---|---|
| `FF_USE_LFN` | 1 → 3 | 긴 파일 이름. 작업 버퍼는 힙 (스레드 여럿이 써도 안전, 스택을 안 먹는다) |
| `FF_LFN_UNICODE` | 0 → 2 | 파일 이름이 UTF-8 |
| `FF_FS_RPATH` | 2 → 0 | 늘 절대 경로를 쓴다 |
| `FF_VOLUMES` | 4 → 1 | SD 하나 |
| `FF_FS_NORTC` | 1 → 0 | 파일 시각을 RTC 에서 |
| `FF_FS_REENTRANT` | 0 → 1 | 스레드 여럿이 쓴다. 잠금은 `hw/driver/fatfs.c` |
| `FF_FS_EXFAT` | 0 그대로 | 특허 문제로 끔. 배포 전에 정한다 (docs/00-context.md) |

`diskio` 함수 · 잠금 · 메모리 · 시각 함수는 `hw/driver/fatfs.c` 에 있다.
