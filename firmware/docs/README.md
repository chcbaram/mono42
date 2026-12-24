# MONO42 펌웨어 문서

MONO42 (RP2350B 휴대용 게임기) 의 기기 쪽 기록. **전용 부트로더 + 펌웨어** 두 프로젝트로 만들고, mono42-studio 와 USB 컴포짓 CDC 두 채널 (CLI · 패킷) 로 붙는다.
이 문서가 **인계 지점**이다. 대화 맥락은 사라져도 여기 "다음 작업" 의 맨 위부터 이어서 한다.

## 현재 상태 (2026-12-24)

| | |
|---|---|
| 보드 | MONO42 V0.1. RP2350B · 플래시 16 MB · PSRAM 8 MB · RLCD 400×300 ([01](01-board.md)) |
| SDK | pico-sdk 2.3.0 서브모듈 (`firmware/firm-sdk`), TinyUSB 0.18.0 ([10](10-dev-environment.md)) |
| 확인됨 | **버튼 8개 · LCD** — 시험 펌웨어 `examples/` ([03](03-bringup-probe.md)). 버튼은 `mono42-fw` 드라이버로도 확인 ([22](22-button.md)) |
| 펌웨어 | `mono42-fw` — 공용 `common/` 은 xiao 판 그대로 ([20](20-skeleton.md)). **USB 컴포짓 CDC × 2** (`CAFE:4D42` 임시): CDC 0 CLI (`help` · `log` · `usb` · `uart` · `reset` · `led`), CDC 1 LOG 패킷 `02 FD` 확인. 1200 bps 터치로 버튼 없이 굽는다 ([21](21-usb-cdc-cli.md)). VS Code 태스크 `build-build` · `flash-download`. **버튼 드라이버** — 1 ms 스캔 · 10 ms 디바운스 · 롱프레스 · 리피트 · 스냅샷 API, CLI `button info/show/event` ([22](22-button.md)). **폴트 기록** — HardFault · panic · assert 를 RAM 에 남기고 리셋, CLI `fault info` ([23](23-fault.md)). **내장 플래시** — 맨 끝 64 KB 만 쓰기, 지우기 4 KB 50 ms (그동안 인터럽트 막힘), CLI `flash` ([24](24-flash.md)). **클럭** — `clock set` 으로 300 MHz 까지 (전압 · 플래시 분주 같이), 300 MHz 에서 CPU 2.0×, 2 분 오류 0. **부팅은 300 MHz** (2026-12-15 결정) ([25](25-clock.md)). **FreeRTOS SMP** — 커널 V11.3.3 + CMSIS-RTOS2, 코어 2개, usb · cli · log 스레드는 `MODULE_DEF` 로 자기 등록, 틱은 클럭과 상관없이 1 ms ([26](26-freertos.md)). **PSRAM 8 MB** — SDK 가 켜고 클럭 따라 타이밍, 범용 힙 `mem` (TLSF) · 두 단계 풀 `mpool` (SRAM → PSRAM), 캐시 놓치면 SRAM 의 10 ~ 14 배 ([30](30-psram.md)). **LCD** — 보드 전용 `st7305` (1비트 fb, 바이트 단위 변환 0.79 ms, SPI DMA, TE 27 Hz 동기), 부팅 로고 애니메이션, 부팅 뒤 정보 화면 (기기 정보 · 버튼 · 터치), 일반 핀 `gpio` ([31](31-lcd.md)). **터치 FT3269 · I2C** — LCD YDP420HT004-V3 의 터치, INT 를 보고 읽어 오류 0, I2C 버스 2개 ([34](34-touch.md)). **RTC · 배터리 · IMU · 진동** — `rtc` · `battery` · `imu` · `pwm` + `vibrator` 스레드, 정보 화면에 시각 · 잔량과 칩별 동작을 보는 CHIP 탭, 배터리로 돌 때 LED 끔 ([34](34-sensors.md)). **microSD · FatFs** — 4비트 50 MHz, 자동 마운트, 전원이 꺼져도 앞의 것이 남는 저장 `storageSave()` ([32](32-sd.md)). **설정 저장** — `nvsSet()` · `nvsGet()`, littlefs, 플래시 끝 60 KB ([36](36-settings.md)). **오디오** — 16 kHz I2S, 2 채널 믹서를 DMA 인터럽트가 섞음, 소리가 있을 때만 앰프 켬, CLI `i2s` ([33](33-audio.md)). **Lua 런타임** — studio 런타임을 리비전 고정으로 받아 코어 1 게임 스레드에서, 예제 게임 2 ~ 4 ms, CUBE 평균 17 ~ 29 ms (방 돌리기 최대 56 ms), CLI `m42` ([50](50-runtime.md)). **게임 플레이** — `m42 run` 으로 기기 화면 · 버튼 (CLI 로 버튼 넣기 · 화면 캡처로 Claude 도 한다), 26.7 fps ([51](51-display-input.md)). **런처** — 부팅하면 게임기 첫 화면: 카드 · 목록 보기 (SELECT), START 메뉴 (설정 · 정보), 기기가 찍은 표지, 게임 중 SELECT+START 일시정지 메뉴, 상단 바 날짜 · 시각 · 볼륨 · 배터리, CLI `key` · `hold` ([52](52-launcher.md)). **호스트 함수** — 게임 소리 (게임 전용 채널, 쌓인 양으로 80 ms 유지, 끊김 0), 진동, 기울기, 터치, RTC 시각, CLI `m42 stat` · `m42 snd` ([54](54-host.md)). **SD 카드 게임** — `/games/<폴더>/cart.json` 이 내장 뒤에 붙고, 저장 `save.m42` 는 SD 게임은 SD · 내장 게임은 플래시 lfs (512 KB 로 늘림), 구역 접기, 찍은 표지를 SD 에 남김, 런처 머리줄 · SD 표 · 보기 거르기 · 긴 이름 줄임, CLI `m42 scan` · `tools/sd_put.py` ([53](53-cart-runner.md)). **장치 프로토콜** — CDC 1 패킷 `DEV_INFO` (174 B, proto 2) · `PING` (3 초 안이면 studio 연결) · `DEV_EVENT` (게임 시작 · 끝, SD, 목록), 상단 바 SD · studio 아이콘, CLI `dev`, `tools/dev.py` ([60](60-device-protocol.md)). **파일 · 게임 명령** — 파일 주고받기 · 게임 관리 · 저장 ([61](61-file-transfer.md)), RUN · STOP · SHOT · KEY · STAT · 로그 · TOUCH · TILT · 컨트롤러 입력 INPUT · GRAB · 화면 미러 MIRROR ([62](62-game-commands.md)). **GB 에뮬레이터** — SD `/roms/gb` 의 .gb · .gbc 를 런처에서, 제 속도 · 소리 · .sav · 멈춤 메뉴 상태 저장 (.st1) ([56](56-gb-emulator.md)). **플래시 게임 설치 · RAM 실행** — `/flash/games` · `/ram/games`, STORE_INFO, RUN where, 런처 게임 관리 상자 (정보 · 지우기) ([64](64-flash-ram-games.md)). **기기 모델 · 판 · 부품** — DEV_INFO 뒤 model_id · hw_rev, DEV_HW 0x0103 부품 목록, flags HW_INFO · BLE · WIFI, CLI `dev hw`, 공장 설정 영역 0xFFF000 (`factory`, `DEV_HW_SET`) ([66](66-device-identity.md)) |

### 다음 작업

> 2026-12-24. **BLE MAC 표시** — 여러 대를 가리려고 모듈이 광고에 MAC 을 싣고, studio 목록 · 기기 설정 창 · 정보 CHIP 탭 (전에는 「no driver yet」) 에 보인다. V261224R32 · N261224R14 ([35](35-ble.md) 13절). 무선 펌웨어 업데이트는 방법만 정하고 멈춰 두었다
> 2026-12-24. **게임 중 설정 창** — 게임 중에도 맨 위를 쓸어내리거나 SELECT+START → 설정 으로 볼륨 · 무선. 열린 동안 게임은 멈춘다 (Lua · GB). V261224R19 ([52](52-launcher.md) 끝)
> 2026-12-24. **studio 의 새 보드 세팅** — Device ▸ New board setup… 이 릴리스의 부트로더 → 앱 · 글꼴 → 공장 설정 → 모듈 → 부품 점검을 차례로 한다. 부트로더만 업데이트도 여기서. 앱은 부트로더 자리의 CRC 읽기 (`FW_CRC` target 1) 를 더했다. V261224R18 ([35](35-ble.md) 4절, [43](43-usb-download.md))
> 2026-12-24. **47 GitHub 릴리스 묶음** — `tools/mkrelease.py` 가 앱 · 글꼴 · 모듈 · 부트로더 + 목록 + 라이선스 고지를 모으고 `--publish` 로 올린다. studio Device update 창의 SOURCE 를 GitHub 로 두면 최신 릴리스를 받아 바뀐 것만 체크한다. 펌웨어는 고친 것 없음 ([47](47-release.md))
> 2026-12-24. **studio 에서 무선 모듈 업데이트** (studio 저장소) — Device update 창의 Wireless 줄. 기기 쪽은 고친 것 없음 ([35](35-ble.md) 4 · 8절)
> 2026-12-24. **studio 가 BLE 로 붙는다** (studio 저장소) — 도구 줄 Scan → `[BLE] MONO42` 를 고르면 USB 와 같은 일 (넣기 · 실행 · 화면 · 미러 · 저장) 을 한다. 업데이트와 CLI 탭은 USB 만. 기기 쪽은 고친 것 없음 ([35](35-ble.md) 14절 끝)
> 2026-12-24. **설정 창** — 런처 맨 위를 쓸어내리면 볼륨 · 음소거 · 무선 켜기 (START → 설정 도 같은 창). 상단 바에서 볼륨을 빼고 무선을 켰을 때 안테나 + 신호 막대. 실제 손가락 확인이 남았다. V261224R17 · N261224R12 ([52](52-launcher.md) 끝)
> 2026-12-24. **67 기기 쪽 — studio 명령을 BLE 로** — CDC 1 과 같은 패킷이 무선으로 오간다. CUBE 88 KB 를 RAM 에 2.7 초, 실행 · 캡처 · 통계 · 미러 (12 fps). 한 번에 한 PC (USB 가 이긴다), 펌웨어 · 공장 설정 · 모듈 굽기는 거절. 도구는 `--port ble`. 등록 · 암호화는 선택 (TODO). V261224R15 · N261224R10 ([35](35-ble.md) 14절)
> 2026-12-24. **35 BLE 속도 재기** — 맥과 기기 → PC 45 · PC → 기기 50 KB/s, 왕복 30 ms, 게임 중에도 같다. 틀리거나 잃은 바이트 0. 4절 판단 (선 없는 Push & Run ◎, 미러 △) 은 그대로. 앱 UART 보내기를 인터럽트로 (33 → 57 ~ 62 KB/s). 도구 `tools/rf_link.py`, CLI `rf link`. 윈도우 · 먼 거리는 아직. V261224R14 · N261224R9 ([35](35-ble.md) 13절)
> 2026-12-24. **35-5 USB 로 무선 모듈 굽기 · 볼륨 스피커 아이콘** — `tools/rf.py flash` 한 번으로 PC → CDC 1 → PSRAM → crc → SWD (224 KB 7.9 초, 다른 페이지만). 명령 0x0400 ~ 0x0405, flags b15 `RF_UPDATE`. 굽는 동안에도 PING · 게임이 돈다, 선이 빠져도 끝까지. 볼륨은 막대 → 스피커 (신호 세기로 보였다). **35-3 Xbox 패드는 보류** — 모듈 코드는 있고 실제 패드 시험 전. V261224R12 · N261224R6 ([35](35-ble.md) 8 · 9절)
> 2026-12-24. **35-1 · 35-2 무선 모듈 바닥** — 모듈 펌웨어 `mono42-rf-nrf52` (N261224R5, NCS v3.1.0) 와 규약 헤더 `rf-proto/rf_cmd.h`, 앱의 rf 스레드 · CLI `rf`. UART 1 Mbps 로 모듈 찾기 · PING · 리셋 · 로그, `dev hw` 의 ble ok. **RP2350 이 SWD 로 모듈을 굽는다** (SD 의 .bin, 48 KB 2.1 초) — 외부 프로브 없이. DC/DC 는 REG1 만 (모듈 회로도 확인). 정적 변수로 Lua 몫이 152 KB 로 준 것을 160 KB 로 되돌림 (여유 1.5 KB). 고침: 두 코어가 UART 인터럽트를 같이 받던 것, 플래시 지우기 (590 ms) 동안 패킷이 사라지던 것. BLE 는 아직. 앱 V261224R11 ([35](35-ble.md) 12절)
> 2026-12-20. **GB 롬을 지우면 `.st1` 도** (사용자 요청) — `.sav` 와 같은 규칙: 게임 지우기 · 저장 지우기 때 같이 지우고, 「저장 남기기」 면 같이 남긴다. 복사한 시험 롬으로 세 경우 확인. V261220R2 ([56](56-gb-emulator.md) 끝)
> 2026-12-20. **GB 상태 저장 · 불러오기** (사용자 요청, 칸 하나 · 통째 저장) — 멈춤 메뉴에 「상태 저장 · 상태 불러오기」, 아래 줄에 저장 시각 · 없음 · 맞지 않음, 불러올 것이 없으면 그 항목을 빗금 · 건너뜀. 롬 옆 `<이름>.st1` = 머리 + 코어 상태 통째 (`struct gb_s` · APU · 구조체 밖 타이밍 변수 3 개, 함수 포인터는 불러올 때 지금 것으로) + 카트 RAM. 다른 롬 · 코어 배치가 바뀐 것은 거절. SML 50 KB 저장 0.1 s · 불러오기 19 ms, Wario Land II 83 KB 0.1 ~ 0.3 s · 29 ms. CLI `m42 gbst save|load|info`. 코어를 고치면 옛 상태는 못 읽음 (이름 붙은 묶음 방식은 확인 필요). V261220R1 ([56](56-gb-emulator.md) 끝)
> 2026-12-19. **런처 — 카드 보기 빼기 · 분류 이동** (사용자 결정) — 목록 보기만. SELECT = 분류 팝업 (게임 수, 고르면 그 분류만), ◀▶ = 목록 안에서 이전 · 다음 분류의 마지막으로 고른 게임 (없으면 첫 게임), 관리 상자는 B 로만, 「전체」 에서 상단 제목 = 커서가 있는 분류, 고른 줄의 ▶ 뺌, START 메뉴 · 설정의 보기 항목 뺌. 팝업은 열 때 목록 커서가 있는 분류에서 시작 (R48). SELECT 팝업을 거르기로 둘지는 사용자 판단 중. V261219R48 ([52](52-launcher.md) 6절)
> 2026-12-19. **GB Super Mario Land 점수판 윗줄 깜빡임 고침** — 게임이 SCX 를 1 번 줄 그리는 도중에 되돌리는데 (실기도 같음), Walnut 은 줄을 mode 3 시작에 통째로 그려 줄 전체가 밀렸다 (원본 Peanut 도 같음, PyBoy 와 비교). 줄을 mode 3 끝에서 그리고, 한 단계가 mode 3 끝을 건너뛰면 줄 끝에서 그린다 (빠진 줄 — DK 시작 화면). PC 하네스 1 번 줄 어긋남 158 → 3 / 2800 프레임 (PyBoy 27), 성능 그대로. 롬 6 개 검사합 정상. 사용자 확인: 깜빡임 없음 · DK 시작 화면 정상. V261219R41 ([56](56-gb-emulator.md) 끝)
> 2026-12-19. **쉴 때 코어 재우기 (idle WFI)** — 전류를 USB 전류계로 재 보니 300 MHz 대기 60 · 게임 65 mA (150 MHz 31 · 36 mA, 사용자 결정: 클럭은 300 MHz 그대로 — 150 은 CUBE 무거운 스테이지에서 느림). FreeRTOS idle 훅에서 `__wfi()`: **대기 42 mA (−30 %) · 게임 56 mA (−14 %)**, 덤으로 쉬던 코어가 XIP 캐시를 덜 써서 cube5 12.39 / 24.84 ms, GB HP2 화면 26.5 fps. V261219R37 ([55](55-performance.md)).
> 2026-12-19. **55 다시 — CUBE 25 ~ 30 % 느려짐 고침** — 두 판 (R48 · 런타임 82b1d2d / R33) 으로 나눠 보니 런타임 탓은 약 3 %, 나머지는 펌웨어가 커지며 XIP 캐시 miss 가 는 것 (벤치에 xipHit% · miss/fr 칸, `m42 xip`). 벤치도 게임처럼 런처가 쉬게 (R35). 시험 명령만 쓰던 SRAM 버퍼 41 KB 를 잴 때만 잡게 하고, 그리기 (`m42_fb` · `m42_spr` · `m42_font`) · `mpool` · FreeRTOS `port` · `portasm` · `list` 를 SRAM 실행으로 (25 KB), 남은 자리는 Lua 몫 144 → 160 KB. cube5 16.4 / 34.1 → **12.7 / 25.8 ms** (55 끝 13.2 / 27.6 보다 빠름), GB Harry Potter 2 화면 21.6 → 24.2 fps. V261219R36 ([55](55-performance.md)). 사용자 확인: CUBE 잘 돈다.
> 2026-12-19. **GB 화면을 TE 인터럽트로 (`st7305Present`)** — Harry Potter 2 가 54 fps 였던 원인: `st7305Write` 가 TE 를 게임 스레드에서 바쁘게 기다려, 한 바퀴가 TE 한 칸을 넘으면 한 칸 (37 ms) 을 통째로 더 잃는 고리. Present 는 묶어 줄만 세우고 TE 인터럽트가 명령 · DMA 를 시작한다 (새 버퍼 없음, 스핀락). HP2 **59.5 fps · late 0**, 다른 GB 게임 59.6 fps · 화면 26.7 fps, Lua · 런처는 Write 그대로. 패널 눈 확인 남음. V261219R33 ([56](56-gb-emulator.md) 끝) 사용자 확인: 패널에서 끊김 없이 잘 나온다.
> 2026-12-19. **GB Donkey Kong 시작 화면 깨짐 고침** — Walnut-CGB 가 P1 의 bit 7 · 6 을 1 로 읽지 않아 (원본 버그, Peanut-GB 는 고쳐져 있음) 게임이 SGB 가 있다고 보고 테두리 전송 화면을 3 초 보였다. `(val & 0x30) \| 0xC0`. GB 성능 다시 잼: DMG 4 개 · Wario Land II 제 속도, **Harry Potter 2 는 53.9 fps (R8 59.3) — 원인 미확인**. V261219R32 ([56](56-gb-emulator.md) 끝)
> 2026-12-19. **66 이어서 — 공장 설정 영역** (사용자 결정: 이미지는 하나, 모델은 공장 설정으로) — 플래시 맨 끝 `0xFFF000` 4 KB 에 모델 · 판 · 일련번호 (`factory_t` 112 B, crc32). 어떤 업데이트 · 초기화도 지우지 않는다. 없으면 보드 헤더 기본값. DEV_INFO 끝 serial (202 B), `DEV_HW_SET` 0x0104 (magic "M42F"), CLI `factory`, `tools/dev.py hw-set`. `flash test` 섹터를 슬롯 끝 0x61F000 으로 (앱 · 부트로더), lfs 508 KB 그대로. 리셋 · 앱 · 부트로더 다시 굽기 뒤에도 기록이 남는 것 확인. V261219R31 · B261219R2 ([66](66-device-identity.md) 7절)
> 2026-12-19. **66 기기 모델 · 판 · 부품** (사용자 결정, 파생 모델 대비 — 예: 무선 모듈 nRF52840 → ESP32 로 BLE · WiFi) — 세 겹: 모델 · 판 (DEV_INFO 뒤 `model_id u16 · hw_rev · hw_rev_src`, 178 B, proto 2 그대로) / 기능 (flags b12 HW_INFO · b13 BLE · b14 WIFI) / 부품 (DEV_HW 0x0103 — 기능마다 한 항목, `[kind][len][chip · state · rev · attr · 이름]`, 모르는 것은 len 으로 건너뜀). studio 는 UI 를 flags 로만 켜고 끔. 60 문서 flags 표 비트 번호 바로잡음. 판을 기판에서 읽는 방법 (ID 핀 / OTP) 은 사용자 고민 중. CLI `dev hw`, `tools/dev.py hw`. V261219R30 ([66](66-device-identity.md))
> 2026-12-19. **64 이어서 — 런처 게임 관리 상자** (사용자 제안) — 카드 보기 B · 목록 보기 ▶ · B 로 오른쪽 상자: 게임 정보 · 저장 지우기 · 게임 지우기 (확인 한 번 더, 처음 커서 「취소」, 저장 남기기 고름). 지우기는 cmd 스레드가 studio GAME_RM 과 같은 길로. 저장 지우기를 칸 단위로 (같은 id 의 다른 칸 저장을 지우던 것). GAME_LIST · GAME_RM 이 목록 다시 읽기를 기다림 (studio 지적). 런타임 3dd761f — molly 「frame too long」 (m42_line 이 먼 선을 점마다) 을 studio 가 고침. Lua 몫 144 KB 그대로. V261219R29 ([64](64-flash-ram-games.md) 7-1절)
> 2026-12-19. **64 플래시 게임 설치 · RAM 실행** (studio 요청) — 61 파일 명령에 `/flash/games/<폴더>/` (플래시 게임 영역 7552 KB, 게임 하나 = 이어진 64 KB 덩어리, 새 자리에 쓰고 머리를 마지막에 · 앞 판은 뒤에 지움 — 확정 중 리셋에도 앞 판이 남음) 와 `/ram/games/<폴더>/` (PSRAM 에 올려 바로 실행, 목록 밖, 저장은 RAM 에만). PUT 은 PSRAM 에 모으고 `cart.json` PUT_END 가 확정, 바뀐 파일만 보내면 된다. STORE_INFO 0x0213 + 크기 식으로 studio 가 넣기 전에 「넣을 수 없다」. RUN · GAME_RM 에 `where` 바이트 (0 내장 · 1 SD · 2 FLASH · 3 RAM), 런처에 「FLASH」 구역 · 배지 · 거르기. cube 설치 1.3 s · 3.5 MB 34.8 s, 실행 속도는 내장과 같다. 고침: SDK flash lockout 태스크가 RTOS 힙을 바닥내던 것 (연속 쓰기에서 MallocFailed 리셋), 같은 id 게임의 「도는 중」 판단. **DEV_INFO · PING flags u32 (proto 2)** — studio 도 맞춤. CLI `m42 store`, `files.py install --to flash|ram`. V261219R27 ([64](64-flash-ram-games.md))
> 2026-12-19. **화면 미러** (studio 요청, 원격 플레이) — MIRROR 0x030A `[mode][max_fps]` · MIRROR_STAT 0x030B, DEV_EVENT 8 MIRROR = 바뀐 줄만 PackBits 로 (`[frame][y][n][flags FULL · END]`). 그리는 쪽은 DMA 로 캐시 없는 PSRAM 에 복사만 (2 µs), 보내기가 밀리면 그 프레임은 그만두고 남은 줄은 다음에. 받은 화면 = SHOT 확인, molly · cube 21 fps. 켜면 게임 프레임이 +2.4 ~ 4 ms (USB 코드가 XIP 캐시를 밀어냄 — SHOT 연속도 같다), 게임 fps 는 그대로. USB 코드 SRAM 실행은 Lua 몫 −16 KB 라 쓰지 않음 (사용자 결정). Lua SRAM 몫 144 KB 유지. V261219R17 ([62](62-game-commands.md) 3-2)
> 2026-12-19. **Studio 컨트롤러 입력** (studio 요청) — INPUT 0x0308 (버튼 · 터치 · 실제 기울기 14 B) · INPUT_EVENT 0x0309 (주기 16 ms 이상 · 바뀔 때만 · GRAB) → DEV_EVENT 7 INPUT. GRAB 이면 기기 버튼이 런처 · 게임에 들어가지 않고 상단 제목 「Studio 컨트롤러」, PING 3 초 · 포트 닫힘이면 풀림. 31 Hz · 63 Hz 확인, 읽기 0.5 ms. CLI `input`, `tools/game.py input · input-watch`. V261219R12 ([62](62-game-commands.md) 3-1)
> 2026-12-19. **56 GB 에뮬레이터** — SD `/roms/gb/` (와 `/roms`) 의 .gb · .gbc 가 런처 목록에 붙고, 같은 게임 스레드가 Walnut-CGB (GBC 지원 빌드) 로 돌린다. 롬은 PSRAM, 코어 상태 · 화면 · 카트 RAM 은 Lua SRAM 몫을 빌린다. 2 배 + 2x2 무늬, 화면 26.6 fps · GB 59.6 fps (Super Mario Land 평균 4.0 ms, Donkey Kong 6.0 ms), 소리 16 kHz 끊김 0, `.sav` 저장 · 일시정지 메뉴 · 표지, 61 · 62 명령 그대로. 일시정지 메뉴가 짧은 누름을 놓치던 것 (Lua 게임도) 을 고쳤다. V261219R7. 이어서 런처 목록을 「내장」「SD 카드」「게임보이」 구역으로 나누고 거르면 상단에 구역 이름, GBC (Wario Land II · Harry Potter 2, 4 MB) 제 속도 확인. V261219R8. GBC 밝기를 5 단계 · 밝은 쪽 경계 (200/150/100/50) 로, 거르면 상단 제목은 구역 이름만. V261219R9 ([56](56-gb-emulator.md))
> 2026-12-19. **TOUCH · TILT 넣기** — CDC 1 `0x0306` TOUCH · `0x0307` TILT: 정한 시간 (또는 풀 때까지) 실제 터치 · IMU 대신 넣은 값을 게임에 준다. 새 게임 시작 때 풀린다. CLI `m42 touch` · `m42 tilt`, `tools/game.py touch` · `tilt`. tiltball 공이 굴러가고 bugtap 터치 횟수가 맞는 것을 확인. V261219R6 ([62](62-game-commands.md))
> 2026-12-19. **62 게임 명령** — CDC 1 패킷 0x03xx: RUN · STOP · SHOT (지금 화면을 m42_fb 형식 15000 B 로, 52 ms — CLI 캡처의 10 배) · KEY (누르기 · 누르고 있기 · 떼기) · STAT (68 B) · STAT_EVENT (주기 통계 이벤트 6), 게임의 print · log · 오류를 DEV_EVENT 5 GAME_LOG 로 (PING 이 있을 때만). 이벤트 순서 GAME_START → 로그 → GAME_END. KEY 로 60 에서 남긴 GAME_END reason exit · error 확인. PC 도구는 CDC 1 을 독점으로 연다 (studio 와 겹쳐 응답이 사라졌다). `tools/game.py`. V261219R5 ([62](62-game-commands.md)).
> 2026-12-19. **RTOS 힙 여유** — 힙을 52 KB 로 키우는 안은 재 보고 버렸다 (Lua SRAM 몫 −8 KB → CUBE 7 ~ 11 % 느림). 대신 남는 스택을 줄였다 (타이머 4 → 1 KB, usb 2 → 1, cli 4 → 3, storage 2 → 1.5): 힙 여유 2.9 → 8.5 KB, CUBE 그대로. V261219R3 ([61](61-file-transfer.md) 5절).
> 2026-12-19. **61 파일 주고받기** — CDC 1 패킷 0x02xx: SD 파일 LS · CRC · PUT (PSRAM 에 모았다가 crc 가 맞으면 원자적 저장) · GET · RM · MKDIR, 게임 GAME_LIST · GAME_RM (내장 막음, 저장 남기기) · GAME_SCAN, 저장 SAVE_GET / PUT / DEL (내장 lfs · SD), 장치 TIME_SET 0x0102. 도는 게임은 GAME_RUNNING, ABORT · 10 초 · 포트 닫힘이면 버림, /games 를 바꾸면 1 초 뒤 다시 읽기 → LIST_CHANGED. `tools/files.py install` 11.8 MB 39 s (~300 KB/s, sd_put 의 15 배), 같으면 CRC 만 3.9 s. 고침: cmd 스레드 스택 넘침 → 3 KB · 큰 구조체 정적. V261219R2 ([61](61-file-transfer.md)).
> 2026-12-19. **버전 번호 규칙** — 날짜가 바뀌면 R 은 1 부터 (사용자 규칙, CLAUDE.md). 오늘 것부터 맞춰 앱 V261219R49 → **V261219R1**, 부트로더 B261219R8 → **B261219R1** (소스). 앞 문서의 R 번호는 그때 그대로 둔다.
> 2026-12-19. **60 장치 프로토콜** — CDC 1 `02 FD` 패킷에 장치 공통 0x01xx: `DEV_INFO` (판 · 런타임 · 게임 수 · SD · lfs · 자산 · 배터리 · 도는 게임, 172 B) · `PING` (studio 1 초마다, 3 초 안이면 연결 → 런처 아이콘, 전에는 DTR) · `DEV_EVENT` (GAME_START / END · SD_IN / OUT · LIST_CHANGED). 이벤트는 cmd 스레드가 상태 횟수를 견줘 보낸다. 번호 대역 0x02xx 파일 (61) · 0x03xx 게임 (62) 과 studio 가 제안한 명령 · 오류를 예약. 런처 상단 바에 **SD 카드 아이콘**. `tools/dev.py`. V261219R49 ([60](60-device-protocol.md)).
> 2026-12-19. **53 이어서** — 내장 게임 저장을 플래시 lfs `save/<id>.m42` 로 (RAM 에 모았다가 일시정지 · 끝 · 10 초 조용할 때만 써서 게임이 멈칫하지 않게, 실측 63 ms). lfs 64 → 512 KB (게임 영역 끝에서, 설정 한 번 초기화). 목록 보기 「내장」「SD 카드」 머리줄에서 A = 구역 접기 / 펴기. **폴트 기록이 부트로더를 지나면 사라지던 것** — 두 프로젝트가 SRAM 맨 끝 256 B 를 링커에서 빼고 기록을 `0x2007FF00` 에 둔다. V261219R48 · B261219R8 ([53](53-cart-runner.md) 6 ~ 8절).
> 2026-12-19. **53 카트 실행기** — SD `/games/<폴더>/` 게임이 내장 뒤에 붙어 런처에서 돈다. reader · writer · stream 이 SD 를 보고, 저장은 내장 게임도 SD `/games/<id>/save.m42`. 표지는 카트 표지 → SD 에 찍어 둔 `.cover.pbm` (게임이 바뀌면 다시) → 찍기. 런처: 「내장」「SD 카드」 머리줄, 이름 옆 SD 표, START 메뉴 보기 (전체 / 내장 / SD), `..` 줄임, **상단 바 studio 연결 아이콘** (CDC 1 DTR). 시험용 `storage recv` · `tools/sd_put.py`. **고침: SD 에 폴더를 만들면 리셋** — FatFs 버퍼가 RTOS 힙이라 실패마다 MallocFailed 리셋 (55 부터) → PSRAM 힙. V261219R47 ([53](53-cart-runner.md)).
> 2026-12-19. **내장 게임 목록을 studio 가 정한다** — studio `cart.json` 의 `builtin` 을 `tools/builtin-games.py` (studio) → `tools/mkgames.py` 로 빌드 때 `m42_games.S` · `.inc` 를 만든다. 손으로 적던 목록을 지웠다. 게임 파일을 고치면 다시 어셈블된다. upstream studio `82b1d2d`. V261219R46 ([50](50-runtime.md) 「내장 게임 목록」).
> 2026-12-19. **46 부트로더 진행 표시** — 다운로드 중 LCD 에 대상 · % · 막대 · 64 KB 블록 지도 (같음 / 지움 / 쓰는 중 / 다 씀) · 보낸 양 · 시간 · 실패 원인. 상태는 cmd, 그리기는 boot 모듈 (100 ms · 바뀔 때만). 부트로더 TE 동기 끔 (바쁜 대기 ~37 ms). CLI `boot prog [demo [fail|asset]]`. B261219R7 · V261219R45 ([46](46-boot-progress.md)).
> 2026-12-19. **43 USB 다운로드** — `tools/download.py` 가 CDC 1 cmd 패킷으로 부트로더에 앱 · 자산을 보낸다. 64 KB 블록 CRC 를 먼저 견줘 바뀐 블록만, 앱이 돌면 앱에서 견줘 같으면 리셋 없이 끝. 앱 굽기 14.9 → 9.3 초, 바뀐 것 없으면 0.25 초. CDC 받기 캐시 (4 KB 받기 21.5 → 9.3 ms). 부트로더 `delay()` · `cliKeepLoop()` 이 `cliLoopIdle()` → `moduleUpdate()` (모듈마다 재진입 막기) 를 돌려 기다리는 동안에도 USB · 화면 · cmd 가 돈다 (qmk-link 방식). VS Code `usb-download`. B261219R3 · V261219R44 ([43](43-usb-download.md)).
> 2026-12-18. **42 앱 점프** — 앱 `0x041000` + TAG (`mono42-fw-app.uf2`), 부트로더가 TAG · CRC (132 ms) 를 보고 점프, `reset boot` · SELECT · 앱 없음이면 머문다 ([42](42-app-jump.md)). **41 부트로더 골격** — `mono42-boot` (RTOS 없이 한 루프, CDC × 2 · CLI · LCD · 버튼), 70 KB / 256 KB. 부트로더 자리를 256 KB 로 늘리고 앱을 `0x040000` 으로 정했다 ([41](41-boot-skeleton.md)). 정보 화면 FLASH 탭 (자리마다 쓴 양). 그 전에 글꼴을 플래시 자산 영역으로 떼어 펌웨어 0.71 MB, 굽기 43.5 → 14.9 초 ([02](02-memory-map.md)). 그 전에 55 성능을 마쳤다 — CUBE 스크롤 32.3 / 47.7 → 12.2 / 20.2 ms, 방 돌리기 최대 56 → 27.6 ms. 뜨거운 코드 SRAM 실행이 가장 컸다 ([55](55-performance.md)). V261218R34, 런타임 `dbebbc2`. 앞서 54 호스트 함수를 마쳤다 — 게임 소리 · 진동 · 기울기 · 터치 · 시각이 모두 이어졌다. 첫 보드 (SER 4FA650B94175F3E0) 에 V261218R29. 런타임 mono42-studio `3cc37c8` (짧은 진동 고침, blocks A/B 바꿈, CUBE HUD · 진동 · 표지 `cover.pbm`). 다음은 실제 게임을 하면서 최적화 (사용자 결정). 추천 순서 55 → 53 (53 은 studio 와 파일을 주고받는 60 번대와 묶으면 손이 덜 간다).

1. **63 studio 쪽 연결** — studio f7237c0 (2026-12-19): 기기 연결 (PING · TIME_SET · DEV_EVENT), Device games 창, 도구 줄 Run · Stop · Push · Shot, GAME_LOG → CONSOLE. 실기기에서 Run · Shot · Stop 확인 (R6). STAT · KEY · TOUCH · TILT 는 studio 가 아직 안 씀. 펌웨어 쪽은 studio 가 부탁하는 것을 받는다
2. **다른 에뮬레이터 · 이식 후보 정하기** (Pokémon mini · Supervision · NES · SMS/GG · DOOM · 페르시아의 왕자 — 라이선스 (GPL) 를 사용자가 정한다). 56 남은 것: GBC 표지, SELECT+START 를 쓰는 게임 ([56](56-gb-emulator.md) 끝)
3. **확인 남은 것 (60 · 61 · 62)** — SD 를 뺐다 꽂아 `SD_OUT` · `SD_IN` · SD 아이콘 ([60](60-device-protocol.md) 끝). 62: 로그가 많은 게임, SHOT 이 프레임을 늦추는지 ([62](62-game-commands.md) 끝). 61: stream 중 install, PUT 중 SD 빼기, baram 기기에서 돌리기 ([61](61-file-transfer.md) 끝)
4. **확인 남은 것 (손으로)** — 53: SD 꽂고 빼기 · 게임 중 SD 빼기 · 보기 거르기 · 구역 접기, RESET 버튼 뒤 폴트 기록 ([53](53-cart-runner.md) 끝). 46: 실패 화면에서 버튼으로 돌아가기 ([46](46-boot-progress.md) 끝). — 54: z 축 부호 · 소리 · 터치 게임 ([54](54-host.md) 끝). 52: 기기 버튼으로 런처 되풀이 · 일시정지 ([52](52-launcher.md) 끝). 34: 세기 32 와 배터리가 줄었을 때의 진동, USB 뺐을 때 LED, 배터리로 켜 두었을 때 잔량, 배터리 없음 표시 ([34](34-sensors.md) 끝)
5. **기기 간 통신 (68) · CUBE 2인용** — 설계 초안을 썼다 ([68](68-device-link.md)). **68-0**: 입력 늦추기 시험 명령 · 화면 박자 재기는 됐다 (두 보드 2.2 % 차이, V261224R21). 사용자 판단 「할 만하다」. **68-1**: 모듈끼리 붙었다 — 왕복 99 % 23 ms, 10 분 잃음 0 → 1 프레임만 늦춘다 (V261224R22 · N261224R13). **68-2**: 방 화면 (만들기 · 들어가기 · 거절 · 판 확인) 이 버튼으로 된다 (V261224R23, CUBE 멈춤 메뉴를 고친 studio 판은 R25, [68](68-device-link.md) 13절). **68-3**: 런타임 `net` 과 시뮬레이터 두 개가 studio 에 됐다 — 무작위 입력 10 만 프레임 어긋남 0 (studio `docs/15-net.md`, [68](68-device-link.md) 14절). **68-4**: 기기의 게임에 붙었다 — CUBE 무작위 버튼 10 분 15,764 프레임 어긋남 0, 26.1 fps, 1인용 속도 그대로 (V261224R27, [68](68-device-link.md) 15절). **69 CUBE 둘이 하기**: 됐다 — 메뉴의 「둘이 하기」, 방은 각자 돌린다, 둘이어야 풀리는 스테이지 3 개 (V261224R30, [69](69-cube-duo.md)). 사용자가 해 보고 괜찮다고 했다. 릴리스 V261224R30. 설정 창은 손가락으로도 확인됐다 ([52](52-launcher.md) 끝). **35-3 Xbox 패드는 보류 (TODO)** — 남은 일은 [35](35-ble.md) 9절. 정적 SRAM 여유 1.4 KB · RTOS 힙 (2인용 중 여유가 4 KB 까지 내려갔다) 을 지킨다. 33 의 남은 확인 (높은 음량 · 다른 표본율) 은 [33](33-audio.md) 끝
6. BLE_RST 극성은 회로도로 확인했다 (Low = 리셋, 10 kΩ 풀업, 2026-12-24 실기 확인). 23 확인 필요 — RESET 버튼 한 번 뒤 `reset info` · `fault info` ([23](23-fault.md) 끝)
7. VID:PID 정하기 ([00](00-context.md) 열린 질문)
8. **TODO — Lua 게임도 TE 인터럽트로 화면 보내기 (`st7305Present`)** (2026-12-19 사용자: TODO 로). 전류를 재 보니 바쁜 기다림과 계산의 차이가 작아 (대기 60 · 게임 65 mA) 전력 이득은 작다 — 남는 이득은 튀는 프레임 흡수 · 전송 시점. 1 단계: Present + 앞 프레임이 TE 에 나갈 때까지 잠들어 기다림 (박자 · 입력 지연 그대로, 코어 1 바쁜 기다림 없앰 → 전력, 전송 시점 정확). 2 단계: 앞 프레임이 무거웠을 때만 다음 프레임을 앞당겨 튀는 프레임 흡수. 자세한 것은 [55](55-performance.md) 「TODO — Lua 화면도 TE 인터럽트로」

TODO (보류, 2026-12-19 사용자 결정 — 차례에 넣지 않는다):
- 압축해서 보내기 (2026-12-24 사용자: TODO 로) — 무선으로도 보통 게임은 2 ~ 3 초라 이득이 1 ~ 2 초이고, 큰 baram 은 78 % 로만 준다. 무선 펌웨어 업데이트를 하게 되면 다시 본다 ([35](35-ble.md) 14절)
- **런처 같은 id 합치기 + 「어디서 실행」 팝업** — 내장 · FLASH · SD 에 같은 id 가 있으면 한 줄로, 줄에 있는 자리를 보이고 A 에서 실행 위치 고르기. 지금은 구역마다 따로 나오고, studio 는 RUN where 로 고른다. 64 남은 확인 ([64](64-flash-ram-games.md) 8절)

나중에 정할 것 (사용자가 생각 중): ap 모듈 이름 규칙 (00-context 열린 질문).

## 목차

| 문서 | 내용 |
|---|---|
| [00-context.md](00-context.md) | 참조 프로젝트 · 확정된 결정과 이유 · 열린 질문 |
| [01-board.md](01-board.md) | 보드 · GPIO 표 · 회로에서 지킬 것 |
| [02-memory-map.md](02-memory-map.md) | 플래시 배치 · 자산 영역 "M42A" · 글꼴 분리 · FLASH 탭 |
| [03-bringup-probe.md](03-bringup-probe.md) | 버튼 · LCD 시험 펌웨어와 결과 |
| [10-dev-environment.md](10-dev-environment.md) | 도구 · 클론 직후 · 빌드 · 굽기 |
| [20-skeleton.md](20-skeleton.md) | 펌웨어 골격 · RTOS 없이 도는 법 · 리셋 원인 · VS Code 태스크 |
| [21-usb-cdc-cli.md](21-usb-cdc-cli.md) | USB 컴포짓 CDC × 2 · 1200 bps 터치 · CLI · LOG 패킷 |
| [22-button.md](22-button.md) | 버튼 드라이버 · RTOS 없이 1 ms 스캔 · 스냅샷 API · CLI |
| [23-fault.md](23-fault.md) | 폴트 기록 · HardFault / panic 입구 · 리셋 종류별로 기록이 남는지 |
| [24-flash.md](24-flash.md) | 내장 플래시 · 쓸 수 있는 영역 · 지우기 50 ms 동안 인터럽트 막힘 |
| [25-clock.md](25-clock.md) | 클럭 · 오버클럭 · 플래시 타이밍이 되돌아가는 문제 |
| [26-freertos.md](26-freertos.md) | FreeRTOS SMP · CMSIS-RTOS2 · 틱을 클럭과 떼기 · USB 스레드 |
| [30-psram.md](30-psram.md) | PSRAM · 공용 psram.h / mem.h · TLSF · 두 단계 풀 · 캐시 일관성 · 코드 SRAM 실행 |
| [31-lcd.md](31-lcd.md) | LCD ST7305 · 1비트 fb 바이트 단위 변환 · DMA · TE · 부팅 로고 · 정보 화면 · GPIO |
| [32-sd.md](32-sd.md) | microSD 4비트 · FatFs · 자동 마운트 · 안전한 저장 · PSRAM 으로 바로 못 읽는 이유 · 속도 |
| [33-audio.md](33-audio.md) | 오디오 I2S · 믹서 · 인터럽트가 섞는 이유 · studio 게임 소리를 내는 법 |
| [34-touch.md](34-touch.md) | 터치 FT3269 (제조사 자료) · I2C 드라이버 · INT 를 보고 읽기 |
| [34-sensors.md](34-sensors.md) | RTC · 배터리 · IMU · 진동 · 정보 화면 CHIP 탭 · 모듈 폴더 · 공유 인터럽트 자리 수 |
| [35-ble.md](35-ble.md) | 무선 모듈 nRF52840 설계 · 진행: 저장소 · UART 규약 · 패드 · studio 연동 (67) · 기기 간 통신 (68) · 모듈 굽기 |
| [68-device-link.md](68-device-link.md) | 기기 간 통신 · 2인용 게임 설계 초안 — 짝짓기 · 버튼만 주고받기 · 어긋남 맞추기 · 공용 Lua `net` · CUBE 2인용 |
| [69-cube-duo.md](69-cube-duo.md) | CUBE 둘이 하기 — 하는 법 · 각자 방 돌리기 · 확인한 것 |
| [36-settings.md](36-settings.md) | 설정 저장 nvs · littlefs · 전원 끊김 시험 · 지킬 것 |
| [50-runtime.md](50-runtime.md) | Lua 런타임 이식 · 리비전 고정 참조 · 게임 스레드 · 메모리 배치 · 기기 프레임 시간 |
| [51-display-input.md](51-display-input.md) | 게임 화면 · 버튼 · CLI 로 버튼 넣기 · Claude 가 플레이하는 법 |
| [41-boot-skeleton.md](41-boot-skeleton.md) | 부트로더 골격 — 독립 프로젝트 · RTOS 없음 · 256 KB 자리 · 화면 |
| [42-app-jump.md](42-app-jump.md) | 앱 점프 — TAG · 머무는 조건 · `mono42-fw-app.uf2` |
| [46-boot-progress.md](46-boot-progress.md) | 부트로더 진행 표시 — 블록 지도 · 상태/그리기 나눔 · TE 동기 끔 · 데모 CLI |
| [changelog.md](changelog.md) | 릴리스마다 변경사항 (한국어, 릴리스 설명으로 올라간다) |
| [47-release.md](47-release.md) | GitHub 릴리스 — 묶음 파일 · 내는 법 · 라이선스 고지 |
| [43-usb-download.md](43-usb-download.md) | USB 다운로드 — cmd 패킷 표 · 바뀐 블록만 · `download.py` · delay 중 모듈 돌리기 · CDC 받기 캐시 · 시간 |
| [52-launcher.md](52-launcher.md) | 런처 · 카드/목록 보기 · START 메뉴 · 표지 · 일시정지 · gfx (.m42f 글꼴) · input |
| [53-cart-runner.md](53-cart-runner.md) | SD 카드 게임 · 저장 · 표지 캐시 · 런처 머리줄 · 보기 거르기 · studio 아이콘 · f_mkdir 리셋 고침 |
| [60-device-protocol.md](60-device-protocol.md) | 장치 프로토콜: DEV_INFO · PING (studio 연결) · 이벤트 · 번호 대역 · 61 / 62 예약 · 상단 바 SD 아이콘 |
| [61-file-transfer.md](61-file-transfer.md) | 파일 주고받기: SD 파일 · 게임 목록 · 지우기 · 저장 · TIME_SET · install 흐름 · 오류 0x006x |
| [62-game-commands.md](62-game-commands.md) | 게임 명령: RUN · STOP · SHOT · KEY · STAT · GAME_LOG · 이벤트 순서 · 독점 열기 |
| [64-flash-ram-games.md](64-flash-ram-games.md) | 플래시 게임 설치 · RAM 실행: 경로 · 확정 · 플래시 형식 · STORE_INFO · 크기 식 · where 바이트 · flags u32 |
| [66-device-identity.md](66-device-identity.md) | 기기 모델 · 판 · 부품: DEV_INFO model_id · hw_rev · DEV_HW 형식 · flags BLE · WIFI · 새 모델 만들 때 |
| [54-host.md](54-host.md) | 호스트 함수: 소리 · 진동 · 기울기 · 터치 · 시각 |
| [55-performance.md](55-performance.md) | 성능: PC 표본 프로파일러 · 코어 묶기 · Lua 힙 SRAM 몫 · 부팅음 |
| [56-gb-emulator.md](56-gb-emulator.md) | GB 에뮬레이터: 롬 목록 · PSRAM · 빌린 SRAM · 2x2 무늬 · 소리 박자 · .sav · 표지 |

## 로드맵

| # | 단계 | 내용 · 완료 판정 | 상태 |
|---|---|---|---|
| 03 | 첫 확인 | 시험 펌웨어로 버튼 8개 · LCD | ✅ **완료** 2026-12-14 |
| 20 | 골격 · LED | firm-sdk, 빌드 · UF2 굽기, LED | ✅ **완료** 2026-12-14 (RESET 두 번 → BOOTSEL 2026-12-15 확인) |
| 21 | USB CDC × 2 · CLI | CDC 0 CLI · CDC 1 LOG 패킷, 1200 bps 터치 | ✅ **완료** 2026-12-14 |
| 22 | 버튼 드라이버 | `button event` 로 8개 · 대각 · 채터링 | ✅ **완료** 2026-12-15 |
| 23 | 폴트 기록 | HardFault · panic · assert → 기록 · LED · 리셋, `fault info` (리셋 원인은 20) | ✅ **완료** 2026-12-15 (전원 확인, RESET 버튼은 커버 열 때) |
| 24 | 내장 플래시 | `flash_safe_execute`, 설정 저장 자리 (user 64 KB), 지우기 · 쓰기 시간 | ✅ **완료** 2026-12-15 |
| 25 | 클럭 · 오버클럭 | `clock set` 150 ~ 300 MHz, 전압 · 플래시 분주 · clk_peri, bench · stress | ✅ **완료** 2026-12-15 (부팅 300 MHz — 34 전류 측정 뒤 다시 본다) |
| 26 | FreeRTOS SMP | FreeRTOS-Kernel V11.3.3 (RP2350 포트) 서브모듈 + CMSIS-RTOS2, 공용 `osal/`. usb · cli · log 스레드, `delay()` → `osDelay`, 틱 1 ms 고정, SMP 에서 플래시 · 폴트 | ✅ **완료** 2026-12-15 |
| 30 | PSRAM · 할당기 | SDK `hardware_psram`, 클럭 따라 타이밍, 공용 `psram.h` · `mem.h`, TLSF, 두 단계 풀 `mpool`, 캐시 일관성, 속도 실측 | ✅ **완료** 2026-12-15 |
| 31 | LCD 드라이버 | 바이트 단위 변환, TE 동기, SPI 속도. **하위 코드 (초기화 · SPI · 영역 전송) 를 따로 떼어 부트로더도 같이 쓴다** (46) | 🔶 **동작** 2026-12-15 (눈 확인 남음) |
| 32 | microSD + FatFs | PIO 4비트 50 MHz, FAT32, 자동 마운트, 원자적 쓰기, 속도 실측 ([32](32-sd.md)) | ✅ **완료** 2026-12-16 |
| 33 | 오디오 I2S | MAX98357A, 11_game 믹서, PIO2 + DMA 인터럽트, 27 fps 로 채워도 끊김 0 ([33](33-audio.md)) | ✅ **완료** 2026-12-16 |
| 34 | 진동 · IMU · RTC · 연료 게이지 · 충전 · 터치 | **터치 · I2C 는 2026-12-15 당겨서 완료 ([34](34-touch.md))**. 런타임 호스트 함수가 쓸 드라이버. 나머지와 배터리로 돌 때 LED 끄기는 [34](34-sensors.md) | 🔶 **동작** 2026-12-16 (진동 · 전원 관련 확인 남음) |
| 35 | BLE nRF52840 | UART 연결만. 패드 연결은 nRF 쪽 펌웨어에서 11_game `ble_pad.c` 참고. ★ 이미지 하나로 ESP32 판 (BLE + WiFi) 도 돌게: 모듈 UART 규약을 하나로 (「누구냐」 명령 포함, WiFi 스택은 모듈 안), 모델마다 다른 메모리는 감지 뒤 할당, 감지 전 모듈 핀 high-Z ([66](66-device-identity.md) 8절, 2026-12-19 사용자 결정) | 🔧 35-1 · 35-2 · 35-5 · 속도 재기 완료 2026-12-24, 35-3 패드 보류 ([35](35-ble.md)) |
| 36 | 설정 저장 | `nvs → fs → littlefs 2.11 → flash.c`, 플래시 끝 60 KB. 쓰는 도중 끊기 718 번에 깨짐 0 ([36](36-settings.md)) | ✅ **완료** 2026-12-16 |
| 40~45 | 부트로더 | 구조 · 메모리 맵 → 골격 → 앱 점프 → CDC 다운로드 → 슬롯 업데이트 → 확인 · 되돌리기. **부트로더를 RAM 에서 돌리는 안 (`copy_to_ram`) 검토** — 지우는 동안 USB 가 멈추지 않는지 43 에서 잰다. 플래시 배치는 [02](02-memory-map.md) (부트로더 256 KB) | 🔶 **41 · 42 · 43 완료** 2026-12-19 ([41](41-boot-skeleton.md) · [42](42-app-jump.md) · [43](43-usb-download.md)) — 69 KB, TAG 를 보고 점프, USB 로 바뀐 블록만 9.3 s. 지우는 동안 USB 는 멈추지만 NAK 로 버텨 문제 없음 (RAM 실행 불필요) |
| 46 | 부트로더 LCD 진행 표시 | 업데이트 · 머물기 때만 LCD 를 켠다 (평소 부팅은 켜지 않아 늦어지지 않게). 진행률 막대 · 단계 (ERASE / WRITE / VERIFY) · 받은 바이트 · 실패 원인 · "USB 연결" 화면. 막대가 있는 줄만 영역 전송. ST7305 는 화면 메모리가 있어 지우는 동안 (인터럽트 막힘) 에도 화면이 유지된다. 슬롯 업데이트 때 받기는 펌웨어가, 옮기기 · 검증은 부트로더가 그린다. BOOTSEL UF2 굽기는 ROM 이 돌아 표시할 수 없다 | ✅ **완료** 2026-12-19 ([46](46-boot-progress.md)) — 블록 지도. 슬롯 업데이트 (44) 때 옮기기 · 검증 화면은 그때 |
| 47 | GitHub 릴리스 | 이미지 넷 + `manifest.json` + `LICENSES.txt`, `tools/mkrelease.py`. studio 가 최신 릴리스를 받아 굽는다 ([47](47-release.md)) | ✅ **완료** 2026-12-24 (첫 릴리스 V261224R17) |
| 50 | 런타임 빌드 이식 | `upstream.json` + `M42_RUNTIME_DIR`, `m42.cmake`, 박은 측정 lua · 예제 게임의 프레임 시간을 pico-bench 와 비교, CUBE 스테이지 4 · 5 · 7 ([50](50-runtime.md)) | ✅ **완료** 2026-12-17 |
| 51 | 화면 · 버튼 연결 | `m42_fb()` → LCD (TE 박자), 버튼 → `m42_btn_set` (fb · 버튼 순서는 31 · 22 에서 이미 같게), `m42 run` · `m42 key` 로 Claude 도 플레이 ([51](51-display-input.md)) | ✅ **완료** 2026-12-18 |
| 52 | 런처 | 목록 보기 (카드 보기는 R42 에서 뺌, SELECT 분류 팝업 · ◀▶ 분류 이동), START 메뉴 (설정 · 정보), 기기가 찍은 표지, 일시정지 메뉴, `gfx` · `input` · `game.h`. 메뉴 키 되풀이 400 → 120 ms. `app_api.h` 는 네이티브 앱 (56) 때 ([52](52-launcher.md)) | ✅ **완료** 2026-12-18 |
| 53 | 카트 실행기 | SD `/games/<id>/`, reader · writer, 저장 ([53](53-cart-runner.md)) | ✅ **완료** 2026-12-19 — 내장 + SD 한 목록, 저장 SD, 표지 캐시, studio 아이콘 |
| 54 | 호스트 함수 나머지 | 소리 (게임 전용 채널, 쌓인 양 기준 80 ms) · 진동 · 기울기 (보드 헤더 축 표) · 시각 · 터치 ([54](54-host.md)) | ✅ **완료** 2026-12-18 |
| 55 | 성능 | ✅ **완료** 2026-12-18 — 뜨거운 코드 SRAM 실행 · 코어 묶기 · SRAM 몫, CUBE 최대 27.6 ms ([55](55-performance.md)). `m42_vm_interrupt` (50 에서 함), SRAM 코드 (50: 클럭 2 배에 1.4 ~ 1.7 배뿐 — XIP 캐시), 코어 1 그리기, 클럭, `LUA_32BITS`. **목표: CUBE 방 돌리기 46 ~ 56 ms → 37 ms 안**. 재는 법은 11_game 문서 09 (프레임 시간 · 플레임 그래프 · 스레드 타임라인) | |
| 56 | GB 에뮬레이터 | 11_game `emul/gb` (Walnut-CGB · minigb_apu) 이식, **ROM 은 SD → PSRAM**, 코어 상태는 빌린 Lua SRAM 몫 | ✅ **완료** 2026-12-19 ([56](56-gb-emulator.md)) — GBC 지원 빌드 하나로 .gb · .gbc, `/roms/gb` · `/roms`, Super Mario Land · Donkey Kong 제 속도 (평균 4 · 6 ms), .sav 저장, 표지. 뱅크 0 SRAM · 코어 SRAM 실행은 필요 없었다. SML 점수판 깜빡임 고침 (R41) |
| 60 | 장치 프로토콜 | CDC 1 `02 FD`, `DEV_INFO` · LOG | ✅ **완료** 2026-12-19 ([60](60-device-protocol.md)) — 게임기용 최소판: DEV_INFO · PING · 이벤트, 61 / 62 번호 예약 |
| 61 | 파일 주고받기 | studio 가 CDC 1 로 게임을 보낸다: `ls` · `put` (CRC32, 임시 파일 → 이름 바꾸기) · `get`. 게임이 도는 중에도 된다. **평소 게임 내려받기는 이 길**. **기기 게임 관리** (studio Device games… 창, 2026-12-19 사용자 요청): `rm` 게임 폴더 지우기 (안의 파일까지, `save.m42` 를 남길지 고름) · 게임 목록 응답 (폴더마다 cart.json id · title · version, 전체 크기, 저장 있음, 내장 여부 — 내장 게임도 저장 상태) · 내장 게임은 폴더 지우기를 막고 저장만 지움 (내장 저장은 lfs `save/<id>.m42`) · 저장 받기. 형식은 61 때 studio 와 정한다 | ✅ **완료** 2026-12-19 ([61](61-file-transfer.md)) — studio 추가 요청 (ABORT · 설치 중 감추기 · TIME_SET) 포함, ~300 KB/s |
| 62 | RUN / STOP / SHOT / LOG | studio 에서 실행 · 멈춤 · 화면 캡처 | ✅ **완료** 2026-12-19 ([62](62-game-commands.md)) — KEY · STAT · STAT_EVENT · TOUCH · TILT 더함 |
| 63 | studio 쪽 연결 | `crates/proto` 를 패킷으로 (studio 에서 보류 중 — 꺼내기 전에 묻는다) | 🔄 studio 쪽 진행 (f7237c0, Run · Shot · Stop 실기기 확인) |
| 64 | 플래시 게임 설치 · RAM 실행 | SD 없이 플래시 게임 영역에 설치 · RAM 에서 바로 실행 (studio 요청 2026-12-19) | ✅ **완료** 2026-12-19 ([64](64-flash-ram-games.md)) — 런처 합치기 · 실행 위치 팝업은 TODO (보류) |
| 65 | USB 드라이브 모드 (MSC) | 설정에서 켜면 SD 카드가 PC 에 드라이브로 뜬다. 큰 파일을 한꺼번에 넣을 때. ★ PC 와 기기가 같이 쓰면 파일 시스템이 깨진다 → 켜는 동안 게임 · 저장을 멈추고 FatFs 를 뗀다, 끝나면 다시 붙인다. 컴포짓에 MSC 를 더하는 방식 (늘 있고 "카드 없음" 으로 답하기 / 모드에 들어갈 때 다시 열거) 은 그때 정한다. 풀 스피드 USB 라 1 MB/s 안팎. 설정 화면 (52) 뒤 (2026-12-16 사용자 결정) | |
| 66 | 기기 모델 · 판 · 부품 알리기 | 파생 모델 (무선 모듈 변경 등) 에 studio 가 맞추도록 세 겹 (모델 · 판 / 기능 / 부품) (사용자 결정 2026-12-19) | ✅ **완료** 2026-12-19 ([66](66-device-identity.md)) — 이미지 하나 + 공장 설정 영역 (R31). 무선 모듈 감지는 35 |
| 68 | 기기 간 통신 | 두 대가 BLE 로 붙어 버튼을 주고받으며 같은 게임을 돈다, 공용 Lua `net` (런타임은 studio), 첫 게임은 CUBE 2인용 (대전 게임은 나중에 새로, 사용자 결정) | ✅ 68-0 ~ 68-4 됨 2026-12-24 ([68](68-device-link.md) 11 ~ 15절). 손 확인 · 먼 거리는 남음 |
| 69 | CUBE 2인용 | 같이 하기 · 방은 각자 돌림 (사용자 결정), 스테이지 10 개, studio 저장소 | ✅ 2026-12-24 V261224R30 ([69](69-cube-duo.md)) |

### 순서 근거

20~25 로 기반을 세운다. 오버클럭 (25) 을 30번대 앞에 두는 것은 클럭이 SPI · PIO · QSPI 분주에 걸려 있어서다 — 드라이버를 만든 뒤에 클럭을 바꾸면 모두 다시 재야 한다. FreeRTOS (26) 도 30번대 앞이다 — 드라이버의 기다리기 · 잠금 방식이 RTOS 유무로 달라지고, Lua 런타임 (50~) 이 한 프레임을 오래 도는 동안에도 USB · CLI · studio 가 살아 있어야 한다. 런타임 (50~) 은 PSRAM · LCD 가 있어야 의미 있게 돌아서 30 · 31 다음이다. 다만 50 (빌드 이식 + 박은 시험 카트) 은 LCD 없이 CLI 로 프레임 시간만 봐도 되므로 30 바로 뒤로 당겨도 된다. 부트로더 (40~) 는 studio 가 펌웨어를 올려야 할 때 (60~) 보다 먼저 끝낸다.
