# gb.cmake — 게임보이 에뮬레이터 (56)
#
# 이 폴더의 .c 는 원래 GLOB 으로 들어간다. 여기서는 헤더 자리 · 코어 설정 · 최적화만.
#   코어 Walnut-CGB (MIT, core/walnut) · 소리 minigb_apu (MIT, apu/minigb_apu) — 11_game 에서 가져옴

set(GB_DIR ${CMAKE_CURRENT_LIST_DIR})

target_include_directories(${PRJ_NAME} PRIVATE
  ${GB_DIR}
  ${GB_DIR}/apu/minigb_apu
)

# minigb_apu: int16 스테레오, I2S 와 같은 16 kHz. 코어 · 소리만 쓰는 정의라 이 두 파일에만
set_source_files_properties(
  ${GB_DIR}/core/walnut/core_walnut.c
  ${GB_DIR}/apu/minigb_apu/minigb_apu.c
  PROPERTIES
    COMPILE_DEFINITIONS "MINIGB_APU_AUDIO_FORMAT_S16SYS;AUDIO_SAMPLE_RATE=16000"
    COMPILE_OPTIONS     "-O2;-Wno-unused-function;-Wno-unused-variable;-Wno-unused-but-set-variable"
)
