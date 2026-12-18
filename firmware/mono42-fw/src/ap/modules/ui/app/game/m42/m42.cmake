# m42.cmake — mono42-studio Lua 런타임을 펌웨어 빌드에 넣는다 (50)
#
# 런타임은 시뮬레이터와 같이 쓰는 소스 한 벌이라 복사하지 않는다.
#   기본      : firm-sdk/upstream/mono42-studio/runtime  (firm-sdk/upstream.json 이 리비전을 고정)
#   같이 개발 : cmake -DM42_RUNTIME_DIR=~/hdd/git/mono42-studio/runtime
# 런타임 · Lua 를 고칠 일은 studio 저장소에서 한다 (00-context).
#
# src/CMakeLists.txt 가 add_executable 다음에 include 한다. 이 폴더의 .c 는 원래 GLOB 으로 들어간다.

set(M42_UPSTREAM_DIR ${CMAKE_CURRENT_LIST_DIR}/../../../../../../../../firm-sdk/upstream/mono42-studio)
get_filename_component(M42_UPSTREAM_DIR ${M42_UPSTREAM_DIR} ABSOLUTE)
set(M42_RUNTIME_DIR ${M42_UPSTREAM_DIR}/runtime CACHE PATH "mono42-studio runtime/ 폴더")
get_filename_component(M42_RUNTIME_DIR ${M42_RUNTIME_DIR} ABSOLUTE)
# 예제 게임 · 측정 lua 는 런타임 옆에 있다 (같은 studio 저장소)
get_filename_component(M42_STUDIO_DIR ${M42_RUNTIME_DIR}/.. ABSOLUTE)

if(M42_RUNTIME_DIR STREQUAL "${M42_UPSTREAM_DIR}/runtime")
  execute_process(
    COMMAND python3 ${M42_UPSTREAM_DIR}/../../tools/fetch_upstream.py --check mono42-studio
    RESULT_VARIABLE M42_FETCH_RES OUTPUT_QUIET ERROR_QUIET)
  if(NOT M42_FETCH_RES EQUAL 0)
    message(FATAL_ERROR "mono42-studio 런타임이 없거나 upstream.json 과 리비전이 다르다.\n"
                        "  python3 firmware/firm-sdk/tools/fetch_upstream.py 를 실행한다")
  endif()
  set(M42_RUNTIME_FROM "upstream.json")
else()
  set(M42_RUNTIME_FROM "M42_RUNTIME_DIR (로컬)")
endif()
if(NOT EXISTS ${M42_RUNTIME_DIR}/include/m42.h)
  message(FATAL_ERROR "m42.h 가 없다: ${M42_RUNTIME_DIR}")
endif()
message(STATUS "m42 runtime: ${M42_RUNTIME_DIR} (${M42_RUNTIME_FROM})")

# 폴더 안 .c 는 모두 빌드한다 (runtime/README). LUA_32BITS 는 원본 그대로 0 — 시뮬레이터와 같아야 한다
file(GLOB M42_RT_SRC  CONFIGURE_DEPENDS ${M42_RUNTIME_DIR}/src/*.c)
file(GLOB M42_LUA_SRC CONFIGURE_DEPENDS ${M42_RUNTIME_DIR}/lua/src/*.c)
set_source_files_properties(${M42_LUA_SRC} PROPERTIES COMPILE_OPTIONS "-w")

# 측정 lua · 예제 게임 · 글꼴을 펌웨어에 넣는다. bench_isorot.lua 는 pico-bench 처럼 앞에 한 줄을 붙여 만든다
set(M42_BENCH_DIR ${M42_STUDIO_DIR}/tools/pico-bench)
file(READ ${M42_BENCH_DIR}/bench_iso.lua M42_ISO_SRC)
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/m42/bench_isorot.lua "ISO_ROT = true\n${M42_ISO_SRC}")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${M42_BENCH_DIR}/bench_iso.lua)
configure_file(${CMAKE_CURRENT_LIST_DIR}/m42_assets.S.in ${CMAKE_CURRENT_BINARY_DIR}/m42/m42_assets.S @ONLY)

# 내장 게임 — studio cart.json 의 "builtin": true 인 게임 (tools/builtin-games.py) 을 그대로 넣는다.
# 목록 · 파일은 studio 가 정한다. 펌웨어는 손으로 적지 않는다 (studio 82b1d2d 요청).
#   구성 때: builtin-games.py → m42/builtin-games.json → tools/mkgames.py → m42/m42_games.S · m42_games.inc
#   cart.json 이 바뀌거나 게임 폴더에 파일이 생기면 다시 구성한다. 게임 파일 내용이 바뀌면 m42_games.S 를 다시 어셈블한다
set(M42_GAMES_DIR ${M42_STUDIO_DIR}/games)
set(M42_GEN_DIR   ${CMAKE_CURRENT_BINARY_DIR}/m42)
set(M42_MKGAMES   ${CMAKE_CURRENT_LIST_DIR}/../../../../../../../tools/mkgames.py)
get_filename_component(M42_MKGAMES ${M42_MKGAMES} ABSOLUTE)
if(NOT EXISTS ${M42_STUDIO_DIR}/tools/builtin-games.py)
  message(FATAL_ERROR "builtin-games.py 가 없다: ${M42_STUDIO_DIR}/tools — studio 82b1d2d 이후여야 한다")
endif()
file(MAKE_DIRECTORY ${M42_GEN_DIR})
execute_process(
  COMMAND python3 ${M42_STUDIO_DIR}/tools/builtin-games.py --games ${M42_GAMES_DIR}
  OUTPUT_FILE ${M42_GEN_DIR}/builtin-games.json
  RESULT_VARIABLE M42_BG_RES)
if(NOT M42_BG_RES EQUAL 0)
  message(FATAL_ERROR "builtin-games.py 실패")
endif()
execute_process(
  COMMAND python3 ${M42_MKGAMES} ${M42_GEN_DIR}/builtin-games.json ${M42_GAMES_DIR}
          ${M42_GEN_DIR}/m42_games.S ${M42_GEN_DIR}/m42_games.inc
  OUTPUT_VARIABLE M42_MKGAMES_OUT OUTPUT_STRIP_TRAILING_WHITESPACE
  RESULT_VARIABLE M42_MKGAMES_RES)
if(NOT M42_MKGAMES_RES EQUAL 0)
  message(FATAL_ERROR "mkgames.py 실패")
endif()
message(STATUS "${M42_MKGAMES_OUT}")
file(GLOB M42_CART_JSON CONFIGURE_DEPENDS ${M42_GAMES_DIR}/*/cart.json)
file(GLOB_RECURSE M42_GAME_ALL CONFIGURE_DEPENDS LIST_DIRECTORIES false ${M42_GAMES_DIR}/*)   # 파일이 생기거나 없어지면
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
             ${M42_CART_JSON} ${M42_MKGAMES} ${M42_STUDIO_DIR}/tools/builtin-games.py)
file(STRINGS ${M42_GEN_DIR}/m42_games.S.deps M42_GAME_FILES)
set_source_files_properties(${M42_GEN_DIR}/m42_games.S PROPERTIES OBJECT_DEPENDS "${M42_GAME_FILES}")

target_sources(${PRJ_NAME} PRIVATE
  ${M42_RT_SRC}
  ${M42_LUA_SRC}
  ${CMAKE_CURRENT_BINARY_DIR}/m42/m42_assets.S
  ${M42_GEN_DIR}/m42_games.S
)

target_include_directories(${PRJ_NAME} PRIVATE
  ${CMAKE_CURRENT_LIST_DIR}         # m42_config.h — m42.h 가 __has_include 로 부른다
  ${M42_GEN_DIR}                    # m42_games.inc (mkgames.py)
  ${M42_RUNTIME_DIR}/include
  ${M42_RUNTIME_DIR}/lua/src
)

# 스프라이트 공간 (128 KB) 을 PSRAM 에 (기본). 그리기 시간이 SRAM 과 같고 (50 실측), 그만큼 Lua 힙 SRAM 몫이 늘어
# CUBE 가 25 ~ 35 % 빨라진다. OFF 면 SRAM — 비교할 때만
option(M42_SPR_PSRAM "m42 스프라이트 공간을 PSRAM 에" ON)
if(M42_SPR_PSRAM)
  target_compile_definitions(${PRJ_NAME} PRIVATE M42_SPR_PSRAM=1)
endif()

# 런타임 정적 버퍼를 PSRAM 에 (m42_config.h). COLD = log · 스프라이트 표, SAVE = screen_save 한 장 (55 에서 재서 정한다)
option(M42_COLD_PSRAM "m42 log lines · spr table in PSRAM" ON)
option(M42_SAVE_PSRAM "m42 screen_save buffer in PSRAM" OFF)
if(M42_COLD_PSRAM)
  target_compile_definitions(${PRJ_NAME} PRIVATE M42_COLD_PSRAM=1)
endif()
if(M42_SAVE_PSRAM)
  target_compile_definitions(${PRJ_NAME} PRIVATE M42_SAVE_PSRAM=1)
endif()

# 플래시 자산 (40): 런타임 글꼴을 묶어 build/asset/asset.uf2 — 펌웨어와 따로 굽는다 (tools/asset_sync.py)
set(M42_FONTS galmuri9 galmuri11 galmuri11b neodgm)
set(M42_FONT_FILES "")
foreach(f ${M42_FONTS})
  list(APPEND M42_FONT_FILES ${M42_RUNTIME_DIR}/fonts/${f}.m42f)
endforeach()
add_custom_command(
  OUTPUT  ${CMAKE_BINARY_DIR}/asset/asset.uf2 ${CMAKE_BINARY_DIR}/asset/asset.txt
  COMMAND python3 ${CMAKE_CURRENT_LIST_DIR}/../../../../../../../tools/mkasset.py ${CMAKE_BINARY_DIR}/asset ${M42_FONT_FILES}
  DEPENDS ${M42_FONT_FILES} ${CMAKE_CURRENT_LIST_DIR}/../../../../../../../tools/mkasset.py
  COMMENT "mkasset: fonts -> asset.uf2")
add_custom_target(m42_asset ALL DEPENDS ${CMAKE_BINARY_DIR}/asset/asset.uf2)

# m42 info 가 보일 런타임 리비전 (로컬 작업 트리면 -dirty 가 붙는다)
execute_process(COMMAND git -C ${M42_RUNTIME_DIR} describe --always --dirty --abbrev=7
                OUTPUT_VARIABLE M42_RUNTIME_REV OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
if(NOT M42_RUNTIME_REV)
  set(M42_RUNTIME_REV "unknown")
endif()
target_compile_definitions(${PRJ_NAME} PRIVATE M42_RUNTIME_REV="${M42_RUNTIME_REV}")
