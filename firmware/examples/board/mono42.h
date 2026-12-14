/*
 * mono42.h — MONO42 보드 정의 (시험 펌웨어용 최소판)
 *
 *   MCU   : RP2350B (QFN80, GPIO 48개)
 *   Flash : W25Q128JVPIQ (16MB)
 *   XOSC  : 12MHz (ABM8-272-T3)
 *
 * examples/ 의 시험 펌웨어가 같이 쓴다. 정식 판은 mono42-fw/src/bsp/board/mono42.h 에 둔다.
 * 이 헤더는 어셈블러도 읽으므로 전처리기 지시자만 둔다.
 */

// pico_cmake_set PICO_PLATFORM=rp2350

#ifndef _BOARDS_MONO42_H
#define _BOARDS_MONO42_H

#define MONO42

// ★ RP2350B. 0 이 아니면 SDK 가 GPIO 30개짜리로 보고 GPIO36~ 에서 멈춘다.
#define PICO_RP2350A 0

// pico_cmake_set_default PICO_FLASH_SIZE_BYTES = (16 * 1024 * 1024)
#ifndef PICO_FLASH_SIZE_BYTES
#define PICO_FLASH_SIZE_BYTES (16 * 1024 * 1024)
#endif

#define PICO_BOOT_STAGE2_CHOOSE_W25Q080 1
#ifndef PICO_FLASH_SPI_CLKDIV
#define PICO_FLASH_SPI_CLKDIV 2
#endif

#ifndef PICO_XOSC_STARTUP_DELAY_MULTIPLIER
#define PICO_XOSC_STARTUP_DELAY_MULTIPLIER 64
#endif

#endif
