# firm-sdk — 외부 SDK 영역

이 폴더에는 **외부에서 가져온 SDK 와 라이브러리, 그리고 그것을 다루는 도구**만 둔다.
우리가 쓴 코드는 여기 넣지 않는다. 부트로더 (`../mono42-boot`) 와 펌웨어 (`../mono42-fw`),
시험 펌웨어 (`../examples`) 가 **이 SDK 한 벌을 같이 본다.**

```
firm-sdk/
├── pico-sdk/          git submodule, 2.3.0 고정 (TinyUSB 0.18.0)
├── .picotool/         .gitignore — SDK 가 받아 빌드하는 picotool
├── upstream.json      (50단계) mono42-studio runtime 리비전 고정
├── upstream/          (50단계) .gitignore — fetch_upstream.py 가 받아온다
└── tools/
    └── flash.py       UF2 굽기 (1200 bps 터치 → BOOTSEL → 복사)
```

## pico-sdk

**2.3.0 태그에 고정**되어 있다. 부모 저장소가 커밋 SHA 를 기록하므로 클론하면 같은 버전이 나온다.
qmk-link 에서 검증된 조합이다. 올릴 때는 이유를 `../docs/00-context.md` 에 남긴다.

무선용 서브모듈 (`btstack` · `mbedtls` · `cyw43-driver` · `lwip`) 은 **받지 않는다.**
MONO42 의 BLE 는 별도 칩 (nRF52840) 이라 필요 없다. `lib/tinyusb` 만 받는다.

```bash
git submodule update --init                                       # pico-sdk
git -C firmware/firm-sdk/pico-sdk submodule update --init lib/tinyusb   # tinyusb 만
```

`--recursive` 로 받으면 300 MB 를 넘는다.

`PICO_SDK_PATH` 환경변수를 쓰지 않는다. 각 프로젝트의 CMakeLists 가 이 경로를 직접 지정한다.

## picotool

**따로 설치하지 않아도 된다.** SDK 가 UF2 를 만들 때 필요로 하는데, PATH 에 없으면
`.picotool/` 에 직접 받아 빌드한다 (처음 한 번만).
이 picotool 은 libusb 없이 빌드되어 `picotool load` 는 못 한다. 굽기는 `tools/flash.py` 로 한다.

## flash.py

```bash
python3 firmware/firm-sdk/tools/flash.py <uf2>      # 굽기
python3 firmware/firm-sdk/tools/flash.py --list     # BOOTSEL 볼륨 · 시리얼 포트 보기
```

BOOTSEL 볼륨이 없으면 보드 CDC 포트에 1200 bps 터치를 보내 BOOTSEL 로 보낸 뒤 복사한다.
baram-term 이 포트를 쥐고 있으면 먼저 `baram-ctl release`, 끝나면 `resume`.
