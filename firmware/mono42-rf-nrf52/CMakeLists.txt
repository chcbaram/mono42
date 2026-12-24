cmake_minimum_required(VERSION 3.20.0)

# 보드 정의는 이 프로젝트 안에 있다 (out-of-tree)
list(APPEND BOARD_ROOT ${CMAKE_CURRENT_LIST_DIR})
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(mono42-rf-nrf52)

# 폴더 안 .c 는 모두 빌드된다
file(GLOB_RECURSE SRC_FILES CONFIGURE_DEPENDS src/*.c)
target_sources(app PRIVATE ${SRC_FILES})

target_include_directories(app PRIVATE
  src
  src/ap
  src/ap/modules
  src/bsp
  src/common
  src/common/core
  src/common/hw/include
  src/hw
  src/hw/driver
  ../rf-proto                     # 앱과 같이 쓰는 UART 규약 (한 벌)
)

# MODULE_DEF 등록 표
zephyr_linker_sources(SECTIONS src/bsp/ldscript/ldscript.ld)
