# 10. 개발 환경

> 빌드 · 굽기에 필요한 것과 클론 직후 할 일. 라이브러리 관리 방식을 왜 이렇게 했는지는 [00-context.md](00-context.md) 「확정된 결정」.

---

## 1. 도구

| | 확인한 판 (macOS, 2026-12-14) |
|---|---|
| 컴파일러 | `arm-none-eabi-gcc` 15.3.1 (Arm GNU Toolchain 15.3.Rel1, Homebrew) |
| 빌드 | cmake · ninja |
| SDK | **pico-sdk 2.3.0** — `firmware/firm-sdk/pico-sdk` 서브모듈 (TinyUSB 0.18.0) |
| picotool | 설치하지 않는다. SDK 가 `firm-sdk/.picotool/` 에 받아 빌드한다 |
| 파이썬 | python3 + `pyserial` (1200 bps 터치 · 포트 찾기) |
| 터미널 | baram-term (CLI · 시험 펌웨어 출력 보기) |

`PICO_SDK_PATH` 환경변수는 쓰지 않는다. 다른 곳의 SDK (`~/hdd/tools/pico/pico-sdk` 2.1.1 — studio pico-bench 용) 는 이 저장소와 상관없다.

## 2. 클론 직후

```bash
git clone <저장소> mono42 && cd mono42
git submodule update --init                                             # pico-sdk
git -C firmware/firm-sdk/pico-sdk submodule update --init lib/tinyusb   # tinyusb 만
git -C firmware/firm-sdk/FreeRTOS-Kernel submodule update --init \
    portable/ThirdParty/Community-Supported-Ports                        # RP2350 포트만 (26)
python3 firmware/firm-sdk/tools/fetch_upstream.py                        # studio Lua 런타임 (50, 고정 리비전)
```

`--recursive` 는 쓰지 않는다 (무선용 서브모듈 · 다른 칩 포트까지 받는다). FreeRTOS-Kernel 은 V11.3.3 태그, 래퍼 `mono42-fw/src/lib/cmsis_rtos2/` 는 원본 복사 (그 폴더 `SOURCES.md`).

## 3. 빌드 · 굽기

시험 펌웨어 (지금):

```bash
cd firmware/examples/01-lcd-probe
cmake -S . -B build -G Ninja
cmake --build build
python3 ../../firm-sdk/tools/flash.py build/lcd_probe.uf2
```

정식 펌웨어:

```bash
cd firmware/mono42-fw
cmake -S . -B build -G Ninja
cmake --build build
python3 ../firm-sdk/tools/flash.py build/src/mono42-fw-app.uf2   # 42~: TAG 를 붙인 앱 (0x040000). mono42-fw.uf2 는 더 만들지 않는다
```

VS Code: `firmware/mono42-fw` 폴더 (또는 `prj/mono42-fw.code-workspace`) 를 열면 `build-build` 가 기본 빌드 태스크 (⇧⌘B), `flash-download` 가 빌드 → 굽기 (baram-term 이 포트를 쥐고 있으면 잠시 놓게 했다가 다시 붙인다). → [20](20-skeleton.md) 4절

## 4. BOOTSEL 들어가는 길

| 길 | 언제 |
|---|---|
| BOOT (SW11) 누른 채 RESET (SW10) | 언제나. 펌웨어가 뻗어도 된다 |
| CDC 포트를 1200 bps 로 열었다 닫기 (`flash.py` 가 자동으로) | 시험 펌웨어 · 21단계 이후 펌웨어가 돌고 있을 때 |
| RESET 두 번 (`pico_bootsel_via_double_reset`) | mono42-fw (확인 필요) |
| CLI `reset boot` · `reset uf2` | mono42-fw |


## 자산 (글꼴) 굽기 — 2026-12-18

글꼴은 펌웨어와 따로 플래시 자산 영역에 있다 ([02](02-memory-map.md)). 새 보드나 글꼴이 바뀌었을 때:

```bash
python3 tools/asset_sync.py        # 기기 crc 와 다를 때만 build/asset/asset.uf2 를 굽는다 (--force 로 늘)
```


## USB 다운로드 (부트로더로) — 2026-12-19

부트로더 (41 ~) 가 있으면 UF2 대신 이것이 빠르다. 앱 · 자산을 바뀐 64 KB 블록만 쓴다 ([43](43-usb-download.md)).

```bash
cd firmware/mono42-fw
python3 tools/download.py            # 앱 + 자산. --app · --asset · --info · --full · --no-jump · -v
```

VS Code `usb-download` (빌드 → 다운로드). CDC 1 만 쓰므로 baram-term 은 그대로 둔다. 부트로더 자체를 바꿀 때는 아래 UF2 로 굽는다.

## 부트로더 빌드 · 굽기 — 2026-12-18

```bash
cd firmware/mono42-boot
cmake -S . -B build -G Ninja && cmake --build build
python3 ../firm-sdk/tools/flash.py build/src/mono42-boot.uf2     # 부트로더 (CAFE:4D43) 도 1200 bps 터치로
```

42 부터 부트로더 (0x000000) 와 앱 (0x040000) 은 자리가 다르다 — 어느 쪽을 구워도 다른 쪽은 그대로다 ([42](42-app-jump.md)). 새 보드는 부트로더 → 앱 → 자산 순서로 한 번씩.
