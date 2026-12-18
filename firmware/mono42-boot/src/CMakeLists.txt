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
)

target_include_directories(${PRJ_NAME} PUBLIC
  .
  ap
  ap/modules
  bsp
  common
  common/core
  common/hw/include
  hw
  hw/driver
  hw/driver/usb
)

target_link_libraries(${PRJ_NAME}
  pico_stdlib
  pico_unique_id
  hardware_watchdog
  hardware_spi                  # LCD
  hardware_dma
  tinyusb_device

  # RESET 두 번 → BOOTSEL 은 앱에만 둔다 (42). 부트로더에도 두면 부팅마다 기다리는 시간 (200 ms) 이 두 번 든다
)

# 작게 — 부트로더는 크기가 먼저다 (xiao 41: -Og 60.6 KB → -Os 41 KB)
target_compile_options(${PRJ_NAME} PRIVATE -Os)

# TinyUSB OS 는 SDK 기본 OPT_OS_PICO 그대로 (앱과 같다). RTOS 없이 루프에서 tud_task() 를 돌린다
pico_enable_stdio_usb(${PRJ_NAME} 0)
pico_enable_stdio_uart(${PRJ_NAME} 0)

# 링커 확장 (앱과 같은 .module 표) + 플래시 자리 256 KB 로 묶기
pico_add_linker_script_override_path(${PRJ_NAME} ${CMAKE_CURRENT_LIST_DIR}/bsp/ldscript
  FILES section_extra_post_text.incl pico_flash_region.ld
)

# SRAM 맨 끝 256 B (0x2007FF00 ~) 는 리셋을 넘어 남기는 자리 — 폴트 기록 (bsp/board/mono42.h MONO42_NOINIT_ADDR).
# 앱 · 부트로더가 같이 비워 둔다. 부트로더의 .data 가 앱의 .uninitialized_data (0x20000110) 를 덮었다 (53)
pico_set_linker_script_var(${PRJ_NAME} RAM_LENGTH 0x7FF00)

pico_add_extra_outputs(${PRJ_NAME})
