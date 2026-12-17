# 하위폴더까지 포함한다. 폴더 안 .c 는 모두 빌드된다.
#
file(GLOB_RECURSE SRC_FILES CONFIGURE_DEPENDS
  ap/*.c
  bsp/*.c
  common/*.c
  hw/*.c
)

add_executable(${PRJ_NAME}
  main.c

  ${SRC_FILES}

  # CMSIS-RTOS2 API 를 FreeRTOS 위에 (ARM CMSIS-FreeRTOS, 고치지 않은 원본 — lib/cmsis_rtos2/SOURCES.md)
  lib/cmsis_rtos2/cmsis_os2.c

  # TLSF 할당기 (mattconte/tlsf 원본 — lib/tlsf/SOURCES.md). mem · mpool 이 쓴다
  lib/tlsf/tlsf.c

  # microSD 4비트 PIO 통신 (Rabbit Hole Computing 원본 — lib/sdio_rp2350/SOURCES.md)
  lib/sdio_rp2350/sdio_rp2350.cpp

  # FatFs R0.15 (ffconf.h 만 맞춤 — lib/fatfs/SOURCES.md)
  lib/fatfs/ff.c
  lib/fatfs/ffunicode.c

  # littlefs 2.11 (원본 — lib/littlefs/SOURCES.md). 설정 저장 nvs 의 밑
  lib/littlefs/lfs.c
  lib/littlefs/lfs_util.c
)

target_include_directories(${PRJ_NAME} PUBLIC
  .
  ap
  ap/modules
  bsp
  bsp/rtos
  lib/cmsis_rtos2
  lib/tlsf
  lib/sdio_rp2350
  lib/fatfs
  lib                           # 공용 fs.h 가 "littlefs/lfs.h" 로 부른다
  common
  common/core
  common/hw/include
  hw
  hw/driver
  hw/driver/usb
  hw/driver/sd
  hw/driver/fs
)

target_link_libraries(${PRJ_NAME}
  pico_stdlib
  pico_unique_id
  hardware_watchdog
  hardware_adc                  # 칩 온도 (clock)
  hardware_vreg
  hardware_psram                # PSRAM (main 전에 SDK 가 켠다, 30)
  hardware_xip_cache            # PSRAM 캐시 내보내기 · 비우기
  hardware_spi                  # LCD (31)
  hardware_dma
  hardware_pio                  # microSD (32) · I2S (33)
  hardware_pwm                  # 진동 (34)
  hardware_i2c                  # 터치 · IMU · RTC (34)
  tinyusb_device
  cmsis_core                    # cmsis_os2.c 가 쓰는 cmsis_compiler.h

  FreeRTOS-Kernel
  FreeRTOS-Kernel-Heap4

  # RESET 두 번 → BOOTSEL. main() 전에 도는 생성자가 알아서 처리한다.
  pico_bootsel_via_double_reset
)

# SDK panic() 을 폴트 기록으로 (hw/driver/fault.c 의 faultPanic)
target_compile_definitions(${PRJ_NAME} PRIVATE
  PICO_PANIC_FUNCTION=faultPanic
  PICO_MAX_SHARED_IRQ_HANDLERS=8  # 기본 4 는 모자란다: USB · LCD DMA · GPIO 처리기 (TE · CHG_STAT · IMU) 하나마다 한 자리.
                                  # 넘으면 SDK 가 panic → 부팅 중 리셋을 되풀이한다 (34)
  LFS_THREADSAFE                # fs.c 의 잠금을 쓴다 (36)
  LFS_DEFINES=lfs_defines.h     # hw/driver/fs/lfs_defines.h
  TLSF_USED_SIZE_SUPPORT=1      # tlsf_used_size() — mem · mpool 의 쓴 양 · 최고치
  PICO_MALLOC_PANIC=0           # malloc 이 모자라면 멈추지 말고 NULL (50). Lua 힙 SRAM 몫 · 런타임이 NULL 을 처리한다
)

# stdio 는 쓰지 않는다. CLI · 로그는 우리 USB CDC 두 채널로 간다.
pico_enable_stdio_usb(${PRJ_NAME} 0)
pico_enable_stdio_uart(${PRJ_NAME} 0)

# SDK 기본 링커 스크립트의 확장 자리 (빈 SDK 원본을 덮는다)
#   section_extra_post_text.incl : 모듈 등록 테이블 .module (MODULE_DEF, 26) — 플래시
#   section_extra_post_data.incl : .psram_bss (공용 psram.h 의 PSRAM_BSS, 30) — PSRAM
#   default_text_excludes.incl   : 플래시 .text 에서 뺄 파일 — 빠진 코드는 .data 로 가 SRAM 에서 돈다 (30)
pico_add_linker_script_override_path(${PRJ_NAME} ${CMAKE_CURRENT_LIST_DIR}/bsp/ldscript
  FILES section_extra_post_text.incl section_extra_post_data.incl default_text_excludes.incl
)

# I2S 보내기 PIO (33) → i2s_tx.pio.h
pico_generate_pio_header(${PRJ_NAME} ${CMAKE_CURRENT_LIST_DIR}/hw/driver/i2s/i2s_tx.pio)

# mono42-studio Lua 런타임 (50) — 런타임 소스 · 예제 게임 · 글꼴을 넣는다
include(${CMAKE_CURRENT_LIST_DIR}/ap/modules/ui/app/game/m42/m42.cmake)

pico_add_extra_outputs(${PRJ_NAME})
