# 01-lcd-probe — RLCD (ST7305, 400x300 1비트) 를 띄워 보는 시험 펌웨어
#
#
#   cmake -S . -B build -G Ninja
#   cmake --build build
#   cp build/lcd_probe.uf2 /Volumes/RP2350/
cmake_minimum_required(VERSION 3.13)

set(FIRM_SDK ${CMAKE_CURRENT_LIST_DIR}/../../firm-sdk)
set(PICO_SDK_PATH ${FIRM_SDK}/pico-sdk)
set(PICOTOOL_FETCH_FROM_GIT_PATH ${FIRM_SDK}/.picotool)

set(PICO_PLATFORM rp2350-arm-s)
set(PICO_BOARD mono42)
list(APPEND PICO_BOARD_HEADER_DIRS ${CMAKE_CURRENT_LIST_DIR}/../board)

include(${PICO_SDK_PATH}/external/pico_sdk_import.cmake)

project(lcd_probe C CXX ASM)
pico_sdk_init()

add_executable(lcd_probe main.c)
target_link_libraries(lcd_probe pico_stdlib hardware_spi)

pico_enable_stdio_usb(lcd_probe 1)
pico_enable_stdio_uart(lcd_probe 0)
pico_add_extra_outputs(lcd_probe)
