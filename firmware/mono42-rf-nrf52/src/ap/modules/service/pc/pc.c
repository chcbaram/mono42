#include "service/pc/pc.h"
#include "service/ble/ble.h"
#include "service/link/link.h"
#include "service/peer/peer.h"
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/bluetooth/gatt.h>
#include <zephyr/bluetooth/uuid.h>
#include <zephyr/sys/ring_buffer.h>
#include <zephyr/sys/byteorder.h>

/*
 * 스레드 둘
 *   pc_tx : 앱에서 온 것 (또는 시험 자료) → notify. 무선이 막히면 여기서 기다린다
 *   pc_rx : PC 에서 온 것 → UART. 앱이 멈추면 여기서 기다린다
 * 하나로 하면 한쪽이 막힐 때 다른 쪽도 선다. 특성 쓰기 콜백 (BT 스레드) 은 담기만 하고 기다리지 않는다
 *
 * ★ 등록 (암호화) 이 없다. 그래서 앱이 켜라고 할 때만 광고하고, 앱은 부팅 뒤 늘 꺼 둔다 (docs/35-ble.md 4절 보안)
 */
#define PC_BUF_LEN          16384
#define PC_CREDIT_STEP      2048
#define PC_MTU_MIN          23
#define PC_RSSI_MS          2000

BUILD_ASSERT(sizeof(rf_link_state_t) == 28);
BUILD_ASSERT(RF_LINK_CHUNK + 1 <= RF_MAX_DATA);
BUILD_ASSERT(RF_LINK_WINDOW <= PC_BUF_LEN);

#define UUID_PC(n)          BT_UUID_128_ENCODE(0x6d6f6e6f, 0x3432, 0x4c4b, 0x8000, 0x35a7c10e0000 + (n))

static bool pcModuleInit(void);
static void txThread(void *a, void *b, void *c);
static void rxThread(void *a, void *b, void *c);
static ssize_t onWrite(struct bt_conn *conn, const struct bt_gatt_attr *attr, const void *buf, uint16_t len, uint16_t offset, uint8_t flags);
static void onCcc(const struct bt_gatt_attr *attr, uint16_t value);

MODULE_DEF(pc)
{
  .name     = "pc",
  .priority = MODULE_PRI_NORMAL,
  .init     = pcModuleInit,
};

static K_THREAD_STACK_DEFINE(tx_stack, _HW_DEF_THREAD_PC_STACK);
static K_THREAD_STACK_DEFINE(rx_stack, _HW_DEF_THREAD_PC_STACK);
static struct k_thread tx_thread;
static struct k_thread rx_thread;
static K_SEM_DEFINE(sem_tx, 0, 1);
static K_SEM_DEFINE(sem_rx, 0, 1);
static K_MUTEX_DEFINE(mutex_state);
RING_BUF_DECLARE(tx_ring, PC_BUF_LEN);
RING_BUF_DECLARE(rx_ring, PC_BUF_LEN);
static struct k_spinlock lock;                  // 두 링버퍼 · 아래 누적 값

static struct bt_conn   *p_conn     = NULL;     // lock
static volatile bool     is_adv     = false;    // 앱이 광고하라고 했다
static bool              is_adv_on  = false;    // 광고를 켠 것이 pc 다 (pc_tx) — 기기 간 방 (peer) 의 광고를 끄지 않게
static volatile bool     is_sub     = false;    // PC 가 notify 를 켰다
static volatile bool     is_adv_req = false;    // 광고를 다시 시작한다 (pc_tx 에서)
static volatile bool     is_state   = false;    // LINK_STATE 를 보낸다 (pc_tx 에서)
static volatile uint8_t  test_mode  = RF_LINK_TEST_OFF;
static volatile int8_t   rssi       = 0;        // pc_rx 가 재서 고른 값
static volatile bool     is_rssi_new = false;   // 새로 붙었다 — 앞 연결의 평균을 잇지 않는다
static uint32_t          taken      = 0;
static uint32_t          rx_bytes   = 0;
static uint32_t          rx_lost    = 0;
static uint32_t          src_ofs    = 0;        // 시험
static uint32_t          sink_ofs   = 0;
static uint32_t          sink_ack   = 0;
static uint32_t          sink_bad   = 0;

static const struct bt_uuid_128 uuid_svc = BT_UUID_INIT_128(UUID_PC(1));
static const struct bt_uuid_128 uuid_rx  = BT_UUID_INIT_128(UUID_PC(2));
static const struct bt_uuid_128 uuid_tx  = BT_UUID_INIT_128(UUID_PC(3));

BT_GATT_SERVICE_DEFINE(pc_svc,
  BT_GATT_PRIMARY_SERVICE(&uuid_svc),
  BT_GATT_CHARACTERISTIC(&uuid_rx.uuid, BT_GATT_CHRC_WRITE_WITHOUT_RESP, BT_GATT_PERM_WRITE, NULL, onWrite, NULL),
  BT_GATT_CHARACTERISTIC(&uuid_tx.uuid, BT_GATT_CHRC_NOTIFY, BT_GATT_PERM_NONE, NULL, NULL, NULL),
  BT_GATT_CCC(onCcc, BT_GATT_PERM_READ | BT_GATT_PERM_WRITE),
);

static const struct bt_data adv_data[] = {
  BT_DATA_BYTES(BT_DATA_FLAGS, BT_LE_AD_GENERAL | BT_LE_AD_NO_BREDR),
  BT_DATA_BYTES(BT_DATA_UUID128_ALL, UUID_PC(1)),
};
// 제조사 자료 (번호는 정해진 회사가 없을 때의 0xFFFF): "M42A" + MAC 6 B (쓰는 순서).
// macOS 는 앱에 BLE 주소를 알려 주지 않아, 여러 대를 가리려면 기기가 실어 보내야 한다. 방 광고 (peer.c) 는 "M42P"
static uint8_t adv_mfg[2 + 4 + 6] = {0xFF, 0xFF, 'M', '4', '2', 'A'};
static const struct bt_data scan_data[] = {
  BT_DATA(BT_DATA_NAME_COMPLETE, CONFIG_BT_DEVICE_NAME, sizeof(CONFIG_BT_DEVICE_NAME) - 1),
  BT_DATA(BT_DATA_MANUFACTURER_DATA, adv_mfg, sizeof(adv_mfg)),
};




static struct bt_conn *connGet(void)
{
  k_spinlock_key_t key  = k_spin_lock(&lock);
  struct bt_conn  *conn = p_conn ? bt_conn_ref(p_conn) : NULL;

  k_spin_unlock(&lock, key);
  return conn;
}

void pcGetState(rf_link_state_t *p_state)
{
  struct bt_conn     *conn = connGet();
  struct bt_conn_info info;

  memset(p_state, 0, sizeof(*p_state));
  p_state->conn  = RF_LINK_PC;
  p_state->state = conn ? (is_sub ? RF_LINK_OPEN : RF_LINK_CONNECTED) : is_adv ? RF_LINK_ADV : RF_LINK_OFF;
  if (conn)
  {
    p_state->mtu  = bt_gatt_get_mtu(conn);
    p_state->rssi = rssi;
    if (bt_conn_get_info(conn, &info) == 0)
    {
      p_state->interval = info.le.interval;
      p_state->tx_phy   = info.le.phy->tx_phy;
      p_state->rx_phy   = info.le.phy->rx_phy;
      p_state->tx_len   = info.le.data_len->tx_max_len;
      p_state->rx_len   = info.le.data_len->rx_max_len;
    }
    bt_conn_unref(conn);
  }
  p_state->taken    = taken;
  p_state->rx_bytes = rx_bytes;
  p_state->rx_lost  = rx_lost;
}

// 밀린 LINK_STATE 를 보낸다. 자료를 보내기 전에도 부른다 — 앱은 「열림」 을 먼저 알아야 자료를 받는다
static void stateFlush(void)
{
  rf_link_state_t st;

  k_mutex_lock(&mutex_state, K_FOREVER);
  if (is_state)
  {
    is_state = false;
    pcGetState(&st);
    linkSendEvent(RF_EVT_LINK_STATE, &st, sizeof(st));
  }
  k_mutex_unlock(&mutex_state);
}

static void stateNotify(void)
{
  is_state = true;
  k_sem_give(&sem_tx);
}


//-- BLE 콜백 — 기다리지 않는다
//
static ssize_t onWrite(struct bt_conn *conn, const struct bt_gatt_attr *attr, const void *buf, uint16_t len, uint16_t offset, uint8_t flags)
{
  const uint8_t   *p   = buf;
  k_spinlock_key_t key = k_spin_lock(&lock);

  rx_bytes += len;
  switch (test_mode)
  {
    case RF_LINK_TEST_SINK:
      for (uint32_t i = 0; i < len; i++)
        sink_bad += p[i] != RF_LINK_PATTERN(sink_ofs + i);
      sink_ofs += len;
      break;

    case RF_LINK_TEST_ECHO:
      if (ring_buf_space_get(&tx_ring) >= len)
        ring_buf_put(&tx_ring, p, len);
      else
        rx_lost += len;
      break;

    case RF_LINK_TEST_OFF:
      if (ring_buf_space_get(&rx_ring) >= len)
        ring_buf_put(&rx_ring, p, len);
      else
        rx_lost += len;
      break;

    default:
      break;
  }
  k_spin_unlock(&lock, key);
  k_sem_give(test_mode == RF_LINK_TEST_OFF ? &sem_rx : &sem_tx);
  return len;
}

static void onCcc(const struct bt_gatt_attr *attr, uint16_t value)
{
  is_sub = value == BT_GATT_CCC_NOTIFY;
  stateNotify();
}

static bool isMine(struct bt_conn *conn)
{
  struct bt_conn_info info;

  return !peerIsConn(conn) && bt_conn_get_info(conn, &info) == 0 && info.role == BT_CONN_ROLE_PERIPHERAL;
}

static void onConnected(struct bt_conn *conn, uint8_t err)
{
  if (!isMine(conn))
    return;
  if (err)
  {
    is_adv_req = true;
  }
  else
  {
    k_spinlock_key_t key = k_spin_lock(&lock);

    if (p_conn == NULL)
      p_conn = bt_conn_ref(conn);
    rssi        = 0;
    is_rssi_new = true;
    k_spin_unlock(&lock, key);
    k_sem_give(&sem_rx);
  }
  stateNotify();
}

static void onDisconnected(struct bt_conn *conn, uint8_t reason)
{
  struct bt_conn  *old = NULL;
  k_spinlock_key_t key = k_spin_lock(&lock);

  if (conn == p_conn)
  {
    old    = p_conn;
    p_conn = NULL;
    is_sub = false;
  }
  k_spin_unlock(&lock, key);
  if (old == NULL)
    return;
  bt_conn_unref(old);
  logPrintf("[  ] pc : disconnected 0x%02X\n", reason);
  stateNotify();
}

// 연결 객체가 정말 풀린 뒤라야 광고를 다시 시작할 수 있다
static void onRecycled(void)
{
  is_adv_req = true;
  k_sem_give(&sem_tx);
}

static void onParam(struct bt_conn *conn, uint16_t interval, uint16_t latency, uint16_t timeout)
{
  if (isMine(conn))
    stateNotify();
}

static void onPhy(struct bt_conn *conn, struct bt_conn_le_phy_info *info)
{
  if (isMine(conn))
    stateNotify();
}

static void onLen(struct bt_conn *conn, struct bt_conn_le_data_len_info *info)
{
  if (isMine(conn))
    stateNotify();
}

BT_CONN_CB_DEFINE(pc_conn_cb) = {
  .connected           = onConnected,
  .disconnected        = onDisconnected,
  .recycled            = onRecycled,
  .le_param_updated    = onParam,
  .le_phy_updated      = onPhy,
  .le_data_len_updated = onLen,
};


//-- 앱의 부탁 (link 스레드)
//
static void bufClear(void)
{
  k_spinlock_key_t key = k_spin_lock(&lock);

  taken += ring_buf_size_get(&tx_ring);
  ring_buf_reset(&tx_ring);
  ring_buf_reset(&rx_ring);
  src_ofs = sink_ofs = sink_ack = sink_bad = 0;
  k_spin_unlock(&lock, key);
}

bool pcCommand(uint16_t cmd, const uint8_t *p_data, uint32_t length)
{
  if (length < 1)
    return false;

  if (cmd == RF_CMD_LINK_TEST)
  {
    if (p_data[0] > RF_LINK_TEST_ECHO)
      return false;
    test_mode = RF_LINK_TEST_OFF;
    bufClear();
    test_mode = p_data[0];
    k_sem_give(&sem_tx);
    return true;
  }

  is_adv     = p_data[0] != 0;
  is_adv_req = true;
  k_sem_give(&sem_tx);
  return true;
}

void pcWrite(const uint8_t *p_data, uint32_t length)
{
  k_spinlock_key_t key;

  if (length < 2 || p_data[0] != RF_LINK_PC)
    return;
  key = k_spin_lock(&lock);
  if (ring_buf_space_get(&tx_ring) >= length - 1)
    ring_buf_put(&tx_ring, &p_data[1], length - 1);
  else
    taken += length - 1;                        // 창을 지키면 오지 않는다
  k_spin_unlock(&lock, key);
  k_sem_give(&sem_tx);
}


//-- 스레드
//
static void advUpdate(void)
{
  struct bt_conn *conn;
  int err;

  if (!is_adv)
  {
    if (!bleIsEnabled())
      return;
    if (is_adv_on)
      bt_le_adv_stop();
    is_adv_on = false;
    conn = connGet();
    if (conn)
    {
      bt_conn_disconnect(conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
      bt_conn_unref(conn);
    }
    is_state = true;
    return;
  }
  if (!bleEnable())
    return;
  conn = connGet();
  if (conn)
  {
    bt_conn_unref(conn);
    is_state = true;                            // 앱이 다시 물은 것이다 — 지금 상태를 알린다
    return;
  }
  linkGetMac(&adv_mfg[6]);
  err = bt_le_adv_start(BT_LE_ADV_CONN_FAST_1, adv_data, ARRAY_SIZE(adv_data), scan_data, ARRAY_SIZE(scan_data));
  if (err && err != -EALREADY)
    logPrintf("[E_] pc : adv %d\n", err);
  else
    is_adv_on = true;
  is_state = true;
}

// 한 번에 보낼 것을 만든다. 보낼 것이 없으면 0
static uint32_t txMake(uint8_t *buf, uint32_t max)
{
  k_spinlock_key_t key;
  uint32_t         len = 0;

  if (test_mode == RF_LINK_TEST_SRC)
  {
    if (!is_sub)
      return 0;
    for (len = 0; len < max; len++)
      buf[len] = RF_LINK_PATTERN(src_ofs + len);
    src_ofs += len;
    return len;
  }
  key = k_spin_lock(&lock);
  if (test_mode == RF_LINK_TEST_SINK)
  {
    if (sink_ofs - sink_ack >= RF_LINK_ACK)
    {
      sink_ack = sink_ofs;
      sys_put_le32(sink_ofs, &buf[0]);
      sys_put_le32(sink_bad, &buf[4]);
      len = 8;
    }
  }
  else
  {
    len = ring_buf_get(&tx_ring, buf, max);
    if (test_mode == RF_LINK_TEST_OFF)
      taken += len;
  }
  k_spin_unlock(&lock, key);
  return len;
}

static void txThread(void *a, void *b, void *c)
{
  static uint8_t buf[RF_LINK_CHUNK];
  uint32_t       credit = 0;

  moduleIsReady();
  while (1)
  {
    k_sem_take(&sem_tx, K_FOREVER);
    if (is_adv_req)
    {
      is_adv_req = false;
      advUpdate();
    }
    while (1)
    {
      struct bt_conn *conn = connGet();
      uint32_t        max  = conn ? bt_gatt_get_mtu(conn) : PC_MTU_MIN;
      uint32_t        len;

      stateFlush();
      len = txMake(buf, MIN(max - 3, sizeof(buf)));
      if (len > 0 && conn != NULL && is_sub)
      {
        int err = bt_gatt_notify(conn, &pc_svc.attrs[4], buf, len);     // 자리가 날 때까지 기다린다

        if (err && err != -ENOTCONN)
          logPrintf("[E_] pc : notify %d\n", err);
      }
      if (conn)
        bt_conn_unref(conn);

      if (taken - credit >= PC_CREDIT_STEP || (len == 0 && taken != credit))
      {
        uint8_t ev[5] = {RF_LINK_PC};

        credit = taken;
        sys_put_le32(credit, &ev[1]);
        linkSendEvent(RF_EVT_LINK_CREDIT, ev, sizeof(ev));
      }
      if (len == 0 || is_adv_req)
        break;
    }
    if (is_adv_req)
      k_sem_give(&sem_tx);
  }
}

// 받을 것이 없을 때 2 초마다. 튀는 값을 누르고 4 dB 넘게 변했을 때만 알린다
static void rssiUpdate(void)
{
  static int64_t  t_pre = 0;
  static int      avg, sent;
  struct bt_conn *conn;
  int8_t          v;

  if (k_uptime_get() - t_pre < PC_RSSI_MS)
    return;
  t_pre = k_uptime_get();
  conn  = connGet();
  if (conn == NULL)
    return;
  if (bleGetRssi(conn, &v))
  {
    bool first = is_rssi_new;

    avg = first ? v : (avg * 3 + v) / 4;
    if (first || avg - sent > 4 || sent - avg > 4)
    {
      sent  = avg;
      rssi  = (int8_t)avg;
      is_rssi_new = false;
      stateNotify();
    }
  }
  bt_conn_unref(conn);
}

static void rxThread(void *a, void *b, void *c)
{
  static uint8_t buf[1 + RF_LINK_CHUNK];

  moduleIsReady();
  buf[0] = RF_LINK_PC;
  while (1)
  {
    k_sem_take(&sem_rx, p_conn ? K_MSEC(PC_RSSI_MS) : K_FOREVER);     // 붙으면 onConnected 가 깨운다
    rssiUpdate();
    while (1)
    {
      k_spinlock_key_t key = k_spin_lock(&lock);
      uint32_t         len = ring_buf_get(&rx_ring, &buf[1], RF_LINK_CHUNK);

      k_spin_unlock(&lock, key);
      if (len == 0)
        break;
      stateFlush();
      linkSendEvent(RF_CMD_LINK_DATA, buf, 1 + len);
    }
  }
}

static bool pcModuleInit(void)
{
  k_thread_create(&tx_thread, tx_stack, K_THREAD_STACK_SIZEOF(tx_stack), txThread, NULL, NULL, NULL, _HW_DEF_THREAD_PC_PRI, 0, K_NO_WAIT);
  k_thread_create(&rx_thread, rx_stack, K_THREAD_STACK_SIZEOF(rx_stack), rxThread, NULL, NULL, NULL, _HW_DEF_THREAD_PC_PRI, 0, K_NO_WAIT);
  k_thread_name_set(&tx_thread, "pc_tx");
  k_thread_name_set(&rx_thread, "pc_rx");
  return true;
}
