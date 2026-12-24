#include "ui/room/room.h"
#include "service/rf/rf.h"
#include "service/rf/rf_peer.h"


#ifdef _USE_HW_ST7305

#define BOX_W             304
#define BOX_H             196
#define BOX_X             ((GFX_W - BOX_W) / 2)
#define BOX_Y             56
#define IN_X              (BOX_X + 16)
#define ROW_H             26
#define LIST_ROWS         4

#define FRESH_MS          3000                    // 이만큼 안 보인 방은 목록에서 뺀다
#define START_MS          2000                    // 모듈이 이 안에 움직이지 않으면 실패
#define HELLO_MS          3000                    // 붙은 뒤 인사가 이 안에 와야 한다
#define REJECT_MS         150                     // 거절 메시지가 나갈 시간
#define TICK_MS           500                     // 기다리는 점 · 목록 새로 그리기

// 메시지 (RF_PEER_MSG_ROOM ~)
#define MSG_HELLO         (RF_PEER_MSG_ROOM + 0)  // rf_peer_host_t — 붙으면 서로 보낸다
#define MSG_START         (RF_PEER_MSG_ROOM + 1)  // [씨앗 u32][mode][delay][data …] 방 주인 → 손님
#define START_HEAD        7
#define MSG_REJECT        (RF_PEER_MSG_ROOM + 2)  // 방 주인 → 손님

typedef enum
{
  ST_CLOSED = 0,
  ST_MENU,
  ST_HOST,                                        // 방을 만들고 기다린다
  ST_ASK,                                         // 손님이 왔다 — A 시작 · B 거절
  ST_REJECT,
  ST_LIST,
  ST_JOIN,                                        // 붙는 중 · 인사를 기다리는 중
  ST_WAIT,                                        // 방 주인이 A 를 누르기를 기다린다
  ST_LINKED,
  ST_MSG,                                         // 안 된 까닭. A · B → 메뉴
} st_t;

static struct
{
  st_t             st;
  uint32_t         st_ms;
  uint32_t         tick_ms;
  int              dots;
  bool             is_seen;                       // 모듈이 움직이기 시작했다 (그 뒤의 OFF 는 끊긴 것)
  bool             is_hello;                      // 인사를 보냈다
  int              sel;                           // 메뉴
  uint8_t          sel_addr[7];                   // 목록에서 고른 방 (줄이 바뀌어도 따라가게)
  room_game_t      game;
  rf_peer_host_t   peer;
  char             name[RF_PEER_NAME_LEN + 1];    // 상대
  const char      *msg;
  int              me;
  uint32_t         seed;
  room_start_t     start;
} r PSRAM_BSS;

static bool is_open = false;                      // PSRAM_BSS 는 0 으로 시작하지 않는다




uint32_t roomHash(uint32_t h, const void *p_data, uint32_t length)
{
  const uint8_t *p = p_data;

  h = h == 0 ? 2166136261u : h;
  while (length--)
    h = (h ^ *p++) * 16777619u;
  return h;
}

bool        roomIsOpen(void)   { return is_open; }
int         roomMe(void)       { return r.me; }
uint32_t    roomSeed(void)     { return r.seed; }
const room_start_t *roomStart(void) { return &r.start; }
const char *roomPeerName(void) { return r.name; }

static void stSet(st_t st)
{
  r.st       = st;
  r.st_ms    = millis();
  r.is_seen  = false;
  r.is_hello = false;
  r.dots     = 0;
}

static void msgSet(const char *str)
{
  rfPeerClose();
  r.msg = str;
  stSet(ST_MSG);
}

// 무선을 쓸 수 없는 까닭 (쓸 수 있으면 NULL)
static const char *radioError(void)
{
  rf_info_t info;
  uint8_t   st = rfGetInfo(&info);

  if (st == 3)                          return "모듈 펌웨어를 쓰는 중입니다";
  if (st != 1)                          return "무선 모듈이 답하지 않습니다";
  if ((info.caps & RF_CAP_PEER) == 0)   return "모듈 업데이트가 필요합니다";
  return NULL;
}

void roomOpen(const room_game_t *p_game, const room_start_t *p_start)
{
  memset(&r, 0, sizeof(r));
  r.game  = *p_game;
  r.start = *p_start;
  is_open = true;
  stSet(ST_MENU);
}

void roomClose(bool keep_link)
{
  if (!is_open)
    return;
  is_open = false;
  r.st    = ST_CLOSED;
  if (!keep_link)
    rfPeerClose();
}

static void hostMake(rf_peer_host_t *p)
{
  char name[RF_PEER_NAME_LEN + 1];

  _Static_assert(sizeof(room_game_t) == sizeof(p->info), "room info");
  memset(p, 0, sizeof(*p));
  rfPeerName(name);
  memcpy(p->name, name, sizeof(p->name));
  memcpy(p->info, &r.game, sizeof(p->info));
}

static void hostStart(void)
{
  rf_peer_host_t h;

  hostMake(&h);
  r.me = 1;
  if (rfPeerHost(&h)) stSet(ST_HOST);
  else                msgSet("방을 만들지 못했습니다");
}

static void listStart(void)
{
  memset(r.sel_addr, 0, sizeof(r.sel_addr));
  r.me = 2;
  if (rfPeerScan()) stSet(ST_LIST);
  else              msgSet("방을 찾지 못했습니다");
}

static void peerSet(const rf_peer_host_t *p)
{
  r.peer = *p;
  memcpy(r.name, p->name, RF_PEER_NAME_LEN);
  r.name[RF_PEER_NAME_LEN] = 0;
}

static bool isSame(const rf_peer_host_t *p)
{
  return memcmp(p->info, &r.game, sizeof(p->info)) == 0;
}

// 보이는 방 : 이 게임의 것 가운데 요즘 보인 것. idx 에 rf_peer 의 번호를 채운다
static int listMake(int idx[RF_PEER_FOUND_MAX], int *p_sel)
{
  rf_peer_found_t f;
  uint32_t        age;
  int             n = 0;

  *p_sel = 0;
  for (int i = 0; rfPeerFound(i, &f, &age); i++)
  {
    if (age > FRESH_MS || memcmp(f.host.info, &r.game.game, sizeof(r.game.game)) != 0)
      continue;
    if (memcmp(f.addr, r.sel_addr, sizeof(f.addr)) == 0)
      *p_sel = n;
    idx[n++] = i;
  }
  return n;
}

static void listKeys(uint32_t key)
{
  int             idx[RF_PEER_FOUND_MAX], sel, n = listMake(idx, &sel);
  rf_peer_found_t f;

  if (n == 0)
    return;
  if (key & (1 << BTN_UP))   sel = (sel + n - 1) % n;
  if (key & (1 << BTN_DOWN)) sel = (sel + 1) % n;
  rfPeerFound(idx[sel], &f, NULL);
  memcpy(r.sel_addr, f.addr, sizeof(f.addr));
  if ((key & (1 << BTN_A)) && isSame(&f.host))    // 판이 다르면 줄에 까닭이 보인다
  {
    peerSet(&f.host);
    if (rfPeerJoin(idx[sel])) stSet(ST_JOIN);
    else                      msgSet("연결하지 못했습니다");
  }
}

static void helloSend(void)
{
  uint8_t        buf[1 + sizeof(rf_peer_host_t)] = {MSG_HELLO};
  rf_peer_host_t h;

  hostMake(&h);
  memcpy(&buf[1], &h, sizeof(h));
  r.is_hello = rfPeerSend(buf, sizeof(buf));
  r.st_ms    = millis();
}

// 상대의 메시지 하나를 본다. 상태가 바뀌었으면 true
static bool msgProcess(void)
{
  uint8_t        buf[START_HEAD + sizeof(r.start.data)];
  rf_peer_host_t h;
  uint32_t       n = rfPeerRecv(buf, sizeof(buf));

  if (n == 1 + sizeof(h) && buf[0] == MSG_HELLO)
  {
    memcpy(&h, &buf[1], sizeof(h));
    if ((r.st == ST_HOST || r.st == ST_JOIN) && !r.is_hello)
      helloSend();                                // 상대의 것이 먼저 왔다 — 내 것을 빠뜨리면 상대가 기다린다
    if (r.st == ST_HOST)
    {
      peerSet(&h);
      stSet(isSame(&h) ? ST_ASK : ST_REJECT);
      if (r.st == ST_REJECT)
        rfPeerSend((uint8_t[]){MSG_REJECT}, 1);
      return true;
    }
    if (r.st == ST_JOIN)
    {
      stSet(ST_WAIT);
      return true;
    }
  }
  if (n >= START_HEAD && buf[0] == MSG_START && r.st == ST_WAIT)
  {
    memcpy(&r.seed, &buf[1], 4);
    r.start.mode     = buf[5];
    r.start.delay    = buf[6];
    r.start.data_len = (uint16_t)(n - START_HEAD);
    memcpy(r.start.data, &buf[START_HEAD], n - START_HEAD);
    stSet(ST_LINKED);
    return true;
  }
  if (n >= 1 && buf[0] == MSG_REJECT && (r.st == ST_WAIT || r.st == ST_JOIN))
  {
    msgSet("방 주인이 받지 않았습니다");
    return true;
  }
  return false;
}

static void lost(void)
{
  switch (r.st)
  {
    case ST_HOST:
      if (r.is_seen) hostStart();                 // 붙다가 말았다 — 방을 다시 연다
      else           msgSet("방을 만들지 못했습니다");
      break;
    case ST_ASK:    hostStart();                      break;
    case ST_REJECT: hostStart();                      break;
    case ST_LIST:   msgSet("방을 찾지 못했습니다");   break;
    case ST_JOIN:   msgSet("연결하지 못했습니다");    break;
    case ST_WAIT:   msgSet("방이 없어졌습니다");      break;
    case ST_LINKED: msgSet("연결이 끊겼습니다");      break;
    default: break;
  }
}

static void linkProcess(void)
{
  uint8_t  link = rfPeerState();
  uint32_t ms   = millis() - r.st_ms;

  if (link != RF_LINK_OFF)
    r.is_seen = true;
  if (link == RF_LINK_OFF && (r.is_seen || r.st == ST_ASK || r.st == ST_WAIT || r.st == ST_LINKED || ms > START_MS))
  {
    lost();
    return;
  }
  if (link != RF_LINK_OPEN)
    return;

  if ((r.st == ST_HOST || r.st == ST_JOIN) && !r.is_hello)
  {
    helloSend();
  }
  else if (r.is_hello && ms > HELLO_MS)
  {
    if (r.st == ST_HOST) hostStart();
    else                 msgSet("연결하지 못했습니다");
  }
}

static void keysProcess(uint32_t key)
{
  bool is_a = (key & (1 << BTN_A)) != 0;
  bool is_b = (key & (1 << BTN_B)) != 0;

  switch (r.st)
  {
    case ST_MENU:
      if (key & (1 << BTN_UP))   r.sel = (r.sel + 1) % 2;
      if (key & (1 << BTN_DOWN)) r.sel = (r.sel + 1) % 2;
      if (is_b)
        roomClose(false);
      else if (is_a && radioError() != NULL)
        msgSet(radioError());
      else if (is_a && r.sel == 0)
        hostStart();
      else if (is_a)
        listStart();
      break;

    case ST_ASK:
      if (is_a)
      {
        uint8_t buf[START_HEAD + sizeof(r.start.data)] = {MSG_START};

        r.seed = roomHash(0, (uint32_t[]){time_us_32()}, 4) | 1;       // 사람이 누른 때라 매번 다르다
        memcpy(&buf[1], &r.seed, 4);
        buf[5] = r.start.mode;
        buf[6] = r.start.delay;
        memcpy(&buf[START_HEAD], r.start.data, r.start.data_len);
        if (rfPeerSend(buf, START_HEAD + r.start.data_len))
          stSet(ST_LINKED);
      }
      else if (is_b)
      {
        rfPeerSend((uint8_t[]){MSG_REJECT}, 1);
        stSet(ST_REJECT);
      }
      break;

    case ST_LIST:
      if (is_b)
      {
        rfPeerClose();
        stSet(ST_MENU);
      }
      else
        listKeys(key);
      break;

    case ST_HOST:
    case ST_JOIN:
    case ST_WAIT:
      if (is_b)
      {
        rfPeerClose();
        stSet(ST_MENU);
      }
      break;

    case ST_MSG:
      if (is_a || is_b)
        stSet(ST_MENU);
      break;

    default:
      break;
  }
}

room_result_t roomUpdate(uint32_t key, bool *p_redraw)
{
  st_t pre = r.st;

  *p_redraw = key != 0;
  if (key != 0)
    keysProcess(key);
  if (!is_open)
    return ROOM_CLOSED;
  if (r.st != ST_MENU && r.st != ST_MSG && r.st == pre)
  {
    while (r.st == pre && rfPeerState() == RF_LINK_OPEN && msgProcess())
      ;                                           // 시작 (ST_LINKED) 뒤에 온 것은 게임의 첫 버튼이라 꺼내지 않는다
    if (r.st == pre)
      linkProcess();
  }
  if (r.st == ST_REJECT && millis() - r.st_ms > REJECT_MS)
    hostStart();
  if (millis() - r.tick_ms >= TICK_MS)
  {
    r.tick_ms = millis();
    r.dots    = (r.dots + 1) % 4;
    if (r.st == ST_HOST || r.st == ST_LIST || r.st == ST_JOIN || r.st == ST_WAIT)
      *p_redraw = true;
  }
  if (r.st != pre)
    *p_redraw = true;
  return r.st == ST_LINKED ? ROOM_LINKED : ROOM_BUSY;
}


//-- 그리기
//
static void textC(uint8_t *fb, int y, gfx_font_t font, const char *str)
{
  gfxText(fb, (GFX_W - gfxTextWidth(font, str)) / 2, y, font, GFX_BLACK, str);
}

// 이름을 크게 : 상자 안에
static void nameDraw(uint8_t *fb, int y, const char *name)
{
  char str[8 + RF_PEER_NAME_LEN];
  int  w;

  snprintf(str, sizeof(str), "MONO42-%s", name);
  w = gfxTextWidth(GFX_FONT_TITLE, str) + 28;
  gfxRoundFrame(fb, (GFX_W - w) / 2, y, w, 30, 2, 6, GFX_BLACK, GFX_WHITE);
  textC(fb, y + 7, GFX_FONT_TITLE, str);
}

// 기다리는 점 셋 — 자리는 그대로 두고 채운 것만 옮긴다
static void dotsDraw(uint8_t *fb, int y)
{
  for (int i = 0; i < 3; i++)
  {
    int x = GFX_W / 2 - 25 + i * 20;

    if (i < r.dots) gfxRoundFill(fb, x, y, 10, 10, GFX_BLACK);
    else            gfxRect(fb, x, y, 10, 10, 1, GFX_BLACK);
  }
}

static void barsDraw(uint8_t *fb, int x, int y, int rssi, gfx_color_t c)
{
  int n = rssi >= -60 ? 4 : rssi >= -70 ? 3 : rssi >= -80 ? 2 : 1;

  for (int i = 0; i < 4; i++)
    gfxFill(fb, x + i * 6, y + 12 - (i < n ? 3 + i * 3 : 1), 4, i < n ? 3 + i * 3 : 1, c);
}

static void rowDraw(uint8_t *fb, int y, bool is_sel, const char *str)
{
  if (is_sel)
    gfxRoundFill(fb, BOX_X + 10, y, BOX_W - 20, ROW_H - 2, GFX_BLACK);
  gfxText(fb, IN_X + 6, y + 4, GFX_FONT_TEXT, is_sel ? GFX_WHITE : GFX_BLACK, str);
}

static void listDraw(uint8_t *fb, int y)
{
  int             idx[RF_PEER_FOUND_MAX], sel, n = listMake(idx, &sel);
  int             top = sel >= LIST_ROWS ? sel - LIST_ROWS + 1 : 0;
  rf_peer_found_t f;
  char            str[8 + RF_PEER_NAME_LEN];

  if (n == 0)
  {
    textC(fb, y + 22, GFX_FONT_TEXT, "방을 찾고 있습니다");
    dotsDraw(fb, y + 54);
    return;
  }
  for (int k = 0; k < LIST_ROWS && top + k < n; k++)
  {
    bool        is_sel = top + k == sel;
    gfx_color_t c      = is_sel ? GFX_WHITE : GFX_BLACK;
    int         yy     = y + k * ROW_H;

    if (!rfPeerFound(idx[top + k], &f, NULL))
      break;
    snprintf(str, sizeof(str), "MONO42-%.6s", f.host.name);
    rowDraw(fb, yy, is_sel, str);
    if (isSame(&f.host))
      barsDraw(fb, BOX_X + BOX_W - 48, yy + 5, f.rssi, c);
    else
      gfxText(fb, BOX_X + BOX_W - 24 - gfxTextWidth(GFX_FONT_TEXT, "판이 다릅니다"), yy + 4, GFX_FONT_TEXT, c, "판이 다릅니다");
  }
}

void roomDraw(uint8_t *fb)
{
  const char *title = "2인용", *foot = "B 취소";
  char        name[RF_PEER_NAME_LEN + 1];
  int         y = BOX_Y + 40;

  gfxFill(fb, BOX_X + 4, BOX_Y + 4, BOX_W, BOX_H, GFX_BLACK);      // 그림자
  gfxFill(fb, BOX_X, BOX_Y, BOX_W, BOX_H, GFX_WHITE);
  gfxRect(fb, BOX_X, BOX_Y, BOX_W, BOX_H, 2, GFX_BLACK);

  switch (r.st)
  {
    case ST_MENU:
      rowDraw(fb, y + 6, r.sel == 0, "방 만들기");
      rowDraw(fb, y + 6 + ROW_H, r.sel == 1, "들어가기");
      gfxText(fb, IN_X, y + 78, GFX_FONT_TEXT, GFX_BLACK, r.sel == 0 ? "내 기기에 방을 만들고 기다립니다" : "다른 기기가 만든 방을 찾습니다");
      foot = "A 고르기   B 닫기";
      break;

    case ST_HOST:
    case ST_REJECT:
      title = "방 만들기";
      rfPeerName(name);
      nameDraw(fb, y + 6, name);
      textC(fb, y + 48, GFX_FONT_TEXT, "다른 기기에서 들어가기를 고르세요");
      dotsDraw(fb, y + 80);
      break;

    case ST_ASK:
      title = "방 만들기";
      nameDraw(fb, y + 14, r.name);
      textC(fb, y + 58, GFX_FONT_TEXT, "들어오려고 합니다");
      foot = "A 시작   B 거절";
      break;

    case ST_LIST:
      title = "들어가기";
      listDraw(fb, y);
      foot = "A 고르기   B 뒤로";
      break;

    case ST_JOIN:
    case ST_WAIT:
      title = "들어가기";
      nameDraw(fb, y + 6, r.name);
      textC(fb, y + 48, GFX_FONT_TEXT, r.st == ST_JOIN ? "연결하고 있습니다" : "방 주인을 기다리고 있습니다");
      dotsDraw(fb, y + 80);
      break;

    case ST_LINKED:
      nameDraw(fb, y + 14, r.name);
      textC(fb, y + 58, GFX_FONT_TEXT, r.me == 1 ? "연결되었습니다 (나는 1번)" : "연결되었습니다 (나는 2번)");
      foot = "시작합니다";
      break;

    case ST_MSG:
      textC(fb, y + 38, GFX_FONT_TEXT, r.msg);
      foot = "A 확인";
      break;

    default:
      break;
  }
  gfxText(fb, IN_X, BOX_Y + 9, GFX_FONT_TEXT, GFX_BLACK, title);
  gfxFill(fb, BOX_X + 8, BOX_Y + 32, BOX_W - 16, 1, GFX_BLACK);
  gfxFill(fb, BOX_X + 8, BOX_Y + BOX_H - 32, BOX_W - 16, 1, GFX_BLACK);
  textC(fb, BOX_Y + BOX_H - 25, GFX_FONT_TEXT, foot);
}

#endif
