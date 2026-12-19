#ifndef CMD_GAME_H_
#define CMD_GAME_H_

/*
 * cmd_game — 게임 명령 0x0300 ~ 0x03FF (62, docs/62-game-commands.md)
 *
 *   RUN · STOP       게임 실행 · 멈춤 (시작 · 끝은 DEV_EVENT GAME_START · GAME_END)
 *   SHOT             지금 화면 (런처 포함) — 400x300 1 비트, 한 줄 50 B, MSB 왼쪽, 1 = 검정 (m42_fb 와 같다)
 *   KEY              버튼 누르기 (시간) · 누르고 있기 · 떼기
 *   STAT · STAT_EVENT 도는 게임 통계 (요청 · 주기 이벤트 DEV_EVENT GAME_STAT)
 *   TOUCH · TILT     터치 · 기울기 넣기 (ms 동안 또는 풀 때까지) — 실제 값을 가린다
 *   로그             게임의 print · log · 오류 줄 → DEV_EVENT GAME_LOG (PING 이 살아 있을 때만)
 *   INPUT · INPUT_EVENT  기기의 실제 버튼 · 터치 · 기울기 (컨트롤러 모드, 63) — 한 번 · 주기 이벤트 DEV_EVENT INPUT.
 *                    GRAB 이면 실제 입력을 런처 · 게임에 넣지 않는다. 끄기 · PING 3 초 끊김 · CDC 1 닫힘에서 풀린다
 *   MIRROR           화면 미러 — 그려질 때마다 이전과 바뀐 줄만 DEV_EVENT MIRROR 로 (max_fps 까지). 끄기 · PING 3 초 ·
 *                    CDC 1 닫힘에서 꺼진다. 보내기가 밀리면 그 프레임은 그만두고 남은 줄은 다음에 (게임은 기다리지 않는다)
 */
#include "ap_def.h"
#include "cmd.h"


#define GAME_CMD_RUN              0x0300
#define GAME_CMD_STOP             0x0301
#define GAME_CMD_SHOT             0x0302
#define GAME_CMD_KEY              0x0303
#define GAME_CMD_STAT             0x0304
#define GAME_CMD_STAT_EVENT       0x0305
#define GAME_CMD_TOUCH            0x0306          // [mode u8 (0 풀기 · 1 누름)][x i16][y i16][ms u16]
#define GAME_CMD_TILT             0x0307          // [mode u8 (0 풀기 · 1 넣기)][x i16][y i16][z i16 mg][ms u16]
#define GAME_CMD_INPUT            0x0308          // → input_wire 14 B
#define GAME_CMD_INPUT_EVENT      0x0309          // [period_ms u16 (0 끔)][flags u8 (b0 GRAB · b1 바뀔 때만)]
#define GAME_CMD_MIRROR           0x030A          // [mode u8 (0 끔 · 1 켬)][max_fps u8 (0 = 30)] — 켬을 다시 보내면 전체 한 장부터
#define GAME_CMD_MIRROR_STAT      0x030B          // → mirror_stat

#define GAME_SHOT_BYTES           (400 * 300 / 8)
#define GAME_STAT_EVENT_MIN_MS    100
#define GAME_INPUT_EVENT_MIN_MS   16
#define GAME_INPUT_GRACE_MS       3000            // 켠 뒤 첫 PING 을 기다리는 시간
#define GAME_INPUT_KEEP_MS        1000            // 바뀔 때만이어도 이만큼마다 한 번 (살아 있음)
#define GAME_INPUT_TILT_STEP      30              // 바뀔 때만: 기울기가 이만큼 (mg) 넘게 바뀌어야 보낸다

#define GAME_MIRROR_FPS_DEF       30
#define GAME_MIRROR_ROW_BYTES     50              // 400 / 8
#define GAME_MIRROR_ROWS_MAX      255             // 한 이벤트에 줄 (압축해서 들어가는 만큼)
#define GAME_MIRROR_DATA_MAX      1016            // 이벤트 하나의 줄 자료 (6 B 머리 + code 1 B 와 합해 1023)
#define GAME_MIRROR_GRACE_MS      3000

#define MIRROR_FLAG_FULL          (1 << 0)        // 이 프레임은 전체 (처음 · 다시 켬)
#define MIRROR_FLAG_END           (1 << 1)        // 이 프레임의 마지막 조각 — 받으면 그리면 된다

typedef struct __attribute__((packed))
{
  uint16_t frame;                             // 보낸 프레임 번호 (조각들이 같다)
  uint16_t y;                                 // 첫 줄
  uint8_t  n;                                 // 줄 수 — 뒤에 n × 50 B 를 PackBits 로 줄인 것 (풀면 SHOT 과 같은 형식:
                                              // MSB 왼쪽, 1 = 검정). c < 0x80: 뒤 c+1 B 그대로, c ≥ 0x80: 뒤 1 B 를 c-0x7E 번
  uint8_t  flags;                             // MIRROR_FLAG_*
} mirror_head_t;                              // 6 B

typedef struct __attribute__((packed))
{
  uint8_t  mode;                              // 0 끔 · 1 켬
  uint8_t  max_fps;
  uint16_t fps;                               // 지난 1 초 보낸 프레임
  uint32_t frames;                            // 보낸 프레임 (END 까지)
  uint32_t rows;                              // 보낸 줄
  uint32_t bytes;                             // 보낸 이벤트 바이트
  uint32_t drops;                             // 다 못 보내고 그만둔 프레임 (남은 줄은 다음 프레임에)
  uint32_t skips;                             // 보내는 동안 그려져 건너뛴 프레임 (기기 쪽)
  uint16_t copy_us;                           // 그리는 쪽이 한 번 복사하는 시간
  uint16_t send_ms;                           // 마지막 프레임 보내는 시간
} mirror_stat_t;                              // 28 B. 뒤에 더하기만

#define INPUT_FLAG_TOUCH          (1 << 0)
#define INPUT_FLAG_TILT_OK        (1 << 1)
#define INPUT_FLAG_GRAB           (1 << 2)

typedef struct __attribute__((packed))
{
  uint16_t seq;                               // 읽을 때마다 +1 (이벤트를 놓쳤는지)
  uint8_t  buttons;                           // 실제 버튼, KEY 와 같은 비트 (up down left right a b start select)
  uint8_t  flags;                             // INPUT_FLAG_*
  int16_t  touch_x, touch_y;                  // 뗐으면 마지막 자리
  int16_t  tilt_x, tilt_y, tilt_z;            // mg, 런타임 축 — 실제 IMU (넣은 TILT 가 아님)
} input_wire_t;                               // 14 B. 뒤에 더하기만 한다

typedef struct __attribute__((packed))
{
  uint8_t  state;                             // 0 없음 · 1 도는 중 · 2 일시정지 · 3 오류 화면
  uint8_t  hold;                              // KEY 로 누르고 있는 버튼
  uint16_t fps_x10;                           // 시작부터 평균
  char     id[32];
  uint32_t frames;
  uint32_t run_ms;
  uint32_t avg_us;                            // m42_vm_frame (update + draw)
  uint32_t max_us;
  uint32_t late;                              // 40 ms 넘은 프레임
  uint16_t heap_kb;                           // Lua 힙 사용
  uint16_t sram_kb;                           //  └ SRAM 몫
  uint16_t psram_kb;                          //  └ PSRAM 으로 넘친 것
  uint16_t log_drop;                          // 고리가 차서 버린 로그 줄 (낮은 16 비트)
  uint32_t snd_under;                         // 소리가 모자란 프레임
} game_stat_wire_t;                           // 68 B. 뒤에 더하기만 한다


void cmdGameInit(void);
bool cmdGameProcess(cmd_t *p_cmd);            // 0x03xx 이면 처리하고 true
void cmdGameUpdate(cmd_t *p_cmd);             // cmd 스레드가 매 바퀴: 로그 · 통계 이벤트
void cmdGameLogFlush(cmd_t *p_cmd);           // 쌓인 로그를 지금 보낸다 (GAME_END 앞에서)
void cmdGameCliInfo(void);                    // dev game

#endif
