#include "service/pad/pad.h"
#include "service/link/link.h"
#include "service/ble/ble.h"
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/bluetooth/gatt.h>
#include <zephyr/bluetooth/hci.h>
#include <zephyr/bluetooth/uuid.h>
#include <zephyr/sys/byteorder.h>

/*
 * 연결 순서 (nu40dk-kit 11_game 의 ble_pad.c 에서 옮김)
 *   찾기 → 연결 (15 ms) → 암호화 · 등록 → 특성 · 디스크립터 찾기 → Report Reference 로 입력 보고서 고르기
 *   → 구독 → Report Map 읽기 · Control Point → 연결됨
 *
 * 옮기며 바꾼 것
 *   - 단계마다 콜백에서 다음 것을 부르던 것을 pad 스레드에서 차례로 한다 (콜백은 신호만 준다)
 *   - 입력 보고서를 핸들 번호 (31 이상) 가 아니라 Report Reference (종류 1 = 입력) 로 고른다
 *   - 앱이 켜라고 할 때만 찾는다. 등록된 패드 찾기와 새 패드 등록을 나눈다
 */
#define PAD_CHRC_MAX        24
#define PAD_DESC_MAX        24
#define PAD_SUB_MAX         6
#define PAD_GATT_MS         3000
#define PAD_RSSI_MS         2000
#define PAD_BATTERY_MS      60000
#define PAD_PAIR_RSSI       (-75)               // 새 패드 등록은 가까이 있는 것만
#define PAD_REPORT_LEN      15

#define EVT_CMD             BIT(0)
#define EVT_CONN            BIT(1)              // 연결됨 · 실패 · 끊김
#define EVT_SEC             BIT(2)              // 암호화됨 · 실패
#define EVT_INPUT           BIT(3)
#define EVT_FOUND           BIT(4)
#define EVT_ALL             (EVT_CMD | EVT_CONN | EVT_SEC | EVT_INPUT | EVT_FOUND)

typedef struct { uint16_t cmd; uint8_t arg[2]; } req_t;
typedef struct { uint16_t handle; uint16_t uuid; } attr_t;


static bool padModuleInit(void);
static void padThread(void *a, void *b, void *c);

MODULE_DEF(pad)
{
  .name     = "pad",
  .priority = MODULE_PRI_NORMAL,
  .init     = padModuleInit,
};

static K_THREAD_STACK_DEFINE(pad_stack, _HW_DEF_THREAD_PAD_STACK);
static struct k_thread pad_thread;
static K_EVENT_DEFINE(evt);
static K_SEM_DEFINE(sem_gatt, 0, 1);
K_MSGQ_DEFINE(q_req, sizeof(req_t), 8, 4);
K_MSGQ_DEFINE(q_input, sizeof(rf_pad_input_t), 16, 4);
static K_MUTEX_DEFINE(mutex_state);

static rf_pad_state_t  pad;                     // mutex_state
static bool            is_enabled = false;      // bleEnable 을 했다
static volatile bool   is_radio   = false;      // 앱이 켰다
static volatile uint8_t scan_mode = RF_PAD_SCAN_OFF;
static int64_t         scan_end   = 0;
static volatile bool   is_scan    = false;

static struct bt_conn *p_conn     = NULL;       // pad 스레드만 놓는다
static volatile bool   is_link    = false;      // 연결돼 있다
static volatile uint8_t conn_err  = 0;
static volatile uint8_t sec_err   = 0;
static bt_addr_le_t    found_addr;
static char            found_name[24];
static volatile int8_t found_rssi = 0;

static attr_t          chrc[PAD_CHRC_MAX];
static attr_t          desc[PAD_DESC_MAX];
static uint8_t         chrc_cnt, desc_cnt;
static uint8_t         gatt_buf[4];
static volatile uint16_t gatt_len;
static volatile uint8_t  gatt_err;
static struct bt_gatt_discover_params  p_disc;
static struct bt_gatt_read_params      p_read;
static struct bt_gatt_read_params      p_read_bat;
static struct bt_gatt_subscribe_params p_sub[PAD_SUB_MAX];
static uint8_t         sub_cnt;
static uint16_t        h_battery;
static uint32_t        input_drop = 0;




//-- 상태
//
static void stateSend(void)
{
  rf_pad_state_t st;

  padGetState(&st);
  linkSendEvent(RF_EVT_PAD_STATE, &st, sizeof(st));
}

static void stateSet(rf_pad_st_t state)
{
  bool is_new;

  k_mutex_lock(&mutex_state, K_FOREVER);
  is_new    = pad.state != state;
  pad.state = state;
  if (state != RF_PAD_CONNECTED)
  {
    pad.battery = -1;
    pad.rssi    = 0;
  }
  k_mutex_unlock(&mutex_state);
  if (is_new)
    stateSend();
}

void padGetState(rf_pad_state_t *p_state)
{
  k_mutex_lock(&mutex_state, K_FOREVER);
  *p_state = pad;
  k_mutex_unlock(&mutex_state);
}

static void bondCb(const struct bt_bond_info *info, void *arg)
{
  (*(uint8_t *)arg)++;
}

static uint8_t bondCount(void)
{
  uint8_t cnt = 0;

  if (is_enabled)
    bt_foreach_bond(BT_ID_DEFAULT, bondCb, &cnt);
  k_mutex_lock(&mutex_state, K_FOREVER);
  pad.bonds = cnt;
  k_mutex_unlock(&mutex_state);
  return cnt;
}


//-- 찾기 (콜백은 BT 스레드에서 온다)
//
static bool nameCb(struct bt_data *data, void *arg)
{
  if (data->type == BT_DATA_NAME_COMPLETE || data->type == BT_DATA_NAME_SHORTENED)
  {
    uint32_t len = MIN(data->data_len, sizeof(found_name) - 1);

    memcpy(arg, data->data, len);
    ((char *)arg)[len] = 0;
    return false;
  }
  return true;
}

static void scanRecv(const struct bt_le_scan_recv_info *info, struct net_buf_simple *ad)
{
  char name[sizeof(found_name)] = "";

  if (!is_scan)
    return;
  bt_data_parse(ad, nameCb, name);

  if (scan_mode == RF_PAD_SCAN_NEW)
  {
    if (strstr(name, "Xbox") == NULL || info->rssi < PAD_PAIR_RSSI)
      return;
  }
  else if (!bt_le_bond_exists(BT_ID_DEFAULT, info->addr))
  {
    return;
  }

  is_scan = false;                              // 하나만. 멈추고 연결하는 것은 pad 스레드가
  bt_addr_le_copy(&found_addr, info->addr);
  found_rssi = info->rssi;
  strcpy(found_name, name);
  k_event_post(&evt, EVT_FOUND);
}

static struct bt_le_scan_cb scan_cb = {.recv = scanRecv};

static void scanStop(void)
{
  is_scan = false;
  bt_le_scan_stop();
}

static void scanStart(uint8_t mode, uint32_t sec)
{
  // 새 패드는 광고가 짧아 계속 듣는다. 등록된 패드는 반만 듣는다 (전류)
  struct bt_le_scan_param param = {
    .type     = BT_LE_SCAN_TYPE_ACTIVE,
    .options  = BT_LE_SCAN_OPT_NONE,
    .interval = BT_GAP_SCAN_FAST_INTERVAL,
    .window   = mode == RF_PAD_SCAN_NEW ? BT_GAP_SCAN_FAST_INTERVAL : BT_GAP_SCAN_FAST_WINDOW,
  };
  int err;

  scanStop();
  scan_mode = mode;
  if (mode == RF_PAD_SCAN_OFF || (mode == RF_PAD_SCAN_BONDED && bondCount() == 0))
  {
    scan_mode = RF_PAD_SCAN_OFF;
    stateSet(RF_PAD_IDLE);
    return;
  }
  if (sec > 0)
    scan_end = k_uptime_get() + sec * 1000;
  is_scan = true;
  err     = bt_le_scan_start(&param, NULL);
  if (err)
  {
    logPrintf("[E_] pad : scan %d\n", err);
    is_scan   = false;
    scan_mode = RF_PAD_SCAN_OFF;
    stateSet(RF_PAD_IDLE);
    return;
  }
  stateSet(mode == RF_PAD_SCAN_NEW ? RF_PAD_PAIRING : RF_PAD_FINDING);
}


//-- 연결 콜백 — 신호만 준다
//
static bool isMine(struct bt_conn *conn)         // PC 쪽 연결 (peripheral, pc.c) 은 건드리지 않는다
{
  struct bt_conn_info info;

  return bt_conn_get_info(conn, &info) == 0 && info.role == BT_CONN_ROLE_CENTRAL;
}

static void onConnected(struct bt_conn *conn, uint8_t err)
{
  if (!isMine(conn))
    return;
  conn_err = err;
  is_link  = err == 0;
  k_event_post(&evt, EVT_CONN);
}

static void onDisconnected(struct bt_conn *conn, uint8_t reason)
{
  if (!isMine(conn))
    return;
  conn_err = reason;
  is_link  = false;
  k_event_post(&evt, EVT_CONN);
  k_sem_give(&sem_gatt);                        // GATT 를 기다리던 중이면 풀어 준다
}

static void onSecurity(struct bt_conn *conn, bt_security_t level, enum bt_security_err err)
{
  if (!isMine(conn))
    return;
  sec_err = err ? err : (level < BT_SECURITY_L2 ? 0xFF : 0);
  k_event_post(&evt, EVT_SEC);
}

static void onParam(struct bt_conn *conn, uint16_t interval, uint16_t latency, uint16_t timeout)
{
  if (!isMine(conn))
    return;
  logPrintf("[  ] pad : interval %d.%02d ms, latency %d\n", interval * 5 / 4, (interval * 125) % 100, latency);
}

BT_CONN_CB_DEFINE(pad_conn_cb) = {
  .connected        = onConnected,
  .disconnected     = onDisconnected,
  .security_changed = onSecurity,
  .le_param_updated = onParam,
};


//-- GATT — 부르고 끝날 때까지 기다린다 (pad 스레드에서만)
//
static bool gattWait(int err)
{
  if (err)
  {
    logPrintf("[E_] pad : gatt %d\n", err);
    return false;
  }
  return k_sem_take(&sem_gatt, K_MSEC(PAD_GATT_MS)) == 0 && is_link;
}

static uint8_t discCb(struct bt_conn *conn, const struct bt_gatt_attr *attr, struct bt_gatt_discover_params *params)
{
  if (attr == NULL)
  {
    k_sem_give(&sem_gatt);
    return BT_GATT_ITER_STOP;
  }
  if (params->type == BT_GATT_DISCOVER_CHARACTERISTIC)
  {
    const struct bt_gatt_chrc *p = attr->user_data;

    if (p->uuid->type == BT_UUID_TYPE_16 && chrc_cnt < PAD_CHRC_MAX)
      chrc[chrc_cnt++] = (attr_t){p->value_handle, BT_UUID_16(p->uuid)->val};
  }
  else if (attr->uuid->type == BT_UUID_TYPE_16 && desc_cnt < PAD_DESC_MAX)
  {
    uint16_t u = BT_UUID_16(attr->uuid)->val;

    if (u == BT_UUID_GATT_CCC_VAL || u == BT_UUID_HIDS_REPORT_REF_VAL)
      desc[desc_cnt++] = (attr_t){attr->handle, u};
  }
  return BT_GATT_ITER_CONTINUE;
}

static bool gattDiscover(uint8_t type)
{
  memset(&p_disc, 0, sizeof(p_disc));
  p_disc.func         = discCb;
  p_disc.start_handle = BT_ATT_FIRST_ATTRIBUTE_HANDLE;
  p_disc.end_handle   = BT_ATT_LAST_ATTRIBUTE_HANDLE;
  p_disc.type         = type;
  k_sem_reset(&sem_gatt);
  return gattWait(bt_gatt_discover(p_conn, &p_disc));
}

static uint8_t readCb(struct bt_conn *conn, uint8_t err, struct bt_gatt_read_params *params, const void *data, uint16_t length)
{
  if (err == 0 && data != NULL)                 // 앞 4 바이트만 갖는다. 끝까지 읽는다 (Report Map 은 길다)
  {
    if (gatt_len < sizeof(gatt_buf))
      memcpy(&gatt_buf[gatt_len], data, MIN(length, sizeof(gatt_buf) - gatt_len));
    gatt_len += length;
    return BT_GATT_ITER_CONTINUE;
  }
  gatt_err = err;
  k_sem_give(&sem_gatt);
  return BT_GATT_ITER_STOP;
}

static bool gattRead(uint16_t handle)
{
  memset(&p_read, 0, sizeof(p_read));
  p_read.func          = readCb;
  p_read.handle_count  = 1;
  p_read.single.handle = handle;
  gatt_len = 0;
  gatt_err = 0;
  k_sem_reset(&sem_gatt);
  return gattWait(bt_gatt_read(p_conn, &p_read)) && gatt_err == 0;
}

static void batterySet(uint8_t level)
{
  k_mutex_lock(&mutex_state, K_FOREVER);
  pad.battery = level <= 100 ? (int8_t)level : -1;
  k_mutex_unlock(&mutex_state);
}

// 패드가 보낸 HID 보고서 (Xbox 무선 패드, BLE)
//   0 lx · 2 ly · 4 rx · 6 ry (u16, 가운데 32768) · 8 lt · 10 rt (0 ~ 1023) · 12 hat (0 없음, 1 위 ~ 8 왼쪽 위) · 13 · 14 버튼
static void reportParse(const uint8_t *r, rf_pad_input_t *p)
{
  static const uint16_t hat[9] = {0, RF_PAD_B_UP, RF_PAD_B_UP | RF_PAD_B_RIGHT, RF_PAD_B_RIGHT, RF_PAD_B_RIGHT | RF_PAD_B_DOWN,
                                  RF_PAD_B_DOWN, RF_PAD_B_DOWN | RF_PAD_B_LEFT, RF_PAD_B_LEFT, RF_PAD_B_LEFT | RF_PAD_B_UP};
  static const struct { uint8_t pos, bit; uint16_t b; } map[] = {
    {13, 0, RF_PAD_B_A},    {13, 1, RF_PAD_B_B},    {13, 3, RF_PAD_B_X},    {13, 4, RF_PAD_B_Y},  {13, 6, RF_PAD_B_LB}, {13, 7, RF_PAD_B_RB},
    {14, 2, RF_PAD_B_VIEW}, {14, 3, RF_PAD_B_MENU}, {14, 4, RF_PAD_B_XBOX}, {14, 5, RF_PAD_B_LS}, {14, 6, RF_PAD_B_RS}};

  p->idx     = 0;
  p->lx      = (int16_t)(sys_get_le16(&r[0]) - 32768);
  p->ly      = (int16_t)(sys_get_le16(&r[2]) - 32768);
  p->rx      = (int16_t)(sys_get_le16(&r[4]) - 32768);
  p->ry      = (int16_t)(sys_get_le16(&r[6]) - 32768);
  p->lt      = sys_get_le16(&r[8]);
  p->rt      = sys_get_le16(&r[10]);
  p->buttons = (r[12] & 0x0F) <= 8 ? hat[r[12] & 0x0F] : 0;
  for (uint32_t i = 0; i < ARRAY_SIZE(map); i++)
  {
    if (r[map[i].pos] & BIT(map[i].bit))
      p->buttons |= map[i].b;
  }
}

static uint8_t notifyCb(struct bt_conn *conn, struct bt_gatt_subscribe_params *params, const void *data, uint16_t length)
{
  static uint8_t seq = 0;
  rf_pad_input_t in;

  if (data == NULL)
    return BT_GATT_ITER_STOP;
  if (params->value_handle == h_battery)
  {
    if (length >= 1)
      batterySet(((const uint8_t *)data)[0]);
    return BT_GATT_ITER_CONTINUE;
  }
  if (length < PAD_REPORT_LEN)
    return BT_GATT_ITER_CONTINUE;

  reportParse(data, &in);
  in.seq = ++seq;
  while (k_msgq_put(&q_input, &in, K_NO_WAIT) != 0)       // 앱이 오래 멈췄다 — 오래된 것부터 버린다
  {
    rf_pad_input_t old;
    k_msgq_get(&q_input, &old, K_NO_WAIT);
    input_drop++;
  }
  k_event_post(&evt, EVT_INPUT);
  return BT_GATT_ITER_CONTINUE;
}

static uint16_t chrcFind(uint16_t uuid)
{
  for (int i = 0; i < chrc_cnt; i++)
  {
    if (chrc[i].uuid == uuid)
      return chrc[i].handle;
  }
  return 0;
}

// 디스크립터가 딸린 특성 = 핸들이 바로 앞인 특성
static const attr_t *chrcOf(uint16_t handle)
{
  const attr_t *ret = NULL;

  for (int i = 0; i < chrc_cnt; i++)
  {
    if (chrc[i].handle < handle && (ret == NULL || chrc[i].handle > ret->handle))
      ret = &chrc[i];
  }
  return ret;
}

static bool subscribe(uint16_t h_val, uint16_t h_ccc)
{
  struct bt_gatt_subscribe_params *p = &p_sub[sub_cnt];
  int err;

  if (sub_cnt >= PAD_SUB_MAX)
    return false;
  memset(p, 0, sizeof(*p));
  p->notify       = notifyCb;
  p->value        = BT_GATT_CCC_NOTIFY;
  p->value_handle = h_val;
  p->ccc_handle   = h_ccc;
  atomic_set_bit(p->flags, BT_GATT_SUBSCRIBE_FLAG_VOLATILE);        // 끊기면 구독을 잊는다 — 다음 연결에서 새로 한다
  err = bt_gatt_subscribe(p_conn, p);
  if (err && err != -EALREADY)
  {
    logPrintf("[E_] pad : subscribe %d : %d\n", h_val, err);
    return false;
  }
  sub_cnt++;
  return true;
}

// 암호화된 뒤: 입력 보고서를 골라 구독하고 깨운다
static bool padOpen(void)
{
  uint16_t h_input = 0, h_ctrl, h_map;

  chrc_cnt = desc_cnt = sub_cnt = 0;
  if (!gattDiscover(BT_GATT_DISCOVER_CHARACTERISTIC) || !gattDiscover(BT_GATT_DISCOVER_DESCRIPTOR))
    return false;
  h_battery = chrcFind(BT_UUID_BAS_BATTERY_LEVEL_VAL);
  h_ctrl    = chrcFind(BT_UUID_HIDS_CTRL_POINT_VAL);
  h_map     = chrcFind(BT_UUID_HIDS_REPORT_MAP_VAL);

  for (int i = 0; i < desc_cnt; i++)
  {
    const attr_t *c = chrcOf(desc[i].handle);

    if (c == NULL || desc[i].uuid != BT_UUID_HIDS_REPORT_REF_VAL || c->uuid != BT_UUID_HIDS_REPORT_VAL)
      continue;
    if (!gattRead(desc[i].handle))
      return false;
    logPrintf("[  ] pad : report handle %d, id %d, type %d\n", c->handle, gatt_buf[0], gatt_buf[1]);
    if (gatt_buf[1] == 1 && h_input == 0)       // 종류 1 = 입력
      h_input = c->handle;
  }
  if (h_input == 0)
  {
    logPrintf("[E_] pad : no input report (%d chrc, %d desc)\n", chrc_cnt, desc_cnt);
    return false;
  }
  for (int i = 0; i < desc_cnt; i++)
  {
    const attr_t *c = chrcOf(desc[i].handle);

    if (c != NULL && desc[i].uuid == BT_UUID_GATT_CCC_VAL && (c->handle == h_input || c->handle == h_battery))
    {
      if (!subscribe(c->handle, desc[i].handle) && c->handle == h_input)
        return false;
    }
  }

  // Report Map 을 끝까지 읽어야 패드가 붙은 것으로 본다 (표시등이 멈춘다). 그 뒤 깨우기
  if (h_map != 0 && !gattRead(h_map))
    return false;
  if (h_ctrl != 0)
  {
    static const uint8_t suspend = 0, resume = 1;

    bt_gatt_write_without_response(p_conn, h_ctrl, &suspend, 1, false);
    delay(50);
    bt_gatt_write_without_response(p_conn, h_ctrl, &resume, 1, false);
  }
  if (h_battery != 0 && gattRead(h_battery) && gatt_len >= 1)
    batterySet(gatt_buf[0]);
  return is_link;
}


//-- 연결 · 정리 (pad 스레드)
//
static void connRelease(void)
{
  if (p_conn != NULL)
  {
    bt_conn_unref(p_conn);
    p_conn = NULL;
  }
  is_link = false;
  k_msgq_purge(&q_input);
}

static void connDrop(uint8_t reason)
{
  if (p_conn == NULL)
    return;
  k_event_clear(&evt, EVT_CONN);
  if (bt_conn_disconnect(p_conn, reason) == 0 && is_link)
    k_event_wait(&evt, EVT_CONN, false, K_MSEC(2000));
  k_event_clear(&evt, EVT_CONN | EVT_SEC);
  connRelease();
}

static bool padConnect(void)
{
  static const struct bt_le_conn_param param = {.interval_min = 12, .interval_max = 12, .latency = 0, .timeout = 200};    // 15 ms, 2 초
  char str[BT_ADDR_LE_STR_LEN];
  int  err;

  bt_le_scan_stop();
  bt_addr_le_to_str(&found_addr, str, sizeof(str));
  logPrintf("[  ] pad : found %s '%s' %d dBm\n", str, found_name, found_rssi);
  stateSet(RF_PAD_CONNECTING);

  k_event_clear(&evt, EVT_CONN | EVT_SEC);
  err = bt_conn_le_create(&found_addr, BT_CONN_LE_CREATE_CONN, &param, &p_conn);
  if (err)
  {
    logPrintf("[E_] pad : create %d\n", err);
    p_conn = NULL;
    return false;
  }
  k_event_wait(&evt, EVT_CONN, false, K_MSEC(5000));
  if (!is_link)
  {
    logPrintf("[E_] pad : connect 0x%02X\n", conn_err);
    connDrop(BT_HCI_ERR_REMOTE_USER_TERM_CONN);
    return false;
  }
  k_event_clear(&evt, EVT_CONN);

  err = bt_conn_set_security(p_conn, BT_SECURITY_L2);
  if (err == 0)
    err = k_event_wait(&evt, EVT_SEC | EVT_CONN, false, K_MSEC(10000)) & EVT_SEC ? sec_err : -ETIMEDOUT;
  if (err)
  {
    logPrintf("[E_] pad : security %d\n", err);
    // 패드가 우리를 잊었다 (다른 기기에 등록됨). 이쪽 등록도 지워야 다시 등록할 수 있다
    if (err == BT_SECURITY_ERR_PIN_OR_KEY_MISSING)
      bt_unpair(BT_ID_DEFAULT, &found_addr);
    connDrop(BT_HCI_ERR_AUTH_FAIL);
    return false;
  }
  if (!padOpen())
  {
    logPrintf("[E_] pad : open\n");
    connDrop(BT_HCI_ERR_REMOTE_USER_TERM_CONN);
    return false;
  }

  bondCount();
  k_mutex_lock(&mutex_state, K_FOREVER);
  pad.rssi = found_rssi;
  if (found_name[0] != 0)
    strcpy(pad.name, found_name);
  else if (pad.name[0] == 0)
    strcpy(pad.name, "Xbox");
  k_mutex_unlock(&mutex_state);
  stateSet(RF_PAD_CONNECTED);
  logPrintf("[OK] pad : connected\n");
  return true;
}

static void rssiUpdate(void)
{
  struct bt_hci_cp_read_rssi *cp;
  struct net_buf             *buf, *rsp = NULL;
  uint16_t                    handle;
  int8_t                      rssi, diff;

  if (bt_hci_get_conn_handle(p_conn, &handle) != 0 || (buf = bt_hci_cmd_alloc(K_MSEC(10))) == NULL)
    return;
  cp         = net_buf_add(buf, sizeof(*cp));
  cp->handle = sys_cpu_to_le16(handle);
  if (bt_hci_cmd_send_sync(BT_HCI_OP_READ_RSSI, buf, &rsp) != 0 || rsp == NULL)
    return;
  rssi = ((struct bt_hci_rp_read_rssi *)rsp->data)->rssi;
  net_buf_unref(rsp);

  // 튀는 값을 누른다. 3 dB 넘게 변했을 때만 알린다
  static int8_t sent = 0;
  k_mutex_lock(&mutex_state, K_FOREVER);
  pad.rssi = (int8_t)((pad.rssi * 3 + rssi) / 4);
  diff     = pad.rssi - sent;
  if (diff > 3 || diff < -3)
    sent = pad.rssi;
  k_mutex_unlock(&mutex_state);
  if (diff > 3 || diff < -3)
    stateSend();
}

static uint8_t batReadCb(struct bt_conn *conn, uint8_t err, struct bt_gatt_read_params *params, const void *data, uint16_t length)
{
  if (err == 0 && data != NULL && length >= 1)
    batterySet(((const uint8_t *)data)[0]);
  return BT_GATT_ITER_STOP;
}

// 입력을 막지 않게 답을 기다리지 않는다
static void batteryRead(void)
{
  if (h_battery == 0)
    return;
  memset(&p_read_bat, 0, sizeof(p_read_bat));
  p_read_bat.func          = batReadCb;
  p_read_bat.handle_count  = 1;
  p_read_bat.single.handle = h_battery;
  bt_gatt_read(p_conn, &p_read_bat);
}


//-- 앱의 부탁
//
bool padCommand(uint16_t cmd, const uint8_t *p_data, uint32_t length)
{
  req_t req = {.cmd = cmd};

  if (length > 0)
    memcpy(req.arg, p_data, MIN(length, sizeof(req.arg)));
  if (cmd == RF_CMD_RADIO && length < 1)
    return false;
  if (cmd == RF_CMD_PAD_SCAN && (length < 1 || req.arg[0] > RF_PAD_SCAN_NEW))
    return false;
  if (cmd == RF_CMD_RADIO)
    is_radio = req.arg[0] != 0;                 // 바로 뒤에 오는 PAD_SCAN 을 받도록 먼저 세운다
  else if (!is_radio)
    return false;
  if (k_msgq_put(&q_req, &req, K_NO_WAIT) != 0)
    return false;
  k_event_post(&evt, EVT_CMD);
  return true;
}

static bool radioOn(void)
{
  if (is_enabled)
    return true;
  if (!bleEnable())
    return false;
  bt_le_scan_cb_register(&scan_cb);
  is_enabled = true;
  logPrintf("[OK] pad : on, bonds %d\n", bondCount());
  return true;
}

static void reqProcess(const req_t *req)
{
  uint8_t sec = req->arg[1] ? req->arg[1] : RF_PAD_FIND_SEC;

  switch (req->cmd)
  {
    case RF_CMD_RADIO:
      if (req->arg[0] == 0)
      {
        if (is_enabled)
        {
          scanStop();
          scan_mode = RF_PAD_SCAN_OFF;
          connDrop(BT_HCI_ERR_REMOTE_USER_TERM_CONN);
        }
        stateSet(RF_PAD_OFF);
      }
      else if (radioOn() && p_conn == NULL)
      {
        scanStart(RF_PAD_SCAN_BONDED, RF_PAD_FIND_SEC);
      }
      break;

    case RF_CMD_PAD_SCAN:
      if (!is_enabled || (p_conn != NULL && req->arg[0] != RF_PAD_SCAN_NEW))
        break;
      connDrop(BT_HCI_ERR_REMOTE_USER_TERM_CONN);           // 새 패드로 바꾼다
      scanStart(req->arg[0], sec);
      break;

    case RF_CMD_PAD_DISC:
      if (!is_enabled)
        break;
      connDrop(BT_HCI_ERR_REMOTE_USER_TERM_CONN);
      scanStart(RF_PAD_SCAN_OFF, 0);
      break;

    case RF_CMD_PAD_CLEAR:
      if (!is_enabled)
        break;
      connDrop(BT_HCI_ERR_REMOTE_USER_TERM_CONN);
      bt_unpair(BT_ID_DEFAULT, NULL);
      bondCount();
      k_mutex_lock(&mutex_state, K_FOREVER);
      pad.name[0] = 0;
      k_mutex_unlock(&mutex_state);
      scanStart(RF_PAD_SCAN_OFF, 0);
      stateSend();
      break;

    default:
      break;
  }
}

static bool padModuleInit(void)
{
  memset(&pad, 0, sizeof(pad));
  pad.battery = -1;
  k_thread_create(&pad_thread, pad_stack, K_THREAD_STACK_SIZEOF(pad_stack), padThread, NULL, NULL, NULL,
                  _HW_DEF_THREAD_PAD_PRI, 0, K_NO_WAIT);
  k_thread_name_set(&pad_thread, "pad");
  return true;
}

static void padThread(void *a, void *b, void *c)
{
  rf_pad_input_t last;
  int64_t        t_send = 0, t_rssi = 0, t_bat = 0;

  moduleIsReady();
  while (1)
  {
    bool     is_conn = pad.state == RF_PAD_CONNECTED;
    uint32_t got     = k_event_wait(&evt, EVT_ALL, false,
                                    is_conn ? K_MSEC(RF_PAD_REPEAT_MS) : is_scan ? K_MSEC(500) : K_FOREVER);
    req_t    req;

    k_event_clear(&evt, got);
    while (k_msgq_get(&q_req, &req, K_NO_WAIT) == 0)
      reqProcess(&req);

    if ((got & EVT_FOUND) && scan_mode != RF_PAD_SCAN_OFF && p_conn == NULL)
    {
      if (padConnect())
      {
        scan_mode = RF_PAD_SCAN_OFF;
        memset(&last, 0, sizeof(last));
        t_send = 0;
        t_rssi = t_bat = k_uptime_get();
      }
      else if (is_radio)
      {
        delay(300);                             // 앞 연결이 정리될 시간
        scanStart(scan_mode, 0);                // 남은 시간 동안 다시
      }
      continue;
    }

    if (pad.state == RF_PAD_CONNECTED && !is_link)
    {
      logPrintf("[  ] pad : disconnected 0x%02X\n", conn_err);
      connRelease();
      if (is_radio)
        scanStart(RF_PAD_SCAN_BONDED, RF_PAD_FIND_SEC);
      continue;
    }

    if (pad.state == RF_PAD_CONNECTED)
    {
      int64_t now = k_uptime_get();

      while (k_msgq_get(&q_input, &last, K_NO_WAIT) == 0)
      {
        linkSendEvent(RF_EVT_PAD_INPUT, &last, sizeof(last));
        t_send = now;
      }
      if (now - t_send >= RF_PAD_REPEAT_MS)
      {
        linkSendEvent(RF_EVT_PAD_INPUT, &last, sizeof(last));
        t_send = now;
      }
      if (now - t_rssi >= PAD_RSSI_MS)
      {
        t_rssi = now;
        rssiUpdate();
      }
      if (now - t_bat >= PAD_BATTERY_MS)
      {
        t_bat = now;
        batteryRead();
      }
    }
    else if (is_scan && k_uptime_get() >= scan_end)
    {
      logPrintf("[  ] pad : not found, rest\n");
      scanStart(RF_PAD_SCAN_OFF, 0);
    }
  }
}
