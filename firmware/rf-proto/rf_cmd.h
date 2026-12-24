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
#define RF_CMD_RADIO        0x1003        // [on u8]. 부팅 뒤에는 늘 꺼짐. 켜면 등록된 패드를 찾는다 (RF_PAD_FIND_SEC), 끄면 끊고 전파를 멈춘다
#define RF_CMD_ECHO         0x1004        // 받은 DATA 를 그대로 (시험)
#define RF_EVT_READY        0x1010        // EVENT rf_ready_t — 모듈이 부팅했다. 앱은 상태를 처음부터 맞춘다

// 패드 0x11xx
#define RF_CMD_PAD_SCAN     0x1100        // [mode u8 RF_PAD_SCAN_*][sec u8, 0 = 기본]. 무선이 꺼져 있으면 ERR_CMD_NO_CMD
#define RF_CMD_PAD_DISC     0x1101        // 끊기. 다시 찾지 않는다
#define RF_CMD_PAD_CLEAR    0x1102        // 등록 모두 지우기 (연결 중이면 끊는다)
#define RF_CMD_PAD_GET      0x1103        // → rf_pad_state_t
#define RF_EVT_PAD_STATE    0x1110        // EVENT rf_pad_state_t — 바뀔 때, 연결 중에는 RSSI 가 변할 때도
#define RF_EVT_PAD_INPUT    0x1111        // EVENT rf_pad_input_t — 바뀌면 바로, 안 바뀌어도 RF_PAD_REPEAT_MS 마다

#define RF_PAD_SCAN_OFF     0
#define RF_PAD_SCAN_BONDED  1             // 등록된 패드만
#define RF_PAD_SCAN_NEW     2             // 새 패드 등록
#define RF_PAD_FIND_SEC     60
#define RF_PAD_REPEAT_MS    100
#define RF_PAD_HOLD_MS      300           // 앱은 이만큼 입력이 없으면 모두 뗀 것으로 본다

// 데이터 통로 0x12xx — PC (67) · 다른 기기 (68, 번호만). WiFi 0x13xx 는 자리만
#define RF_CMD_LINK_ADV     0x1200        // [on u8]. PC 가 찾아 붙게 광고한다 (이것만으로 BLE 가 켜진다). 0 = 끊고 끈다
#define RF_CMD_LINK_SCAN    0x1201        // [on u8]. 다른 기기의 방 찾기 (68). 찾은 것은 RF_EVT_LINK_FOUND
#define RF_CMD_LINK_OPEN    0x1202        // [addr 7 B] (rf_peer_found_t 의 것). 그 방에 붙는다
#define RF_CMD_LINK_CLOSE   0x1203        // 기기 간 : 찾기 · 방 · 연결을 모두 그만둔다
#define RF_CMD_LINK_GET     0x1204        // [연결 번호 u8, 없으면 RF_LINK_PC] → rf_link_state_t
#define RF_CMD_LINK_HOST    0x1205        // rf_peer_host_t. 방을 만든다 (광고). ★ 먼저 LINK_ADV 0 으로 PC 쪽을 끈다
#define RF_EVT_LINK_STATE   0x1210        // EVENT rf_link_state_t — 붙음 · 끊김 · 속도가 바뀔 때
#define RF_CMD_LINK_DATA    0x1211        // 양쪽. [연결 번호 u8][자료 1 ~ RF_LINK_CHUNK]. 앱 → 모듈은 CMD (응답 없음), 모듈 → 앱은 EVENT
#define RF_EVT_LINK_CREDIT  0x1212        // EVENT [연결 번호 u8][taken u32] — 앱이 보낸 것 중 지금까지 치운 바이트 (rf_link_state_t 의 taken)
#define RF_EVT_LINK_FOUND   0x1213        // EVENT rf_peer_found_t. 방마다 RF_PEER_FOUND_MS 에 한 번까지
#define RF_CMD_LINK_TEST    0x1220        // [mode u8 RF_LINK_TEST_*]. 버퍼를 비우고 모듈만으로 무선 속도를 잰다

#define RF_LINK_PC          0             // 연결 번호 : studio
#define RF_LINK_PEER        1             // 연결 번호 : 다른 기기 (68). LINK_DATA 하나가 메시지 하나로 그대로 간다 (합치거나 나누지 않는다)
#define RF_PEER_CHUNK       240
#define RF_PEER_FOUND_MS    500
#define RF_LINK_CHUNK       244           // BLE MTU 247 에 한 번에 실리는 양
#define RF_LINK_WINDOW      12288         // 앱은 보낸 것 - taken 이 이만큼을 넘지 않게 한다 (모듈 버퍼 16 KB)

#define RF_LINK_TEST_OFF    0             // 평소 : LINK_DATA 로 앱과 잇는다
#define RF_LINK_TEST_SRC    1             // 모듈이 만들어 보낸다
#define RF_LINK_TEST_SINK   2             // 모듈이 받아 버리고 RF_LINK_ACK 마다 받은 양 (u32) 을 알린다
#define RF_LINK_TEST_ECHO   3
#define RF_LINK_ACK         4096
#define RF_LINK_PATTERN(o)  ((uint8_t)((o) ^ ((o) >> 8)))     // 시험 자료 : o 번째 바이트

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

typedef enum
{
  RF_PAD_OFF = 0,                         // 무선 꺼짐
  RF_PAD_IDLE,                            // 켜짐, 찾지 않음
  RF_PAD_FINDING,                         // 등록된 패드를 찾는 중
  RF_PAD_PAIRING,                         // 새 패드를 찾는 중
  RF_PAD_CONNECTING,
  RF_PAD_CONNECTED,                       // 입력이 온다
} rf_pad_st_t;

typedef struct __attribute__((packed))
{
  uint8_t  idx;                           // 0 (패드 하나만)
  uint8_t  state;                         // rf_pad_st_t
  int8_t   battery;                       // %, 모르면 -1
  int8_t   rssi;                          // dBm, 연결 안 됐으면 0
  uint8_t  bonds;                         // 등록된 패드 수
  uint8_t  rsv[3];
  char     name[24];
} rf_pad_state_t;                         // 32 B

typedef enum
{
  RF_LINK_OFF = 0,
  RF_LINK_ADV,                            // 광고 중
  RF_LINK_CONNECTED,                      // 붙었다, 아직 받겠다고 하지 않았다
  RF_LINK_OPEN,                           // 자료가 오간다
  RF_LINK_SCAN,                           // 기기 간 : 방을 찾는 중
  RF_LINK_JOIN,                           // 기기 간 : 붙는 중
} rf_link_st_t;

typedef struct __attribute__((packed))
{
  uint8_t  conn;                          // RF_LINK_PC · RF_LINK_PEER
  uint8_t  state;                         // rf_link_st_t
  uint16_t mtu;
  uint16_t interval;                      // × 1.25 ms
  uint8_t  tx_phy;                        // 1 = 1M · 2 = 2M
  uint8_t  rx_phy;
  uint16_t tx_len;                        // 무선 패킷 하나의 최대 (27 ~ 251)
  uint16_t rx_len;
  uint32_t taken;                         // 앱에서 받아 치운 바이트 (부팅 뒤 누적)
  uint32_t rx_bytes;                      // PC 에서 받은 바이트 (누적)
  uint32_t rx_lost;                       // 그중 자리가 없어 버린 것
  int8_t   rssi;                          // dBm, 붙지 않았으면 0. 4 dB 넘게 변하면 LINK_STATE 를 다시 보낸다
  uint8_t  reason;                        // 기기 간 : 마지막으로 끊긴 까닭 (HCI 오류 번호, 0 = 없음)
  uint8_t  rsv[2];
} rf_link_state_t;                        // 28 B

typedef struct __attribute__((packed))
{
  char     name[6];                       // 끝의 0 은 없어도 된다
  uint8_t  info[12];                      // 앱이 정한다 (게임 · 판). 모듈은 나르기만 한다
} rf_peer_host_t;                         // 18 B

typedef struct __attribute__((packed))
{
  uint8_t  addr[7];                       // 종류 1 + 주소 6 (LINK_OPEN 에 그대로)
  int8_t   rssi;
  rf_peer_host_t host;
} rf_peer_found_t;                        // 26 B

#define RF_PAD_B_UP         0x0001
#define RF_PAD_B_DOWN       0x0002
#define RF_PAD_B_LEFT       0x0004
#define RF_PAD_B_RIGHT      0x0008
#define RF_PAD_B_A          0x0010
#define RF_PAD_B_B          0x0020
#define RF_PAD_B_X          0x0040
#define RF_PAD_B_Y          0x0080
#define RF_PAD_B_LB         0x0100
#define RF_PAD_B_RB         0x0200
#define RF_PAD_B_VIEW       0x0400
#define RF_PAD_B_MENU       0x0800
#define RF_PAD_B_XBOX       0x1000
#define RF_PAD_B_LS         0x2000
#define RF_PAD_B_RS         0x4000

typedef struct __attribute__((packed))
{
  uint8_t  idx;
  uint8_t  seq;                           // 보고서마다 +1 (되풀이해 보낼 때는 그대로)
  uint16_t buttons;                       // RF_PAD_B_*. 방향은 D-pad 만
  int16_t  lx, ly, rx, ry;                // -32768 ~ 32767, 오른쪽 · 아래가 +
  uint16_t lt, rt;                        // 0 ~ 1023
} rf_pad_input_t;                         // 16 B

#endif
