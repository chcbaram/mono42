#include "service/peer/peer.h"
#include "service/ble/ble.h"
#include "service/link/link.h"
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/bluetooth/gatt.h>
#include <zephyr/bluetooth/uuid.h>
#include <zephyr/sys/ring_buffer.h>
#include <zephyr/sys/byteorder.h>

/*
 * 두 기기가 같은 GATT 특성 하나 (쓰기) 를 갖고, 서로 상대의 것에 쓴다 (write without response).
 * notify 를 쓰지 않아 양쪽 코드가 같다. 쓰기의 첫 바이트는 종류 : HELLO (나는 받을 준비가 됐다) · DATA
 *
 *   붙음 → 상대의 특성을 찾는다 → HELLO 를 보낸다 → 상대의 HELLO 도 받았으면 열림
 *
 * 방 광고는 패킷 하나에 다 담는다 (31 B) : 제조사 자료 [FF FF]["M42P"][info 12] + 짧은 이름. 서비스 UUID 가 없어
 * studio 의 찾기에는 나오지 않는다. 0xFFFF 는 정해진 회사 번호가 없을 때 쓰는 값이다.
 *
 * 일은 peer 스레드 하나가 한다. BLE 콜백 · link 스레드는 담고 깨우기만 한다.
 */
#define PEER_RING_LEN       4096              // [길이 u8][자료] 를 이어 담는다
#define PEER_INTERVAL       6                 // × 1.25 = 7.5 ms (BLE 의 가장 짧은 값)
#define PEER_TIMEOUT        200               // × 10 = 2 초 소식이 없으면 끊긴 것
#define PEER_RSSI_MS        2000
#define PEER_OPEN_MS        3000              // 붙은 뒤 이 안에 열리지 않으면 끊는다
#define PEER_FOUND_MAX      8
#define PEER_HELLO          0
#define PEER_DATA           1

BUILD_ASSERT(sizeof(rf_peer_host_t) == 18);
BUILD_ASSERT(sizeof(rf_peer_found_t) == 26);
BUILD_ASSERT(1 + RF_PEER_CHUNK <= RF_LINK_CHUNK);

#define UUID_PEER(n)        BT_UUID_128_ENCODE(0x6d6f6e6f, 0x3432, 0x4c4b, 0x8000, 0x35a7c10e0010 + (n))

typedef struct
{
  uint16_t cmd;
  uint8_t  data[sizeof(rf_peer_host_t)];
} peer_req_t;

typedef struct
{
  uint8_t  addr[7];
  int64_t  t_ms;
} found_t;

static bool peerModuleInit(void);
static void peerThread(void *a, void *b, void *c);
static ssize_t onWrite(struct bt_conn *conn, const struct bt_gatt_attr *attr, const void *buf, uint16_t len, uint16_t offset, uint8_t flags);

MODULE_DEF(peer)
{
  .name     = "peer",
  .priority = MODULE_PRI_NORMAL,
  .init     = peerModuleInit,
};

static K_THREAD_STACK_DEFINE(peer_stack, _HW_DEF_THREAD_PEER_STACK);
static struct k_thread peer_thread;
static K_SEM_DEFINE(sem, 0, 1);
K_MSGQ_DEFINE(req_q, sizeof(peer_req_t), 4, 4);
K_MSGQ_DEFINE(found_q, sizeof(rf_peer_found_t), 8, 4);
RING_BUF_DECLARE(peer_tx_ring, PEER_RING_LEN);
RING_BUF_DECLARE(peer_rx_ring, PEER_RING_LEN);
static struct k_spinlock lock;                  // 두 링버퍼 · 누적 값

static struct bt_conn   *p_conn     = NULL;     // peer 스레드가 놓는다. 콜백은 견주기만
static volatile bool     is_host    = false;    // 방을 만들었다 — 다음에 붙는 peripheral 연결은 내 것
static volatile bool     is_join    = false;
static volatile uint8_t  state      = RF_LINK_OFF;
static volatile bool     is_up      = false;    // 붙었다 (콜백이 바꾼다)
static volatile bool     is_down    = false;    // 끊겼다 · 붙지 못했다 (콜백 → 스레드)
static volatile bool     is_new     = false;    // 갓 붙었다
static volatile bool     is_state   = false;    // LINK_STATE 를 보낸다
static volatile bool     is_hello   = false;    // 상대의 HELLO 를 받았다
static volatile uint16_t tx_handle  = 0;        // 상대 특성
static volatile uint8_t  reason     = 0;
static volatile int8_t   rssi       = 0;
static uint32_t          taken      = 0;
static uint32_t          rx_bytes   = 0;
static uint32_t          rx_lost    = 0;
static uint32_t          tx_lost    = 0;

static const struct bt_uuid_128 uuid_svc = BT_UUID_INIT_128(UUID_PEER(1));
static const struct bt_uuid_128 uuid_rx  = BT_UUID_INIT_128(UUID_PEER(2));

BT_GATT_SERVICE_DEFINE(peer_svc,
  BT_GATT_PRIMARY_SERVICE(&uuid_svc),
  BT_GATT_CHARACTERISTIC(&uuid_rx.uuid, BT_GATT_CHRC_WRITE_WITHOUT_RESP, BT_GATT_PERM_WRITE, NULL, onWrite, NULL),
);

static uint8_t mfg[2 + 4 + 12] = {0xFF, 0xFF, 'M', '4', '2', 'P'};




void peerGetState(rf_link_state_t *p_state)
{
  struct bt_conn_info info;

  memset(p_state, 0, sizeof(*p_state));
  p_state->conn   = RF_LINK_PEER;
  p_state->state  = state;
  p_state->reason = reason;
  if (is_up && p_conn != NULL && bt_conn_get_info(p_conn, &info) == 0)
  {
    p_state->mtu      = bt_gatt_get_mtu(p_conn);
    p_state->rssi     = rssi;
    p_state->interval = info.le.interval;
    p_state->tx_phy   = info.le.phy->tx_phy;
    p_state->rx_phy   = info.le.phy->rx_phy;
    p_state->tx_len   = info.le.data_len->tx_max_len;
    p_state->rx_len   = info.le.data_len->rx_max_len;
  }
  p_state->taken    = taken;
  p_state->rx_bytes = rx_bytes;
  p_state->rx_lost  = rx_lost + tx_lost;
}

bool peerIsConn(struct bt_conn *conn)
{
  struct bt_conn_info info;

  if (conn == p_conn)
    return true;
  if ((!is_host && !is_join) || bt_conn_get_info(conn, &info) != 0)
    return false;
  return info.role == BT_CONN_ROLE_PERIPHERAL ? is_host : is_join;
}

static void stateSet(uint8_t st)
{
  state    = st;
  is_state = true;
  k_sem_give(&sem);
}

// 메시지 하나를 링에. 자리가 없으면 버리고 false
static bool msgPut(struct ring_buf *p_ring, const uint8_t *p_data, uint32_t length)
{
  uint8_t          n   = (uint8_t)length;
  k_spinlock_key_t key = k_spin_lock(&lock);
  bool             ok  = ring_buf_space_get(p_ring) >= length + 1;

  if (ok)
  {
    ring_buf_put(p_ring, &n, 1);
    ring_buf_put(p_ring, p_data, length);
  }
  k_spin_unlock(&lock, key);
  return ok;
}

static uint32_t msgGet(struct ring_buf *p_ring, uint8_t *p_data)
{
  uint8_t          n   = 0;
  k_spinlock_key_t key = k_spin_lock(&lock);

  if (ring_buf_get(p_ring, &n, 1) == 1)
    ring_buf_get(p_ring, p_data, n);
  k_spin_unlock(&lock, key);
  return n;
}


//-- BLE 콜백 — 기다리지 않는다
//
static ssize_t onWrite(struct bt_conn *conn, const struct bt_gatt_attr *attr, const void *buf, uint16_t len, uint16_t offset, uint8_t flags)
{
  const uint8_t *p = buf;

  if (len < 1 || !peerIsConn(conn))
    return len;
  if (p[0] == PEER_HELLO)
  {
    is_hello = true;
  }
  else if (p[0] == PEER_DATA && len >= 2 && len <= 1 + RF_PEER_CHUNK)
  {
    rx_bytes += len - 1;
    if (!msgPut(&peer_rx_ring, &p[1], len - 1))
      rx_lost += len - 1;
  }
  k_sem_give(&sem);
  return len;
}

static void onConnected(struct bt_conn *conn, uint8_t err)
{
  if (!peerIsConn(conn))
    return;
  if (err)
  {
    reason  = err;
    is_down = true;
  }
  else
  {
    if (p_conn == NULL)                         // 방 주인. 들어간 쪽은 create 가 이미 넣었다
      p_conn = bt_conn_ref(conn);
    is_up  = true;
    is_new = true;
  }
  k_sem_give(&sem);
}

static void onDisconnected(struct bt_conn *conn, uint8_t err)
{
  if (conn != p_conn)
    return;
  reason  = err;
  is_up   = false;
  is_down = true;
  k_sem_give(&sem);
}

// 상대 (peripheral) 가 PC 용 기본 값 (15 ms) 을 부탁한다. 게임 버튼은 짧게 둔다
static bool onParamReq(struct bt_conn *conn, struct bt_le_conn_param *param)
{
  if (conn == p_conn)
  {
    param->interval_min = PEER_INTERVAL;
    param->interval_max = PEER_INTERVAL;
    param->latency      = 0;
    param->timeout      = PEER_TIMEOUT;
  }
  return true;
}

static void onParam(struct bt_conn *conn, uint16_t interval, uint16_t latency, uint16_t timeout)
{
  if (conn == p_conn)
    stateSet(state);
}

static void onPhy(struct bt_conn *conn, struct bt_conn_le_phy_info *info)
{
  if (conn == p_conn)
    stateSet(state);
}

BT_CONN_CB_DEFINE(peer_conn_cb) = {
  .connected        = onConnected,
  .disconnected     = onDisconnected,
  .le_param_req     = onParamReq,
  .le_param_updated = onParam,
  .le_phy_updated   = onPhy,
};

typedef struct
{
  bool           ok;
  rf_peer_host_t host;
} parse_t;

static bool adParse(struct bt_data *data, void *arg)
{
  parse_t *p = arg;

  if (data->type == BT_DATA_MANUFACTURER_DATA && data->data_len == sizeof(mfg) && memcmp(data->data, mfg, 6) == 0)
  {
    memcpy(p->host.info, &data->data[6], sizeof(p->host.info));
    p->ok = true;
  }
  if (data->type == BT_DATA_NAME_SHORTENED)
    memcpy(p->host.name, data->data, MIN(data->data_len, sizeof(p->host.name)));
  return true;
}

static void scanRecv(const struct bt_le_scan_recv_info *info, struct net_buf_simple *ad)
{
  parse_t         ps = {0};
  rf_peer_found_t f;

  if (state != RF_LINK_SCAN)
    return;
  bt_data_parse(ad, adParse, &ps);
  if (!ps.ok)
    return;
  f.addr[0] = info->addr->type;
  memcpy(&f.addr[1], info->addr->a.val, 6);
  f.rssi = info->rssi;
  f.host = ps.host;
  if (k_msgq_put(&found_q, &f, K_NO_WAIT) == 0)
    k_sem_give(&sem);
}

static struct bt_le_scan_cb scan_cb = {.recv = scanRecv};

static uint8_t onDiscover(struct bt_conn *conn, const struct bt_gatt_attr *attr, struct bt_gatt_discover_params *params)
{
  if (attr != NULL)
    tx_handle = ((const struct bt_gatt_chrc *)attr->user_data)->value_handle;
  k_sem_give(&sem);
  return BT_GATT_ITER_STOP;
}

static void onMtu(struct bt_conn *conn, uint8_t err, struct bt_gatt_exchange_params *params)
{
  if (conn == p_conn)
    stateSet(state);
}


//-- 앱의 부탁 (link 스레드)
//
bool peerCommand(uint16_t cmd, const uint8_t *p_data, uint32_t length)
{
  static const struct { uint16_t cmd; uint8_t len; } tbl[] = {
    {RF_CMD_LINK_SCAN, 1}, {RF_CMD_LINK_OPEN, 7}, {RF_CMD_LINK_CLOSE, 0}, {RF_CMD_LINK_HOST, sizeof(rf_peer_host_t)}};
  peer_req_t req = {.cmd = cmd};

  for (uint32_t i = 0; i < ARRAY_SIZE(tbl); i++)
  {
    if (tbl[i].cmd == cmd && length < tbl[i].len)
      return false;
  }
  memcpy(req.data, p_data, MIN(length, sizeof(req.data)));
  if (k_msgq_put(&req_q, &req, K_NO_WAIT) != 0)
    return false;
  k_sem_give(&sem);
  return true;
}

void peerWrite(const uint8_t *p_data, uint32_t length)
{
  if (length < 1 || length > RF_PEER_CHUNK)
    return;
  if (state != RF_LINK_OPEN || !msgPut(&peer_tx_ring, p_data, length))
    tx_lost += length;
  k_sem_give(&sem);
}


//-- 스레드
//
static void ringClear(void)
{
  k_spinlock_key_t key = k_spin_lock(&lock);

  ring_buf_reset(&peer_tx_ring);
  ring_buf_reset(&peer_rx_ring);
  k_spin_unlock(&lock, key);
}

// 하던 것을 모두 그만둔다. 연결이 있으면 끊고 끊길 때까지 기다린다
static void peerStop(void)
{
  if (!bleIsEnabled())
    return;
  if (state == RF_LINK_SCAN)
    bt_le_scan_stop();
  if (state == RF_LINK_ADV)
    bt_le_adv_stop();
  if (p_conn != NULL)
  {
    bt_conn_disconnect(p_conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
    for (int i = 0; i < 100 && !is_down; i++)
      k_msleep(10);
    bt_conn_unref(p_conn);
    p_conn = NULL;
  }
  is_host = is_join = is_up = is_new = is_down = is_hello = false;
  tx_handle = 0;
  rssi      = 0;
  ringClear();
  stateSet(RF_LINK_OFF);
}

static void hostStart(const rf_peer_host_t *p_host)
{
  uint8_t        n    = strnlen(p_host->name, sizeof(p_host->name));
  struct bt_data ad[] = {
    BT_DATA_BYTES(BT_DATA_FLAGS, BT_LE_AD_GENERAL | BT_LE_AD_NO_BREDR),
    BT_DATA(BT_DATA_MANUFACTURER_DATA, mfg, sizeof(mfg)),
    BT_DATA(BT_DATA_NAME_SHORTENED, p_host->name, n),
  };
  int err = -EALREADY;

  memcpy(&mfg[6], p_host->info, sizeof(p_host->info));
  is_host = true;
  for (int i = 0; i < 20 && err != 0; i++)      // PC 쪽 광고가 꺼지는 중일 수 있다
  {
    err = bt_le_adv_start(BT_LE_ADV_CONN_FAST_1, ad, ARRAY_SIZE(ad), NULL, 0);
    if (err)
      k_msleep(20);
  }
  if (err)
  {
    logPrintf("[E_] peer : adv %d\n", err);
    is_host = false;
  }
  stateSet(err ? RF_LINK_OFF : RF_LINK_ADV);
}

static void scanStart(void)
{
  static const struct bt_le_scan_param param = {
    .type = BT_LE_SCAN_TYPE_PASSIVE, .options = BT_LE_SCAN_OPT_NONE,
    .interval = BT_GAP_SCAN_FAST_INTERVAL, .window = BT_GAP_SCAN_FAST_WINDOW};
  int err;

  k_msgq_purge(&found_q);
  state = RF_LINK_SCAN;
  err   = bt_le_scan_start(&param, NULL);
  if (err)
    logPrintf("[E_] peer : scan %d\n", err);
  stateSet(err ? RF_LINK_OFF : RF_LINK_SCAN);
}

static void joinStart(const uint8_t *p_addr)
{
  static const struct bt_le_conn_param param = {
    .interval_min = PEER_INTERVAL, .interval_max = PEER_INTERVAL, .latency = 0, .timeout = PEER_TIMEOUT};
  bt_addr_le_t addr;
  int err;

  addr.type = p_addr[0];
  memcpy(addr.a.val, &p_addr[1], 6);
  is_join = true;
  err = bt_conn_le_create(&addr, BT_CONN_LE_CREATE_CONN, &param, &p_conn);
  if (err)
  {
    logPrintf("[E_] peer : create %d\n", err);
    p_conn  = NULL;
    is_join = false;
  }
  stateSet(err ? RF_LINK_OFF : RF_LINK_JOIN);
}

static void reqProcess(const peer_req_t *p_req)
{
  bool is_start = p_req->cmd == RF_CMD_LINK_HOST || p_req->cmd == RF_CMD_LINK_OPEN || (p_req->cmd == RF_CMD_LINK_SCAN && p_req->data[0]);

  if (is_start && !bleEnable())
    return;
  peerStop();
  reason = 0;
  if (!is_start)
    return;
  if (p_req->cmd == RF_CMD_LINK_HOST)
    hostStart((const rf_peer_host_t *)p_req->data);
  else if (p_req->cmd == RF_CMD_LINK_OPEN)
    joinStart(p_req->data);
  else
    scanStart();
}

// 갓 붙었다 : 속도를 올리고 상대의 특성을 찾는다
static void connSetup(void)
{
  static struct bt_gatt_discover_params  disc;
  static struct bt_gatt_exchange_params  mtu;
  int err;

  if (is_join)
  {
    bt_conn_le_phy_update(p_conn, BT_CONN_LE_PHY_PARAM_2M);
    bt_conn_le_data_len_update(p_conn, BT_LE_DATA_LEN_PARAM_MAX);
    mtu.func = onMtu;
    bt_gatt_exchange_mtu(p_conn, &mtu);
  }
  disc.uuid         = &uuid_rx.uuid;
  disc.func         = onDiscover;
  disc.start_handle = BT_ATT_FIRST_ATTRIBUTE_HANDLE;
  disc.end_handle   = BT_ATT_LAST_ATTRIBUTE_HANDLE;
  disc.type         = BT_GATT_DISCOVER_CHARACTERISTIC;
  err = bt_gatt_discover(p_conn, &disc);
  if (err)
    logPrintf("[E_] peer : discover %d\n", err);
  stateSet(RF_LINK_CONNECTED);
}

static void foundFlush(void)
{
  static found_t  tbl[PEER_FOUND_MAX];
  rf_peer_found_t f;

  while (k_msgq_get(&found_q, &f, K_NO_WAIT) == 0)
  {
    int64_t now = k_uptime_get();
    int     idx = 0;                            // 없으면 가장 오래된 칸

    for (int i = 0; i < PEER_FOUND_MAX; i++)
    {
      if (memcmp(tbl[i].addr, f.addr, sizeof(f.addr)) == 0)
      {
        idx = i;
        break;
      }
      if (tbl[i].t_ms < tbl[idx].t_ms)
        idx = i;
    }
    if (memcmp(tbl[idx].addr, f.addr, sizeof(f.addr)) == 0 && tbl[idx].t_ms != 0 && now - tbl[idx].t_ms < RF_PEER_FOUND_MS)
      continue;
    memcpy(tbl[idx].addr, f.addr, sizeof(f.addr));
    tbl[idx].t_ms = now;
    linkSendEvent(RF_EVT_LINK_FOUND, &f, sizeof(f));
  }
}

static void rssiUpdate(void)
{
  static int64_t t_pre = 0;
  int8_t         v;

  if (k_uptime_get() - t_pre < PEER_RSSI_MS)
    return;
  t_pre = k_uptime_get();
  if (bleGetRssi(p_conn, &v))
  {
    int8_t avg = rssi == 0 ? v : (rssi * 3 + v) / 4;
    bool   ev  = rssi == 0;

    rssi = avg;
    if (ev)
      stateSet(state);
  }
}

static void peerThread(void *a, void *b, void *c)
{
  static uint8_t buf[1 + RF_LINK_CHUNK];
  peer_req_t     req;
  bool           is_sent = false;               // HELLO 를 보냈다
  int64_t        t_conn  = 0;

  moduleIsReady();
  bt_le_scan_cb_register(&scan_cb);
  while (1)
  {
    k_sem_take(&sem, state == RF_LINK_OFF || state == RF_LINK_SCAN || state == RF_LINK_ADV ? K_FOREVER : K_MSEC(500));

    while (k_msgq_get(&req_q, &req, K_NO_WAIT) == 0)
      reqProcess(&req);
    foundFlush();

    if (is_down)
    {
      logPrintf("[  ] peer : down 0x%02X\n", reason);
      peerStop();
    }
    if (is_new)
    {
      is_new  = false;
      is_sent = false;
      t_conn  = k_uptime_get();
      connSetup();
    }
    if (is_up && tx_handle != 0 && !is_sent)
    {
      buf[0]  = PEER_HELLO;
      is_sent = bt_gatt_write_without_response(p_conn, tx_handle, buf, 1, false) == 0;
    }
    if (is_up && state == RF_LINK_CONNECTED)
    {
      if (is_sent && is_hello)
        stateSet(RF_LINK_OPEN);
      else if (k_uptime_get() - t_conn > PEER_OPEN_MS)
        peerStop();
    }
    if (is_state)                               // 자료보다 먼저
    {
      rf_link_state_t st;

      is_state = false;
      peerGetState(&st);
      linkSendEvent(RF_EVT_LINK_STATE, &st, sizeof(st));
    }
    if (state != RF_LINK_OPEN)
      continue;

    for (bool is_busy = true; is_busy && is_up; )
    {
      uint32_t n = msgGet(&peer_rx_ring, &buf[1]);

      is_busy = n > 0;
      if (n > 0)
      {
        buf[0] = RF_LINK_PEER;
        linkSendEvent(RF_CMD_LINK_DATA, buf, 1 + n);
      }
      n = msgGet(&peer_tx_ring, &buf[1]);
      if (n > 0)
      {
        int err;

        is_busy = true;
        buf[0]  = PEER_DATA;
        err     = bt_gatt_write_without_response(p_conn, tx_handle, buf, 1 + n, false);
        if (err)
        {
          tx_lost += n;
          logPrintf("[E_] peer : write %d\n", err);
        }
        taken += n;
      }
    }
    if (is_up)
      rssiUpdate();
  }
}

static bool peerModuleInit(void)
{
  k_thread_create(&peer_thread, peer_stack, K_THREAD_STACK_SIZEOF(peer_stack), peerThread, NULL, NULL, NULL, _HW_DEF_THREAD_PEER_PRI, 0, K_NO_WAIT);
  k_thread_name_set(&peer_thread, "peer");
  return true;
}
