#ifndef M42_LINK_H_
#define M42_LINK_H_

#include "ap_def.h"


/*
 * m42_link — 2인용: 런타임의 프레임 맞추기 (m42_net.c) 와 무선 통로 (rf_peer) 를 잇는다 (68, docs/68-device-link.md 15절)
 *
 * 런타임은 메시지를 만들고 읽기만 한다. 여기서 나르고, 기다린 시간을 재고, 알림 상자를 그린다.
 * 모두 게임 스레드에서 부른다 (CLI 는 통계를 읽기만).
 */
typedef struct
{
  uint8_t     me;                                 // 1 방 주인 · 2 손님
  uint8_t     mode;                               // M42_NET_INPUT · M42_NET_MSG
  uint8_t     delay;
  uint32_t    seed;
  const char *data;
  uint16_t    data_len;
  const char *peer;
} m42_link_cfg_t;

bool        m42LinkBegin(const m42_link_cfg_t *p_cfg);     // 방 화면이 붙여 준 연결을 게임이 쓴다
int         m42LinkClose(void);                   // 남은 것을 보내고 끊는다. 끝난 까닭 (M42_NET_END_*)
void        m42LinkLeave(void);                   // 내가 나간다고 알리고 끊는다
bool        m42LinkIsOn(void);
bool        m42LinkIsInput(void);                 // 버튼을 맞추는 중 (끝나면 게임을 다시 불러온다)

void        m42LinkPump(bool is_hold);            // 매 바퀴: 받은 것을 런타임에. is_hold = 내 게임이 멈춰 있다
int         m42LinkStep(uint8_t buttons);         // M42_NET_READY 면 한 프레임 · WAIT 면 몇 ms 뒤 다시
const char *m42LinkNote(void);                    // 기다림이 길면 보일 글. 없으면 NULL
const char *m42LinkEndNote(int why);              // 끝난 까닭. 알릴 것이 없으면 NULL
void        m42LinkDraw(uint8_t *fb, const char *str, const char *foot);   // 가운데 상자. foot 은 NULL 가능

#if CLI_USE(HW_RF)
void        m42LinkCli(cli_args_t *args);         // m42 net ...
#endif

#endif
