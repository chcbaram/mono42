#ifndef RF_CMD_H_
#define RF_CMD_H_

/*
 * rf_cmd — RP2350 (mono42-fw) 와 무선 모듈 (mono42-rf-*) 사이 UART 규약 (docs/35-ble.md 3절)
 *
 * ★ 이 파일은 한 벌이다. 복사하지 않고 앱 · 모듈이 같이 include 한다. stdint.h 말고는 include 하지 않는다.
 * 패킷은 공용 cmd.h 의 02 FD. 1 Mbps 8N1, RTS/CTS. 번호는 studio 대역 (0x00xx ~ 0x03xx) 과 겹치지 않는다.
 * 구조체는 뒤에 더하기만 한다. 뜻이 바뀌면 RF_PROTO_VER 를 올린다.
 */
#include <stdint.h>

#define RF_PROTO_VER        1
#define RF_UART_BAUD        1000000
#define RF_MAX_DATA         256           // 모듈이 받는 · 보내는 DATA 최대

#define RF_RX_GAP_MS        2500          // 받던 패킷을 이만큼까지 이어 받는다. 공용 cmd.c 는 100 ms 에 버리는데,
                                          // 앱이 플래시를 64 KB 단위로 지우면 그보다 오래 멈춘다 (실측 590 ms, 칩 규격 최대 2 초)

// 모듈 공통 0x10xx
#define RF_CMD_INFO         0x1000        // → rf_info_t. 「누구냐」
#define RF_CMD_PING         0x1001        // → rf_ping_t. 앱이 1 초마다
#define RF_CMD_RESET        0x1002        // 응답 뒤 소프트 리셋
#define RF_CMD_RADIO        0x1003        // (35-3) [on u8]
#define RF_CMD_ECHO         0x1004        // 받은 DATA 를 그대로 (시험)
#define RF_EVT_READY        0x1010        // EVENT rf_ready_t — 모듈이 부팅했다. 앱은 상태를 처음부터 맞춘다

// 패드 0x11xx (35-3) · 데이터 통로 0x12xx (67 · 68) · WiFi 0x13xx 는 자리만

// 칩 번호는 66 의 dev_chip_t 와 같다
#define RF_CHIP_NRF52840    12
#define RF_CHIP_ESP32       13

// caps — 앱은 칩 번호가 아니라 이것으로 판단한다
#define RF_CAP_PAD          (1U << 0)
#define RF_CAP_STUDIO       (1U << 1)
#define RF_CAP_PEER         (1U << 2)
#define RF_CAP_WIFI         (1U << 3)

typedef struct __attribute__((packed))
{
  uint16_t proto;                         // RF_PROTO_VER
  uint16_t chip;                          // RF_CHIP_*
  uint32_t caps;                          // RF_CAP_*
  uint16_t max_data;
  uint8_t  mac[6];                        // 표시 순서 (앞이 높은 자리)
  char     version[16];                   // "N261224R1"
} rf_info_t;                              // 32 B

typedef struct __attribute__((packed))
{
  uint32_t uptime_ms;
  uint32_t rx_pkts;
  uint32_t rx_errs;                       // 체크섬 · 길이 오류
  uint32_t rx_lost;                       // 받을 자리가 없어 버린 바이트
} rf_ping_t;                              // 16 B

typedef struct __attribute__((packed))
{
  uint32_t reset_reason;                  // 칩의 리셋 원인 레지스터 그대로
} rf_ready_t;

#endif
