#ifndef CMD_DEV_H_
#define CMD_DEV_H_

/*
 * cmd_dev — 장치 공통 명령 0x0100 ~ 0x01FF (60, docs/60-device-protocol.md)
 *
 *   DEV_INFO  기기가 자기를 알린다 (판 · 런타임 · 게임 · SD · lfs · 자산 · 배터리)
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
//   0x0200 ~ 0x02FF 파일 (61) · 0x0300 ~ 0x03FF 게임 (62)
#define DEV_CMD_INFO          0x0100
#define DEV_CMD_PING          0x0101
#define DEV_CMD_TIME_SET      0x0102          // [epoch u32 (UTC)][tz_min i16] — RTC 를 PC 시각으로 (61, studio 요청)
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
} dev_info_t;                                 // 174 B. 뒤에 더하기만 한다

typedef struct __attribute__((packed))
{
  uint32_t flags;                             // DEV_FLAG_* (proto 2 부터 u32)
  uint32_t uptime_ms;
  uint32_t event_seq;                         // 보낸 이벤트 수 — PC 가 놓친 것을 안다
} dev_ping_t;


void cmdDevInit(void);
bool cmdDevProcess(cmd_t *p_cmd);             // 0x01xx 이면 처리하고 true
void cmdDevUpdate(cmd_t *p_cmd);              // cmd 스레드가 매 바퀴: 이벤트
bool cmdDevIsHostAlive(void);                 // PING 을 3 초 안에 받았다
void cmdDevEvent(cmd_t *p_cmd, dev_evt_t code, const void *p_data, uint32_t len);   // cmd 스레드에서만

#endif
