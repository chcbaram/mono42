#include "m42_link.h"
#include "m42_host.h"
#include "m42.h"
#include "service/rf/rf_peer.h"
#include "ui/gfx/gfx.h"


#define LINK_POLL_MS      8                       // 한 번에 이만큼 기다리고 돌아간다 (그동안 버튼 · 메뉴를 놓치지 않게)
#define LINK_NOTE_MS      500                     // 이보다 짧은 기다림은 알리지 않는다
#define LINK_FLUSH_MS     200                     // 끊기 전에 마지막 메시지가 나갈 시간
#define LINK_HIST         8                       // 기다린 시간의 칸 (ms : 2 · 5 · 10 · 20 · 40 · 80 · 160 · 그 위)

static bool          is_on     = false;
static bool          is_hold   = false;           // 상대에게 멈췄다고 알린 상태
static uint8_t       link_mode = 0;
static bool          is_wait   = false;
static uint32_t      wait_us   = 0;
static volatile bool is_rand   = false;           // 시험: 버튼 대신 무작위 (CLI)

static struct
{
  uint32_t       start_ms;
  uint32_t       end_ms;
  uint32_t       wait_max;                        // us
  uint32_t       hist[LINK_HIST];
  uint32_t       send_fail;
  int            why;
  m42_net_stat_t last;                            // 끝난 뒤에도 볼 수 있게
  uint8_t        rx[RF_PEER_CHUNK];
} lk PSRAM_BSS;




static int sender(void *ctx, const uint8_t *msg, int len)
{
  (void)ctx;
  if (rfPeerSend(msg, (uint32_t)len))
    return 0;
  lk.send_fail++;
  return -1;                                      // 런타임이 들고 있다가 다시 준다
}

bool m42LinkIsOn(void)    { return is_on; }
bool m42LinkIsInput(void) { return is_on && link_mode == M42_NET_INPUT; }

bool m42LinkBegin(const m42_link_cfg_t *p)
{
  m42_net_cfg_t c = {
    .mode = p->mode, .me = p->me, .delay = p->delay, .seed = p->seed, .data = p->data, .data_len = p->data_len, .peer = p->peer,
  };

  m42_net_set_sender(sender, NULL);
  if (m42_net_begin(&c) != 0)
  {
    rfPeerClose();
    return false;
  }
  memset(&lk, 0, sizeof(lk));
  lk.start_ms = millis();
  link_mode   = p->mode;
  is_hold     = false;
  is_wait     = false;
  is_on       = true;
  logPrintf("[OK] net : player %d with %s, delay %d\n", p->me, p->peer, p->delay);
  return true;
}

int m42LinkClose(void)
{
  uint32_t pre = millis();

  if (!is_on)
    return M42_NET_END_NONE;
  while (millis() - pre < LINK_FLUSH_MS && rfPeerState() == RF_LINK_OPEN)
  {
    m42_net_poll();
    delay(5);
  }
  m42_net_stat(&lk.last);
  lk.why    = lk.last.ended;
  lk.end_ms = millis();
  is_on     = false;
  m42_net_end();
  rfPeerClose();
  logPrintf("[OK] net : end %d, frame %u, late %u, resync %u\n", lk.why, (unsigned)lk.last.frame, (unsigned)lk.last.late,
            (unsigned)lk.last.resyncs);
  return lk.why;
}

void m42LinkLeave(void)
{
  if (!is_on)
    return;
  m42_net_quit(M42_NET_END_LEFT);
  m42LinkClose();
}

void m42LinkPump(bool hold)
{
  uint32_t n;

  if (!is_on)
    return;
  bool is_open = rfPeerState() == RF_LINK_OPEN;   // 먼저 본다 — 끊기 직전에 온 것까지 넘긴 뒤 끊김을 알린다
  while ((n = rfPeerRecv(lk.rx, sizeof(lk.rx))) > 0)
    m42_net_recv(lk.rx, (int)n);
  if (!is_open)
    m42_net_lost();
  if (hold != is_hold)
  {
    is_hold = hold;
    m42_net_pause(hold);
  }
  if (hold)
    m42_net_poll();
}

// 무작위 버튼: 1 ~ 20 프레임씩 누르고 있는다
static uint8_t randButtons(void)
{
  static uint32_t x = 0, left = 0;
  static uint8_t  out = 0;

  if (x == 0)
    x = time_us_32() | 1;
  if (left == 0)
  {
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    out  = (uint8_t)((x >> 8) & (x >> 16));
    left = 1 + (x >> 24) % 20;
  }
  left--;
  return out;
}

int m42LinkStep(uint8_t buttons)
{
  uint32_t pre = millis();
  int      st;

  if (is_rand && !is_wait)
    buttons = randButtons();
  while ((st = m42_net_step(buttons, millis())) == M42_NET_WAIT)
  {
    if (!is_wait)
    {
      is_wait = true;
      wait_us = micros();
    }
    if (millis() - pre >= LINK_POLL_MS)
      return st;
    delay(1);
    m42LinkPump(false);
  }
  if (is_wait)
  {
    static const uint8_t edge[LINK_HIST - 1] = {2, 5, 10, 20, 40, 80, 160};
    uint32_t us = micros() - wait_us;
    int      k  = 0;

    is_wait = false;
    if (us > lk.wait_max)
      lk.wait_max = us;
    while (k < LINK_HIST - 1 && us >= edge[k] * 1000u)
      k++;
    lk.hist[k]++;
  }
  return st;
}

const char *m42LinkNote(void)
{
  m42_net_stat_t s;

  if (!is_on)
    return NULL;
  m42_net_stat(&s);
  if (s.peer_paused && s.wait_ms > 100) return "상대가 멈췄습니다";
  if (s.wait_ms < LINK_NOTE_MS)         return NULL;
  return s.syncing ? "다시 맞추고 있습니다" : "상대를 기다리고 있습니다";
}

const char *m42LinkEndNote(int why)
{
  switch (why)
  {
    case M42_NET_END_LEFT:   return "상대가 나갔습니다";
    case M42_NET_END_LOST:   return "연결이 끊겼습니다";
    case M42_NET_END_DESYNC: return "두 기기의 게임이 어긋났습니다";
    case M42_NET_END_ERROR:  return "상대의 게임이 오류로 멈췄습니다";
    default:                 return NULL;
  }
}

void m42LinkDraw(uint8_t *fb, const char *str, const char *foot)
{
  int w = gfxTextWidth(GFX_FONT_TEXT, str) + 48;
  int h = foot != NULL ? 78 : 48;
  int x = (GFX_W - w) / 2, y = (GFX_H - h) / 2;

  gfxFill(fb, x + 4, y + 4, w, h, GFX_BLACK);     // 그림자
  gfxFill(fb, x, y, w, h, GFX_WHITE);
  gfxRect(fb, x, y, w, h, 2, GFX_BLACK);
  gfxText(fb, x + 24, y + 16, GFX_FONT_TEXT, GFX_BLACK, str);
  if (foot != NULL)
  {
    gfxFill(fb, x + 8, y + 46, w - 16, 1, GFX_BLACK);
    gfxText(fb, (GFX_W - gfxTextWidth(GFX_FONT_TEXT, foot)) / 2, y + 54, GFX_FONT_TEXT, GFX_BLACK, foot);
  }
}


#if CLI_USE(HW_RF)
void m42LinkCli(cli_args_t *args)
{
  static const char *const end_str[] = {"-", "stop", "left", "lost", "desync", "error"};
  m42_net_stat_t s;

  if (args->argc == 3 && args->isStr(1, "rand"))
    is_rand = args->isStr(2, "on");

  if (is_on) m42_net_stat(&s);
  else       s = lk.last;
  uint32_t ms = (is_on ? millis() : lk.end_ms) - lk.start_ms;
  cliPrintf("net     : %s, player %d, %s, rand %s\n", is_on ? "on" : "off", s.me, s.mode == M42_NET_MSG ? "msg" : "input",
            is_rand ? "on" : "off");
  cliPrintf("frame   : %u (%u.%u fps), check %04x, resync %u, end %s\n", (unsigned)s.frame,
            ms ? (unsigned)((uint64_t)s.frame * 1000 / ms) : 0, ms ? (unsigned)((uint64_t)s.frame * 10000 / ms % 10) : 0, s.check,
            (unsigned)s.resyncs, end_str[s.ended < 6 ? s.ended : 0]);
  cliPrintf("wait    : %u frames, max %u.%u ms%s%s, send retry %u\n", (unsigned)s.late, (unsigned)(lk.wait_max / 1000),
            (unsigned)(lk.wait_max / 100 % 10), s.peer_paused ? ", peer paused" : "", s.syncing ? ", syncing" : "",
            (unsigned)lk.send_fail);
  cliPrintf("wait ms : <2 %u, <5 %u, <10 %u, <20 %u, <40 %u, <80 %u, <160 %u, more %u\n", (unsigned)lk.hist[0], (unsigned)lk.hist[1],
            (unsigned)lk.hist[2], (unsigned)lk.hist[3], (unsigned)lk.hist[4], (unsigned)lk.hist[5], (unsigned)lk.hist[6],
            (unsigned)lk.hist[7]);
}
#endif
