cmake_minimum_required(VERSION 3.13)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON CACHE INTERNAL "")

# 프로젝트 이름은 최종 출력 파일 이름으로 사용된다.
set(PRJ_NAME mono42-fw)

# SDK 는 firm-sdk 서브모듈을 쓴다. 환경변수 PICO_SDK_PATH 에 의존하지 않는다.
# 부트로더 · 펌웨어 · 시험 펌웨어가 이 한 벌을 같이 본다 (docs/00-context.md).
set(FIRM_SDK ${CMAKE_CURRENT_LIST_DIR}/../firm-sdk)

if (NOT DEFINED PICO_SDK_PATH)
  set(PICO_SDK_PATH ${FIRM_SDK}/pico-sdk)
endif()

# picotool 을 SDK 가 직접 빌드할 때 받는 위치. build/ 밖에 둬서 clean 빌드마다 다시 받지 않는다.
if (NOT DEFINED PICOTOOL_FETCH_FROM_GIT_PATH)
  set(PICOTOOL_FETCH_FROM_GIT_PATH ${FIRM_SDK}/.picotool)
endif()

# 커스텀 보드 헤더. pico_sdk_init() 안에서 읽으므로 그 전에 지정한다.
set(PICO_PLATFORM rp2350-arm-s)
set(PICO_BOARD mono42)
list(APPEND PICO_BOARD_HEADER_DIRS ${CMAKE_CURRENT_LIST_DIR}/src/bsp/board)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)

include(${PICO_SDK_PATH}/external/pico_sdk_import.cmake)

# FreeRTOS SMP (26). 공식 커널 V11.3.3 서브모듈 + RP2350_ARM_NTZ 포트 (Community-Supported-Ports 서브모듈).
# FreeRTOSConfig.h 는 src/bsp/rtos 에 둔다.
set(FREERTOS_KERNEL_PATH ${FIRM_SDK}/FreeRTOS-Kernel)
set(FREERTOS_CONFIG_FILE_DIRECTORY ${CMAKE_CURRENT_LIST_DIR}/src/bsp/rtos)
include(${FREERTOS_KERNEL_PATH}/portable/ThirdParty/Community-Supported-Ports/GCC/RP2350_ARM_NTZ/FreeRTOS_Kernel_import.cmake)

project(${PRJ_NAME}
  LANGUAGES C CXX ASM
)

pico_sdk_init()

add_compile_options(
  -Wall
  -Wno-format             # int != int32_t as far as the compiler is concerned
  -Wno-unused-function    # 문서용으로만 있는 함수가 있다
  -Wno-maybe-uninitialized
)

add_link_options(
  -Xlinker -print-memory-usage -Xlinker
)

add_subdirectory(src)
