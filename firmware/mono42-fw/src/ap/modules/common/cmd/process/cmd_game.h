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

#define GAME_SHOT_BYTES           (400 * 300 / 8)
#define GAME_STAT_EVENT_MIN_MS    100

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
