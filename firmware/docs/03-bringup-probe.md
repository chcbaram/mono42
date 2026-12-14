# 03. 첫 확인 — 버튼 · LCD 시험 펌웨어

> 보드가 도착한 날 (2026-12-14), 정식 펌웨어 골격보다 먼저 **버튼 8개와 LCD 가 살아 있는지** 봤다.
> pico-sdk 만 쓰는 짧은 시험 펌웨어 두 개를 `firmware/examples/` 에 만들었다. 공용 코드 (`src/common`) 는 쓰지 않는다.
> 관련: [01-board.md](01-board.md) · [10-dev-environment.md](10-dev-environment.md)

---

## 1. 왜 시험 펌웨어부터

- 정식 CLI 는 USB 컴포짓 CDC × 2 (21단계) 위에 올라가고, 그 전에 공용 헤더 (`cdc.h` · `button.h`) 를 어떻게 들일지 정해야 한다. 그걸 기다리면 버튼 확인이 늦어진다.
- pico-sdk 의 `stdio_usb` (CDC 하나, SDK 내장) 와 `printf` 만으로도 버튼 · LCD 는 충분히 본다.
- 1200 bps 터치로 BOOTSEL 에 들어가는 기능도 `stdio_usb` 에 들어 있어서, 첫 굽기 뒤로는 버튼 없이 다시 굽는다.

| 폴더 | 내용 |
|---|---|
| `examples/board/mono42.h` | 최소 보드 헤더 — `PICO_RP2350A 0`, 16 MB 플래시. 두 시험 펌웨어가 같이 쓴다 |
| `examples/00-button-probe/` | 버튼 8개 · LED |
| `examples/01-lcd-probe/` | ST7305 LCD 초기화 · 시험 무늬 · 버튼으로 조작 |

USB 는 둘 다 `2E8A:0009 Pico` (SDK 기본) 로 뜬다.

## 2. 빌드 · 굽기

```bash
cd firmware/examples/00-button-probe      # 또는 01-lcd-probe
cmake -S . -B build -G Ninja
cmake --build build
python3 ../../firm-sdk/tools/flash.py build/button_probe.uf2   # lcd_probe.uf2
```

- 처음 한 번은 BOOT 를 누른 채 RESET → `RP2350` 드라이브가 뜬 뒤 굽는다.
- baram-term 이 포트를 쥐고 있으면 `baram-ctl release` → 굽기 → `baram-ctl resume`.

## 3. 버튼 — 00-button-probe

- 1 ms 마다 8개를 읽고 10 ms 디바운스. 화면을 **같은 자리에 다시 그린다** (ANSI 커서 이동, 사용자 요청). 눌린 버튼은 반전 글자.
- 표: 핀 · 원시 레벨 · 상태 · 눌린 횟수 · 마지막 누른 시간 · **edges** (누르는 동안 레벨이 정상보다 더 흔들린 횟수 = 채터링).
- 아무 버튼이나 누르면 LED 가 켜진다. 5 초마다 LED 를 잠깐 켜서 살아 있음을 알린다.

### 결과 ✔ (2026-12-14, baram-term 으로 읽음)

| 버튼 | GPIO | 안 누름 | 눌린 횟수 | 마지막 edges |
|---|---|---|---|---|
| UP | 36 | 1 | 57 | 0 |
| DOWN | 37 | 1 | 41 | 0 |
| LEFT | 38 | 1 | 30 | 0 |
| RIGHT | 39 | 1 | 30 | 0 |
| A | 41 | 1 | 169 | 0 |
| B | 42 | 1 | 65 | 0 |
| START | 44 | 1 | 2 | 0 |
| SELECT | 43 | 1 | 1 | 0 |

- 8개 모두 **이름과 GPIO 가 회로도대로**, 안 누름 High · 누름 Low.
- SDK 가 GPIO 48개 (`NUM_BANK0_GPIOS`) 로 본다 → 보드 헤더의 `PICO_RP2350A 0` 이 먹었다.

## 4. LCD — 01-lcd-probe

- 초기화 값: Zephyr `drivers/display/display_st730x.c` 의 순서 + esp32-s3-rlcd (Waveshare 4.2" RLCD, 실제로 뜬 보드) DTS 의 값 (`D6 17 02` · `C1 69…` · `B3/B4` 파형 · `36 48` · `3A 11` · `B9 20` · `B8 29` …).
- ST7305 1비트 형식: 주소 하나 = 가로 12 화소 × 2 줄 = 3 바이트. 바이트 하나 = 가로 4 화소 × 2 줄, `bit7 = (x0, 윗줄)`, `bit6 = (x0, 아랫줄)`, `bit5 = (x1, 윗줄)` …
- 화면 (400×300, 1 = 검정) 을 패널 (300×400) 로 돌려 15 000 B 로 묶어 보낸다.
- 조작: B 다음 화면 (시험 무늬 · 체커 · 검정 · 흰색 · 움직이는 네모), A 반전, D-pad 네모 이동. 시리얼 키 `p i r [ ] s ?`.

### 결과 ✔ (2026-12-14)

| 항목 | 값 |
|---|---|
| 화면 | 뜬다. 버튼으로 무늬 바꾸기 · 네모 옮기기 됨 |
| 방향 | **회전 2번** — 화면 `(x, y)` → 패널 `(y, 399 − x)`. 회전 0번은 좌우가 뒤집혔다 (D-pad 좌우가 반대로 움직임) |
| TE | 약 27 Hz |
| SPI | 요청 10 MHz → 실제 9.375 MHz (150 MHz 에서 나눌 수 있는 값) |
| 보내기 | 15 000 B 에 **15.2 ms** |
| 돌려 묶기 | 화소 하나씩 → **11.5 ~ 12.6 ms**. 시험용이라 느리다. 정식 드라이버는 바이트 단위로 (31단계) |

## 5. 막혔던 지점

- 회전을 시리얼 키와 START 버튼 양쪽에서 바꿀 수 있게 했더니, 확인하는 사이 START 가 눌려 회전이 2 → 3 → 0 으로 돌아가 "아직 반대" 로 보였다. **회전은 기본값 2 로 박고 START 기능은 뺐다.**

## 확인 필요

- 반전 끔 상태에서 바탕이 흰색인지 (= 패널 비트 1 이 검정인지), 네 변 테두리가 다 보이는지.
- SPI 를 20 · 40 MHz 로 올려도 화면이 깨지지 않는지 (시리얼 `s`).
- TE 에 맞춰 보내면 찢김이 없는지 (31단계).
