# littlefs — 출처

전원이 끊겨도 깨지지 않는 NOR 플래시용 파일 시스템. **고치지 않은 원본**이다. 설정은 `hw/driver/fs/lfs_defines.h` 와 `hw/driver/fs.c` 에서만 한다.

| 파일 | 출처 | 판 |
|---|---|---|
| `lfs.c` · `lfs.h` · `lfs_util.c` · `lfs_util.h` · `LICENSE.md` | [littlefs-project/littlefs](https://github.com/littlefs-project/littlefs) | v2.11.0 |

라이선스: BSD-3-Clause (`LICENSE.md`).

★ `firm-sdk/.picotool` 안에도 2.11 이 있지만 `lfs.c` 가 공식 판과 다르다. 거기서 가져오지 않는다.

## 설정 (컴파일 정의)

- `LFS_THREADSAFE` — 스레드 여럿이 쓴다. 잠금은 `fs.c`.
- `LFS_DEFINES=lfs_defines.h` — 파일 버퍼를 FreeRTOS 힙에서, 메시지 (`printf`) 끔.
