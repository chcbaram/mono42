#ifndef CMD_DEV_H_
#define CMD_DEV_H_

/*
 * cmd_dev — 장치 공통 명령 0x0100 ~ 0x01FF (60, docs/60-device-protocol.md)
 *
 *   DEV_INFO  기기가 자기를 알린다 (판 · 런타임 · 게임 · SD · lfs · 자산 · 배터리)
 *   DEV_HW    모델 · 판 · 부품 목록 (66). studio 는 UI 를 flags (기능) 로 켜고 끄며, 부품은 부품마다 다른 일에만 본다
 *   PING      PC (studio) 가 1 초마다. 3 초 안에 받았으면 연결된 것으로 본다 (런처 아이콘)
 *   DEV_EVENT 요청 없이 보드 → PC (TYPE EVENT): 게임 시작 · 끝, SD 꽂음 · 뺌, 목록 바뀜
 *
 * 이벤트는 cmd 스레드가 상태를 지켜보다 바뀌면 보낸다 — 게임 · storage 모듈은 cmd 를 모른다.
 */
#include "ap_def.h"
#include "cmd.h"


#define DEV_PROTO_VER         2               // 2: DEV_INFO · PING 의 flags 를 u32 로 (64)

// 번호 대역 (60 문서 2절)
//   0x0000 ~ 0x00FF 부트 · 업데이트 (boot_cmd.h) · 0x0100 ~ 0x01FF 장치 공통 (여기)
//   0x0200 ~ 0x02FF 파일 (61) · 0x0300 ~ 0x03FF 게임 (62) · 0x0400 ~ 0x04FF 무선 모듈 (35)
#define DEV_CMD_INFO          0x0100
#define DEV_CMD_PING          0x0101
#define DEV_CMD_TIME_SET      0x0102          // [epoch u32 (UTC)][tz_min i16] — RTC 를 PC 시각으로 (61, studio 요청)
#define DEV_CMD_HW            0x0103          // → dev_hw_head_t + 부품 항목 n 개 (66)
#define DEV_CMD_HW_SET        0x0104          // dev_hw_set_t → 공장 설정 쓰기 · 지우기 (66)
#define DEV_CMD_EVENT         0x0130          // TYPE = EVENT

#define DEV_FLAG_BOOTLOADER   (1U << 0)        // 부트로더가 답했다 (부트로더는 DEV_INFO 를 받지 않는다 — INFO 의 mode)
#define DEV_FLAG_FW_UPDATE    (1U << 1)        // 부트 · 업데이트 명령을 받는다
#define DEV_FLAG_FILES        (1U << 2)        // 61 파일 명령
#define DEV_FLAG_GAME         (1U << 3)        // 62 게임 명령 (RUN · STOP · SHOT · KEY · STAT · LOG)
#define DEV_FLAG_SD_READY     (1U << 4)
#define DEV_FLAG_GAME_RUNNING (1U << 5)
#define DEV_FLAG_CHARGING     (1U << 6)
#define DEV_FLAG_HOST         (1U << 7)        // PING 을 3 초 안에 받았다
#define DEV_FLAG_INPUT        (1U << 8)        // 컨트롤러 입력 INPUT · INPUT_EVENT · GRAB (63)
#define DEV_FLAG_MIRROR       (1U << 9)        // 화면 미러 MIRROR · DEV_EVENT MIRROR (62)
#define DEV_FLAG_FLASH_GAMES  (1U << 10)       // 플래시 게임 설치 /flash/games/ · STORE_INFO (64)
#define DEV_FLAG_RAM_RUN      (1U << 11)       // RAM 실행 /ram/games/ · RUN where=RAM (64)
#define DEV_FLAG_HW_INFO      (1U << 12)       // DEV_HW 명령 · DEV_INFO 의 model_id · hw_rev (66)
#define DEV_FLAG_BLE          (1U << 13)       // BLE 를 쓸 수 있다 (칩이 있어도 펌웨어가 다루기 전에는 0)
#define DEV_FLAG_RF_UPDATE    (1U << 15)       // 무선 모듈 굽기 명령 0x04xx (35-5)
#define DEV_FLAG_WIFI         (1U << 14)       // WiFi 를 쓸 수 있다 (자리만 — 지금 모델에는 없다)

#define ERR_DEV_CH_BUSY       0x0078          // 다른 길 (USB · BLE) 로 붙은 PC 가 쓰는 중 (67)
#define ERR_DEV_USB_ONLY      0x0079          // BLE 로는 하지 않는 명령 (펌웨어 · 공장 설정 · 모듈 굽기, 67)

typedef enum
{
  DEV_EVT_GAME_START   = 0,                   // id[32]
  DEV_EVT_GAME_END     = 1,                   // id[32] · u8 reason (game_end_t) · 오류 글자
  DEV_EVT_SD_IN        = 2,
  DEV_EVT_SD_OUT       = 3,
  DEV_EVT_LIST_CHANGED = 4,                   // u32 gen · u16 count
  DEV_EVT_GAME_LOG     = 5,                   // 게임의 print · log · 오류 줄 ('\n' 끝, 여러 줄) (62)
  DEV_EVT_GAME_STAT    = 6,                   // game_stat (cmd_game.h) — GAME_STAT_EVENT 로 켠다 (62)
  DEV_EVT_INPUT        = 7,                   // input_wire (cmd_game.h) — GAME_INPUT_EVENT 로 켠다 (63)
  DEV_EVT_MIRROR       = 8,                   // mirror_head + 줄 n × 50 B (cmd_game.h) — GAME_MIRROR 로 켠다 (62)
} dev_evt_t;

typedef struct __attribute__((packed))
{
  uint16_t proto;
  uint32_t flags;                             // DEV_FLAG_* (proto 2 부터 u32)
  uint8_t  uid[8];
  char     model[32];
  char     version[32];
  char     runtime_rev[16];
  uint16_t api;
  uint16_t screen_w;
  uint16_t screen_h;
  uint8_t  fps;
  uint8_t  battery;                           // %, 0xFF = 모름
  uint16_t game_count;
  uint16_t game_builtin;
  uint32_t sd_total_kb;
  uint32_t sd_free_kb;
  char     cur_game[32];                      // 도는 게임 id, 없으면 ""
  uint32_t uptime_ms;
  uint16_t max_data;                          // PC → 보드 DATA 최대
  uint16_t lua_heap_kb;
  uint16_t lua_sram_kb;
  uint16_t rsv;
  uint32_t lfs_total_kb;
  uint32_t lfs_free_kb;
  uint32_t asset_ver;                         // 자산 머리 (M42A), 없으면 0
  uint32_t asset_crc;
  uint16_t model_id;                          // 66: 제품 번호 (MONO42 = 1)
  uint8_t  hw_rev;                            // 66: 기판 판, 0 = 모름
  uint8_t  hw_rev_src;                        // 66: DEV_HW_REV_SRC_*
  char     serial[24];                        // 66: 공장 설정의 생산 일련번호, 없으면 ""
} dev_info_t;                                 // 202 B. 뒤에 더하기만 한다

typedef struct __attribute__((packed))
{
  uint32_t flags;                             // DEV_FLAG_* (proto 2 부터 u32)
  uint32_t uptime_ms;
  uint32_t event_seq;                         // 보낸 이벤트 수 — PC 가 놓친 것을 안다
} dev_ping_t;


// DEV_HW (66) — 응답 = dev_hw_head_t + 항목 count 개.
// 항목은 [kind u8][len u8][본문 len B]. 모르는 kind 나 늘어난 본문은 len 으로 건너뛴다.
// 본문 = dev_hw_body_t (8 B) + 칩 이름 (NUL 로 끝, studio 가 표 없이도 보여줄 수 있게).
// 부품은 "기능" 마다 한 항목이다 — 한 칩이 BLE 와 WiFi 를 같이 하면 두 항목에 같은 chip 이 온다.
#define DEV_HW_VER              1

#define DEV_HW_REV_SRC_BUILD    0             // 공장 설정이 없어 보드 헤더의 기본값
#define DEV_HW_REV_SRC_PINS     1             // 기판 ID 핀 (자리만)
#define DEV_HW_REV_SRC_OTP      2             // OTP (자리만)
#define DEV_HW_REV_SRC_FACTORY  3             // 공장 설정 (플래시 맨 끝 4 KB, factory.h)

#define DEV_HW_SET_MAGIC        0x4632344DU   // "M42F" — 실수로 쓰지 않게 요청에 같이 보낸다

typedef enum
{
  DEV_HW_MCU      = 1,                        // attr = 클럭 MHz
  DEV_HW_DISPLAY  = 2,                        // attr = 폭 | 높이 << 16
  DEV_HW_TOUCH    = 3,                        // attr = 최대 점 수
  DEV_HW_IMU      = 4,
  DEV_HW_RTC      = 5,
  DEV_HW_FUEL     = 6,                        // 배터리 연료 게이지
  DEV_HW_AUDIO    = 7,                        // attr = 표본 Hz
  DEV_HW_VIBRATOR = 8,
  DEV_HW_SD       = 9,
  DEV_HW_PSRAM    = 10,                       // attr = KB
  DEV_HW_FLASH    = 11,                       // attr = KB
  DEV_HW_BLE      = 12,
  DEV_HW_WIFI     = 13,
} dev_hw_kind_t;

typedef enum                                  // 칩 번호 — 기능과 따로 센다 (한 칩이 여러 기능)
{
  DEV_CHIP_UNKNOWN   = 0,
  DEV_CHIP_RP2350B   = 1,
  DEV_CHIP_ST7305    = 2,
  DEV_CHIP_FT3269    = 3,
  DEV_CHIP_LSM6DS3TR = 4,
  DEV_CHIP_RV8803    = 5,
  DEV_CHIP_MAX17048  = 6,
  DEV_CHIP_MAX98357A = 7,
  DEV_CHIP_ERM_MOTOR = 8,
  DEV_CHIP_SD_CARD   = 9,
  DEV_CHIP_APS6404L  = 10,
  DEV_CHIP_W25Q128   = 11,
  DEV_CHIP_NRF52840  = 12,
  DEV_CHIP_ESP32     = 13,                    // 자리만 (파생 모델)
} dev_chip_t;

typedef enum
{
  DEV_HW_ST_NONE    = 0,                      // 이 모델에는 없다
  DEV_HW_ST_OK      = 1,                      // 펌웨어가 확인했다 (응답함)
  DEV_HW_ST_FAIL    = 2,                      // 있어야 하는데 응답이 없다
  DEV_HW_ST_UNKNOWN = 3,                      // 기판에 있지만 펌웨어가 아직 다루지 않는다
} dev_hw_state_t;

typedef struct __attribute__((packed))
{
  uint8_t  ver;                               // DEV_HW_VER
  uint8_t  count;                             // 항목 수
  uint16_t model_id;
  uint8_t  hw_rev;
  uint8_t  hw_rev_src;
  char     model[32];                         // DEV_INFO 의 model 과 같다
  uint16_t rsv;
} dev_hw_head_t;                              // 40 B

typedef struct __attribute__((packed))
{
  uint16_t chip;                              // dev_chip_t
  uint8_t  state;                             // dev_hw_state_t
  uint8_t  rev;                               // 칩 · 모듈 판, 0 = 모름
  uint32_t attr;                              // kind 마다 뜻 (위 dev_hw_kind_t)
} dev_hw_body_t;                              // 8 B, 뒤에 이름

typedef struct __attribute__((packed))
{
  uint32_t magic;                             // DEV_HW_SET_MAGIC, 다르면 ERR_PARAM_RANGE
  uint16_t model_id;                          // 0 = 공장 설정 지우기 (보드 헤더 기본값으로)
  uint8_t  hw_rev;
  uint8_t  rsv;
  char     serial[24];                        // 생산 일련번호, 없으면 ""
  uint32_t epoch;                             // 쓴 시각 (UTC), 모르면 0
} dev_hw_set_t;                               // 36 B


void cmdDevInit(void);
bool cmdDevProcess(cmd_t *p_cmd);             // 0x01xx 이면 처리하고 true
void cmdDevUpdate(cmd_t *p_cmd);              // cmd 스레드가 매 바퀴: 이벤트
bool cmdDevIsHostAlive(void);                 // PING 을 3 초 안에 받았다
void cmdDevHostClear(void);                   // PC 가 바뀌었다 — 앞 PC 의 PING 을 잊는다 (cmd_m, 67)
void cmdDevSetLink(bool is_up);               // 지금 쓰는 길 (CDC 1 · BLE) 이 이어져 있는가 — cmd_m 이 매 바퀴
bool cmdDevIsLinkUp(void);
void cmdDevEvent(cmd_t *p_cmd, dev_evt_t code, const void *p_data, uint32_t len);   // cmd 스레드에서만

#endif
