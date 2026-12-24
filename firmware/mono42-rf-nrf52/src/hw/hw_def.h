#ifndef HW_DEF_H_
#define HW_DEF_H_


#include "bsp.h"


// N<YYMMDD>R<n> — 앱 V · 부트로더 B 와 따로 센다. 날짜가 바뀌면 R1 부터. RF_INFO 로 앱에 알린다 (15 자까지)
#define _DEF_FIRMWATRE_VERSION    "N261224R13"
#define _DEF_BOARD_NAME           "MONO42-RF-NRF52"


// 스레드 (Zephyr: 숫자가 작을수록 먼저)
#define _HW_DEF_THREAD_LINK_PRI     5
#define _HW_DEF_THREAD_LINK_STACK   2048
#define _HW_DEF_THREAD_PAD_PRI      4                 // 입력이 link 의 큰 전송보다 먼저
#define _HW_DEF_THREAD_PAD_STACK    2560
#define _HW_DEF_THREAD_PC_PRI       6                 // 두 개 (보내기 · 받기)
#define _HW_DEF_THREAD_PC_STACK     2048
#define _HW_DEF_THREAD_PEER_PRI     4                 // 게임 버튼 — link · pc 의 큰 전송보다 먼저
#define _HW_DEF_THREAD_PEER_STACK   2048
#define _HW_DEF_THREAD_CLI_PRI      10
#define _HW_DEF_THREAD_CLI_STACK    2048


#define _USE_HW_RTOS

//-- UART
//
#define _USE_HW_UART
#define      HW_UART_MAX_CH         2
#define      HW_UART_CH_CLI         _DEF_UART1        // uart1 : H2 헤더 (P0.13 TX · P0.15 RX) 115200
#define      HW_UART_CH_LINK        _DEF_UART2        // uart0 : RP2350, 1 Mbps RTS/CTS

//-- CMD (앱과 02 FD 패킷)
//
#define _USE_HW_CMD
#define      HW_CMD_MAX_DATA_LENGTH 256               // = RF_MAX_DATA

//-- CLI
//
#define _USE_HW_CLI
#define      HW_CLI_CMD_LIST_MAX    32
#define      HW_CLI_CMD_NAME_MAX    16
#define      HW_CLI_LINE_HIS_MAX    8
#define      HW_CLI_LINE_BUF_MAX    64

//-- LOG
//
#define _USE_HW_LOG
#define      HW_LOG_CH              HW_UART_CH_CLI
#define      HW_LOG_BOOT_BUF_MAX    2048
#define      HW_LOG_LIST_BUF_MAX    4096


#define _USE_CLI_HW_UART            1
#define _USE_CLI_HW_LOG             1


#endif
