#ifndef ROOM_H_
#define ROOM_H_

#include "ap_def.h"
#include "ui/gfx/gfx.h"


/*
 * room — 2인용 방 화면 (docs/68-device-link.md 2절)
 *
 *   방 만들기 → 기다림 → 「들어오려고 합니다」 A → 연결
 *   들어가기  → 방 목록 A → 방 주인을 기다림     → 연결
 *
 * 모든 게임이 같은 화면을 쓴다. 화면을 갖지 않는다 — 게임 스레드가 자기 버퍼 위에 roomDraw() 로 덧그린다 (quick 과 같은 방식).
 * 연결은 rf_peer 가 갖는다. 연결된 채로 닫으면 (roomClose(true)) 이어서 게임이 쓴다.
 */
typedef enum
{
  ROOM_CLOSED = 0,
  ROOM_BUSY,                                      // 고르는 중 · 붙는 중
  ROOM_LINKED,                                    // 둘 다 시작했다
} room_result_t;

typedef struct
{
  uint32_t game;                                  // 게임 id 의 roomHash — 다르면 목록에 보이지 않는다
  uint32_t files;                                 // 게임 파일들. 다르면 「판이 다릅니다」
  uint32_t runtime;                               // 런타임 리비전. 위와 같다
} room_game_t;

uint32_t      roomHash(uint32_t h, const void *p_data, uint32_t length);   // FNV-1a. 처음 h = 0

// 게임이 2인용에 넘기는 것. 방 주인의 것이 두 기기에 간다
typedef struct
{
  uint8_t  mode;                                  // 런타임 M42_NET_INPUT · M42_NET_MSG
  uint8_t  delay;                                 // 버튼을 늦추는 프레임
  uint16_t data_len;
  char     data[200];                             // net.start 의 data
} room_start_t;

void          roomOpen(const room_game_t *p_game, const room_start_t *p_start);
void          roomClose(bool keep_link);
room_result_t roomUpdate(uint32_t key, bool *p_redraw);   // 매 바퀴. key = 막 눌린 버튼 (1 << BTN_*)
void          roomDraw(uint8_t *fb);

bool          roomIsOpen(void);
int           roomMe(void);                       // 1 = 방 주인, 2 = 손님
uint32_t      roomSeed(void);                     // 방 주인이 정한 난수 씨앗 (두 기기가 같다)
const room_start_t *roomStart(void);
const char   *roomPeerName(void);

#endif
