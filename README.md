# mono42

MONO42 휴대용 게임기 (RP2350B, 4.2" RLCD 400×300 1비트) 의 기기 쪽 저장소 — 회로도와 펌웨어.
게임을 만들고 기기에 넣는 PC 앱은 [mono42-studio](https://github.com/chcbaram/mono42-studio).

| | |
|---|---|
| MCU | RP2350B (Cortex-M33 ×2, 150 MHz, SRAM 520 KB) |
| 메모리 | 플래시 16 MB · PSRAM 8 MB |
| 화면 | 4.2" 반사형 LCD 400×300 1비트 (ST7305) |
| 입력 | D-pad · A · B · Start · Select, IMU, 터치 |
| 기타 | MAX98357A 소리 · 진동 · RTC · 연료 게이지 · microSD · nRF52840 BLE · USB-C |
| SDK | pico-sdk 2.3.0 (서브모듈) |
| 상태 | 보드 V0.1 — 버튼 · LCD 확인 (2026-12-14). 자세한 것은 [firmware/docs/README.md](firmware/docs/README.md) |

## 구성

```
hardware/           회로도
firmware/
  docs/             단계별 기록 (한국어)
  firm-sdk/         pico-sdk 서브모듈 · flash.py
  examples/         보드 확인용 시험 펌웨어 (버튼 · LCD)
  mono42-boot/      전용 부트로더 (40번대)
  mono42-fw/        펌웨어 (20번대부터)
```

## 클론

```bash
git clone <저장소> mono42 && cd mono42
git submodule update --init
git -C firmware/firm-sdk/pico-sdk submodule update --init lib/tinyusb
```

빌드와 굽기는 [firmware/docs/10-dev-environment.md](firmware/docs/10-dev-environment.md).
