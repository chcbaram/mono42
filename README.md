# MONO42

<p align="center">
  <img src="firmware/docs/images/mono42.png" width="420" alt="MONO42 게임기 그림 — 노란 몸체에 흑백 화면, 십자키, 버튼 네 개">
</p>

MONO42 는 흑백 화면의 작은 휴대용 게임기입니다. PC 에서 Lua 로 게임을 만들고, USB 로 기기에 넣어 즐기는 것을 목표로 만들고 있습니다.

- **햇빛에서도 잘 보이는 화면** — 백라이트 대신 주변 빛을 반사하는 4.2" LCD, 400×300 흑백입니다
- **직접 만드는 게임** — PC 앱 [mono42-studio](https://github.com/chcbaram/mono42-studio) 에서 만들고 시뮬레이터로 먼저 돌려 봅니다
- **게임에 쓸 여러 기능** — 버튼 8개와 터치, 기울기 센서, 소리, 진동이 있습니다

이 저장소에는 기기 쪽인 **하드웨어(회로도 · PCB)와 펌웨어** 가 있습니다. 지금은 개발 중이며, 화면 · 버튼 · 소리 · microSD 같은 하드웨어 드라이버까지 동작합니다. 게임 실행, USB 로 게임 넣기, BLE 는 아직 만들지 않았습니다.

## 사양

| | |
|---|---|
| MCU | RP2350B (Cortex-M33 ×2, 300 MHz 로 오버클럭, SRAM 520 KB) |
| 메모리 | 플래시 16 MB · PSRAM 8 MB |
| 화면 | 4.2" 반사형 LCD 400×300 1비트 (ST7305) |
| 입력 | D-pad · A · B · Start · Select, IMU, 터치 |
| 기타 | MAX98357A 소리 · 진동 · RTC · 연료 게이지 · microSD · nRF52840 BLE · USB-C |
| SDK | pico-sdk 2.3.0 (서브모듈) |
| 상태 | 보드 V0.1 — BLE 를 뺀 하드웨어 드라이버 동작 (2026-12-16). 진행 상황과 로드맵은 [firmware/docs/README.md](firmware/docs/README.md) |

## 구성

```
hardware/           회로도 · PCB · 생산 파일 (hardware/README.md)
  MONO42/           EasyEDA Pro 프로젝트
  production/       거버 · BOM · 부품 좌표 (JLCPCB)
firmware/
  docs/             단계별 기록 (한국어)
  firm-sdk/         pico-sdk · FreeRTOS 서브모듈, flash.py, upstream.json (studio Lua 런타임 고정)
  examples/         보드 확인용 시험 펌웨어 (버튼 · LCD)
  mono42-boot/      전용 부트로더 (아직 없음, 40번대 단계에서)
  mono42-fw/        펌웨어
```

## 클론

```bash
git clone https://github.com/chcbaram/mono42.git && cd mono42
git submodule update --init
git -C firmware/firm-sdk/pico-sdk submodule update --init lib/tinyusb
git -C firmware/firm-sdk/FreeRTOS-Kernel submodule update --init portable/ThirdParty/Community-Supported-Ports
python3 firmware/firm-sdk/tools/fetch_upstream.py
```

빌드와 굽기는 [firmware/docs/10-dev-environment.md](firmware/docs/10-dev-environment.md).
