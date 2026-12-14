# 00-button-probe — 버튼 8개 · LED 만 보는 시험 펌웨어
#
# 정식 펌웨어(mono42-fw)의 CLI 가 들어오기 전에 버튼 배선부터 확인하려고 만든다.
# SDK 의 stdio_usb (CDC 하나) 로 버튼이 바뀔 때마다 printf 한다.
# 공용 코드(src/common)는 쓰지 않는다.
#
#   cmake -S . -B build -G Ninja
#   cmake --build build
#   cp build/button_probe.uf2 /Volumes/RP2350/
cmake_minimum_required(VERSION 3.13)

set(FIRM_SDK ${CMAKE_CURRENT_LIST_DIR}/../../firm-sdk)
set(PICO_SDK_PATH ${FIRM_SDK}/pico-sdk)
set(PICOTOOL_FETCH_FROM_GIT_PATH ${FIRM_SDK}/.picotool)

set(PICO_PLATFORM rp2350-arm-s)
set(PICO_BOARD mono42)
list(APPEND PICO_BOARD_HEADER_DIRS ${CMAKE_CURRENT_LIST_DIR}/../board)

include(${PICO_SDK_PATH}/external/pico_sdk_import.cmake)

project(button_probe C CXX ASM)
pico_sdk_init()

add_executable(button_probe main.c)
target_link_libraries(button_probe pico_stdlib)

pico_enable_stdio_usb(button_probe 1)
pico_enable_stdio_uart(button_probe 0)
pico_add_extra_outputs(button_probe)
