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
  ../../rf-proto                # 무선 모듈과 같이 쓰는 UART 규약 (한 벌, 35)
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
  hardware_uart                 # 무선 모듈 (35)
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
#   pico_flash_region.ld         : 앱 자리 0x10041000 (부트로더 뒤, TAG 4 KB 다음, 42)
pico_add_linker_script_override_path(${PRJ_NAME} ${CMAKE_CURRENT_LIST_DIR}/bsp/ldscript
  FILES section_extra_post_text.incl section_extra_post_data.incl default_text_excludes.incl pico_flash_region.ld
)

# SRAM 맨 끝 256 B (0x2007FF00 ~) 는 리셋을 넘어 남기는 자리 — 폴트 기록 (bsp/board/mono42.h MONO42_NOINIT_ADDR).
# 앱 · 부트로더가 같이 비워 둔다. 부트로더의 .data 가 앱의 .uninitialized_data (0x20000110) 를 덮었다 (53)
pico_set_linker_script_var(${PRJ_NAME} RAM_LENGTH 0x7FF00)

# I2S 보내기 PIO (33) → i2s_tx.pio.h
pico_generate_pio_header(${PRJ_NAME} ${CMAKE_CURRENT_LIST_DIR}/hw/driver/i2s/i2s_tx.pio)

# mono42-studio Lua 런타임 (50) — 런타임 소스 · 예제 게임 · 글꼴을 넣는다
include(${CMAKE_CURRENT_LIST_DIR}/ap/modules/ui/app/game/m42/m42.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/ap/modules/ui/app/game/gb/gb.cmake)

# pico_add_extra_outputs 대신 하나씩 — picotool 의 UF2 는 뺐다 (42).
# 앱이 플래시 처음 (0x10000000) 이 아니면 picotool 이 .psram_bss (0x11000000, 파일 크기 0) 를 "장치 범위 밖" 으로 거부한다.
# 굽는 UF2 는 아래 mkapp.py 가 .bin 으로 만든다
pico_add_dis_output(${PRJ_NAME})
pico_add_hex_output(${PRJ_NAME})
pico_add_bin_output(${PRJ_NAME})
pico_add_map_output(${PRJ_NAME})

# 부트로더가 보는 TAG (크기 · CRC · 버전) 를 붙인 UF2 → mono42-fw-app.uf2 (42). pico_add_extra_outputs 의 .bin 뒤에 돈다
# ★ 굽기는 이 파일로. mono42-fw.uf2 는 TAG 가 없어 부트로더가 앱으로 넘어가지 않는다
add_custom_command(TARGET ${PRJ_NAME} POST_BUILD
  COMMAND python3 ${CMAKE_CURRENT_LIST_DIR}/../tools/mkapp.py
          $<TARGET_FILE_DIR:${PRJ_NAME}>/${PRJ_NAME}.bin ${CMAKE_CURRENT_LIST_DIR}/hw/hw_def.h
          $<TARGET_FILE_DIR:${PRJ_NAME}>/${PRJ_NAME}-app.uf2
  VERBATIM
)
