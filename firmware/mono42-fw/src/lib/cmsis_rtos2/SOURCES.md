# cmsis_rtos2 — 출처

FreeRTOS 위에 CMSIS-RTOS2 API (`osThreadNew` · `osDelay` · `osMutexNew` …) 를 얹는 래퍼. **고치지 않은 원본**이다. 고칠 일이 생기면 여기서 고치지 말고 설정 (`bsp/rtos/FreeRTOSConfig.h` · `cmsis_device.h`) 으로 푼다.

| 파일 | 출처 | 판 |
|---|---|---|
| `cmsis_os2.c` · `freertos_os2.h` · `freertos_mpool.h` | [ARM-software/CMSIS-FreeRTOS](https://github.com/ARM-software/CMSIS-FreeRTOS) `CMSIS/RTOS2/FreeRTOS/Source`, `Include` | v11.3.3 |
| `cmsis_os2.h` · `os_tick.h` | [ARM-software/CMSIS_6](https://github.com/ARM-software/CMSIS_6) `CMSIS/RTOS2/Include` | v6.4.0 |
| `LICENSE.CMSIS-FreeRTOS` · `LICENSE.CMSIS_6` | 각 저장소의 LICENSE (Apache-2.0) | |

## 이 보드에서 맞춘 것 (원본 밖에서)

- `cmsis_os2.c` 는 `CMSIS_device_header` 를 include 한다. 보통은 칩 헤더 (`RP2350.h`) 인데 그 헤더는 `SysTick_Handler` 를 정의하게 만들어 RP2350 포트의 것과 겹친다. 그래서 `bsp/rtos/cmsis_device.h` (`cmsis_compiler.h` 만) 를 가리킨다.
- `OS_Tick_*` (os_tick.h) 는 `bsp/rtos/rtos.c` 에 있다. SysTick 을 1 MHz tick 생성기로 돌리므로 그 값 그대로 읽는다.
- `configCPU_CLOCK_HZ` 는 `osKernelGetSysTimerFreq()` 만 쓴다 → SysTick 계수 속도 1 MHz 로 둔다 (FreeRTOSConfig.h 주석).
