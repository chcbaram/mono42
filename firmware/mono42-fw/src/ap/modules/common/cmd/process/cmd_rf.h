#ifndef CMD_RF_H_
#define CMD_RF_H_

/*
 * cmd_rf — 무선 모듈 명령 0x0400 ~ 0x04FF (35-5, docs/35-ble.md 8절)
 *
 *   INFO  모듈 상태 · 판
 *   FW_BEGIN → FW_DATA … → FW_END → FW_STAT 을 끝날 때까지
 *
 * 이미지를 PSRAM 에 다 받아 crc 를 본 뒤에 굽기 시작한다. 굽기는 cmd 스레드가 한 페이지씩 — 그동안 PING · 다른 명령에 답한다.
 * FW_END 뒤에는 선이 빠져도 끝까지 굽는다. 여기 명령은 USB 로만 받는다 (BLE 로는 막는다, 35 문서 4절).
 */
#include "ap_def.h"
#include "cmd.h"


#define RF_FW_CMD_INFO        0x0400              // → rf_mod_info_t
#define RF_FW_CMD_BEGIN       0x0401              // rf_fw_begin_t
#define RF_FW_CMD_DATA        0x0402              // [ofs u32][자료]
#define RF_FW_CMD_END         0x0403              // crc 를 보고 굽기 시작. 응답은 바로
#define RF_FW_CMD_ABORT       0x0404              // 받던 것을 버린다. 굽는 중이면 ERR_RF_BUSY
#define RF_FW_CMD_STAT        0x0405              // → rf_fw_stat_t

#define RF_FW_FLAG_UNLOCK     (1U << 0)           // 보호가 걸렸으면 전체를 지워 푼다 (패드 등록도 사라진다)

typedef enum
{
  RF_FW_IDLE = 0,
  RF_FW_RECV,
  RF_FW_WRITE,
  RF_FW_BOOT,                                     // 다 썼다. 모듈이 뜨기를 기다린다
  RF_FW_DONE,
  RF_FW_FAIL,                                     // err 에 까닭
} rf_fw_phase_t;

typedef struct __attribute__((packed))
{
  uint8_t  state;                                 // 0 찾는 중 · 1 준비됨 · 2 답 없음 · 3 SWD 쓰는 중
  uint8_t  rsv;
  uint16_t proto;                                 // 아래는 준비됐을 때만 (아니면 0)
  uint16_t chip;                                  // dev_chip_t
  uint32_t caps;                                  // RF_CAP_*
  uint8_t  mac[6];
  char     version[16];
} rf_mod_info_t;                                  // 32 B

typedef struct __attribute__((packed))
{
  uint32_t size;
  uint32_t crc;                                   // zlib crc32
  uint16_t chip;                                  // 12 nRF52840. 다르면 ERR_RF_BAD_IMAGE
  uint16_t flags;                                 // RF_FW_FLAG_*
} rf_fw_begin_t;                                  // 12 B

typedef struct __attribute__((packed))
{
  uint8_t  phase;                                 // rf_fw_phase_t
  uint8_t  percent;                               // 쓰기 진행
  uint16_t err;
  uint16_t pages;
  uint16_t written;                               // 다른 것만 쓴다
  uint32_t ms;                                    // 굽기 시작부터
} rf_fw_stat_t;                                   // 12 B

bool cmdRfProcess(cmd_t *p_cmd);                  // 0x04xx 이면 처리하고 true
void cmdRfUpdate(void);                           // cmd 스레드가 매 바퀴

#endif
