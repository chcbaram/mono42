# sdio_rp2350 — 출처

RP2350 의 PIO 로 SD 카드와 4비트 SDIO 통신을 하는 코드. **고치지 않은 원본**이다. 설정은 `hw/driver/sd/sdio_rp2350_config.h` 에서만 한다.

| 파일 | 출처 | 판 |
|---|---|---|
| `sdio_rp2350.cpp` · `.h` · `.pio` · `.pio.h` · `LICENSE.md` | [rabbitholecomputing/SDIO_RP2350](https://github.com/rabbitholecomputing/SDIO_RP2350) `src` · `include` | `66fa27c` |

라이선스: MIT (`LICENSE.md`).

## 가져오지 않은 것

- `sdfat_sdcard_rp2350.cpp` — Arduino SdFat 용 카드 클래스. 카드 초기화 · 읽기 · 쓰기는 `hw/driver/sd.c` 에 새로 썼다 (명령 순서는 이 파일을 참고했다).
  원본은 초기화 때 섹터 0 을 읽은 내용 그대로 **다시 쓴다** (쓰기 확인). 우리는 하지 않는다.

## 쓸 때 지킬 것

- `rp2350_sdio_*` 는 **DMA 인터럽트를 받는 코어에서만** 부른다 → `sd.c` 의 `sdLock()` (docs/32-sd.md).
- `sdio_rp2350.pio.h` 는 원본에 들어 있는 pioasm 결과물을 그대로 쓴다.
