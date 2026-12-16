# 34. RTC · 배터리 · IMU · 진동

> 2026-12-16, V261216R17. 34 의 나머지다. 터치와 I2C 드라이버는 [34-touch.md](34-touch.md) 에서 먼저 했다.

## 1. 무엇을 왜

| 부품 | 자리 | 드라이버 | 헤더 |
|---|---|---|---|
| RTC RV-8803-C7 | I2C0 0x32 | `hw/driver/rtc.c` | 공용 `rtc.h` (nu54v-dk 판) |
| 연료 게이지 MAX17048 | I2C0 0x36 | `hw/driver/battery.c` | 공용 `battery.h` (esp32-c6-fw 판) |
| 충전 상태 (TP4056 CHRG#) | CHG_STAT GPIO40 | `battery.c` 에 같이 | |
| IMU LSM6DS3TR-C | I2C0 0x6A, INT1 GPIO21 | `hw/driver/imu.c` · `imu/lsm6ds3tr.c` | 공용 `imu.h` (xiao-stm32c5 판) |
| 진동 모터 LCM1027A2445F | VIB_EN GPIO20 | `hw/driver/pwm.c` + 모듈 `ap/modules/service/vibrator` | 공용 `pwm.h` (190 개 프로젝트 판 그대로) |

공용 헤더 세 개는 참고 프로젝트마다 판이 달라 사용자가 골랐다. 두 함수를 더했다 (사용자 확인, 2026-12-16). 원래 프로젝트에는 아직 없다.

- `rtc.h` 의 `rtcIsInit()`: 칩 고장과 시각을 맞추지 않은 것을 가른다.
- `imu.h` 의 `imuSetEnable()` 과 `imu_driver_t` 의 `setEnable`: 쓰지 않을 때 재운다.

 I2C0 은 400 kHz 다.

### 1-1. RTC

- **전원:** VBAT 에서 전용 3.3 V LDO 로 받는다. 배터리가 있으면 기기를 꺼도 시계가 가는 회로다.
- **칩에는 UTC 를 적는다.** `rtcGetInfo()` 는 시간대를 더한 지역 시각, `rtcGetEpochTime()` 은 UTC 다.
- **시간대**는 칩의 사용자 RAM 1 바이트에 15 분 단위로 둔다. 플래시에 쓰지 않아도 시각과 같이 남는다. 처음 값은 UTC+9.
- **시각을 맞춘 적이 있는지:** 전원이 끊겼으면 칩이 V2F 를 세운다. `rtcIsTimeSet()` 이 이것을 본다.
- **다시 읽기:** 칩은 초가 넘어갈 때 잠깐 I2C 에 답하지 않는다. 최대 4 번 해 본다. 초가 59 면 한 번 더 읽는다 (Linux `rtc-rv8803` 과 같은 방법).
- `rtcSetReg` · `rtcGetReg` 는 남는 RAM 이 없어 false, `rtcSync` 는 할 일이 없다.

### 1-2. 배터리

- 게이지 레지스터는 16비트라 **두 바이트를 한 번에** 읽어야 한다. `i2c read` 로 한 바이트씩 읽으면 상위 바이트만 되풀이해 나온다.
- 게이지를 읽지 못하면 전압 · 잔량은 0 이다.
- **배터리가 없을 때**는 충전 IC 가 CHG_STAT 을 주기적으로 잠깐 Low 로 만든다 (2 번 보드에서 봤다). 15 초 안에 3 번 떨어지면 없다고 본다. USB 없이 돌고 있으면 있는 것이다.

### 1-3. IMU

- xiao-stm32c5 의 드라이버 그대로이고, INT1 을 받는 곳만 pico GPIO 인터럽트로 바꿨다.
- 기본 208 Hz, ±4 g, ±2000 dps. 원시 값과 배율만 낸다. 기울기 계산과 화면 방향으로 축 바꾸기는 54 에서 한다.
- **재우기** `imuSetEnable(false)`: 가속도와 자이로의 ODR 을 0 (power-down) 으로 둔다. INT1 이 멈추고 읽기는 false 다. 켜면 앞의 ODR · 범위 · FIFO 로 돌아온다. 재운 동안 바꾼 설정도 깨울 때 쓰인다.
- 깨운 직후의 자이로 표본은 튄다 (가만히 두었는데 첫 값 약 75 dps). 처음 몇 표본은 버려야 한다.

### 1-4. 진동

- VIB_EN 이 N-MOSFET 게이트다. **High = 켜짐** (회로도).
- **둘로 나눴다** (사용자 제안):
  - `hw/driver/pwm.c` 는 세기만 낸다. 0 ~ 255, 20 kHz, 채널 `PWM_VIB`. 시간은 모른다.
  - `ap/modules/service/vibrator` 는 스레드다. 얼마 동안 · 어떤 무늬로 켤지를 맡는다. 부르는 쪽은 큐에 넣고 바로 돌아온다.
- API: `vibratorOn(세기, ms)` · `vibratorPlay({켬, 끔, 켬, …}, 칸 수, 세기)` · `vibratorOff()` · `vibratorIsBusy()`. 도는 중에 새 요청이 오면 앞의 것을 버린다. 무늬 모양은 런타임 `m42_vibrate()` 와 같다.
- 스레드 우선순위는 main 보다 높다 (AboveNormal). 화면 그리기가 길어져도 진동 길이가 늘어나지 않는다. 할 일이 없으면 큐에서 잠든다.
- VIB_EN 은 `gpio` 표에서 뺐다. 그래서 AMP_SD_MODE 부터 `gpio` 채널 번호가 하나씩 당겨졌다.
- 이름은 Android `IVibrator` · Linux `pwm-vibrator` 를 따랐다. Zephyr 의 `haptics` 는 전용 구동 칩 중심이고, 예전 `motor.h` 는 위치 · 속도 제어용이라 맞지 않는다.

### 1-5. LED

LED 는 USB 로 붙어 있을 때만 쓴다. 배터리로 돌 때는 버튼을 눌러도 켜지 않는다 (`usbIsConnect()`).

### 1-6. 정보 화면 — 탭 두 개

| 조작 | 동작 |
|---|---|
| SELECT · 탭 터치 · CLI `info tab info\|chip` | INFO ↔ CHIP |
| CHIP 에서 A · MOTOR 줄 터치 | 진동 0.5 초 |
| CHIP 에서 좌우 | 진동 세기 (32 ~ 255, 8 단계) |

- 제목 줄 오른쪽에 시각과 배터리 (충전 중이면 `CHG`) 가 나온다.
- **CHIP 탭**은 칩마다 한 줄이고 0.2 초마다 다시 본다. **OK 는 부팅 때 결과가 아니라 지금 값이 오는지**다.

| 칩 | OK 의 근거 |
|---|---|
| RP2350B · W25Q128 | 이 코드가 돌고 있다 (플래시에서 실행) |
| APS6404L | 캐시를 거치지 않는 주소로 쓰고 다시 읽어 맞는다 |
| ST7305 | TE 신호가 온다 |
| FT3269 | **부팅 때 칩 ID 를 읽었다.** 손을 대지 않으면 칩이 답하지 않을 때가 있어 지금 값으로 정하지 못한다 |
| LSM6DS3TR-C · MAX17048 | 값이 읽힌다 |
| RV-8803 | 초가 바뀐다 |
| TP4056 | 충전 중일 때만 OK. 상태 핀 하나뿐이라 아니면 `-` |
| 모터 · microSD · MAX98357 · nRF52840 | `-` (확인할 길이 없거나 드라이버가 아직 없다) |

### 1-7. 모듈 폴더

```
ap/modules/
├── common/    cli · log · usb        어느 보드에나 있는 기반
├── service/   vibrator               화면 없이 뒤에서 도는 기능 (앱이 불러 쓴다)
└── ui/
    ├── logo/  (launcher/ 는 52)
    └── app/   info                   화면을 차지하는 것
```

esp32-alarm-monitor 의 ping-pet 과 같은 모양이다. 이유는 [00-context](00-context.md) 의 결정 표에 있다.

## 2. 막혔던 지점 — 부팅 중 리셋 반복

첫 펌웨어를 굽자 USB 로 돌아오지 않았다. BOOT 를 누른 채 RESET 으로 다시 구웠다.

- pico-sdk 의 공유 인터럽트 처리기 자리는 **모든 인터럽트를 합쳐 4 개** (`PICO_MAX_SHARED_IRQ_HANDLERS`) 다.
- USB · LCD DMA · LCD TE 가 이미 3 개를 썼다. `gpio_add_raw_irq_handler` 도 핀마다 한 자리를 쓴다. CHG_STAT 과 IMU_INT1 이 더해져 5 개가 됐다.
- 넘치면 SDK 가 panic 을 낸다. LCD 초기화가 USB 스레드보다 먼저라, 폴트 기록을 볼 길도 없이 리셋을 되풀이했다.
- `src/CMakeLists.txt` 에서 **8** 로 늘렸다. 인터럽트 처리기를 더할 때는 이 수를 먼저 본다. 지금 5 자리를 쓴다.

원인은 SDK 소스와 자리 수를 세어 찾았고, 8 로 늘린 뒤 정상 부팅했다. panic 기록 자체는 보지 못했다 (다시 구운 뒤 `fault info` 는 비어 있었다).

## 3. 검증 (보드 SER 4FA650B94175F3E0)

```
rtc set epoch <PC 의 date +%s>      # UTC
rtc info · battery info · imu read · imu rate · imu noise 400
vibrator play 200 50 30 50 30 100 · vibrator sweep
```

| | 결과 |
|---|---|
| RTC | ✔ 처음에는 V2F = 1 (맞춘 적 없음). 맞춘 뒤 PC 와 초까지 같다 |
| 배터리 | ✔ 4125 mV, 92 %, MAX17048 0x0012 |
| IMU | ✔ id 0x6A, 책상 위에서 Z −974 mg. INT1 212 Hz (설정 208). 읽기 434 us, 오류 0 |
| IMU 재우기 | ✔ `imu off` 에서 INT1 0 Hz · 읽기 실패, `imu on` 에서 211 Hz. 재운 동안 바꾼 범위 (8 g) 와 FIFO 설정 유지 |
| IMU 정지 노이즈 | 가속도 약 0.7 ~ 0.9 mg, 자이로 0.04 ~ 0.05 dps (치우침 최대 1.2 dps) |
| 진동 신호 | ✔ 무늬 50 · 30 · 50 · 30 · 100 ms → 실제 49.8 · 29.9 · 49.9 · 30.0 · 100.0 ms. 스택 1,024 B 중 176 B 사용. PWM 값으로 잰 것이고 모터가 떨리는지는 손으로 본다 |
| I2C0 | ✔ 400 kHz, 오류 0 |
| 정보 화면 | ✔ 두 탭을 캡처로 확인 (탭은 CLI 로 바꿨다) |

## 확인 필요

- [ ] 진동이 실제로 도는지, 어느 세기부터 도는지 (CHIP 탭에서 좌우 · A, 또는 `vibrator sweep`). 약한 세기에서 안 돌면 처음 잠깐 세게 돌리는 것을 더한다
- [ ] SELECT · 터치로 탭 바꾸기, MOTOR 줄 터치
- [ ] 배터리로 20 ~ 30 분 켜 두었을 때 잔량이 줄어드는지
- [ ] 37 ms 이하 짧은 진동 — 런타임이 무늬를 프레임 단위로 풀어 세기만 준다. 런타임이 무늬를 통째로 넘기면 `vibratorPlay()` 가 그대로 받는다 (54)
- [ ] USB 를 뺐을 때 LED 가 꺼지는지
- [x] 전원을 껐다 켜도 시계가 이어진다 (2026-12-16: 리셋 원인 POWER 뒤에도 V2F 0, PC 와 초까지 같다)
- [x] 충전 중 표시 (2026-12-16: USB 를 다시 꽂은 뒤 CHG_STAT 0, `batteryIsCharging()` 1). 다 차면 꺼지는지는 아직
- [ ] 배터리를 뺐을 때 `no battery` — 판정 기준 (15 초에 3 번) 은 어림값이다
- [ ] IMU 축과 화면 방향 (54 에서)
- [ ] 언제 IMU 를 재울지 (지금은 늘 켜 둔다) · 줄어드는 전류 · 터치 재우기 — 절전 작업에서
