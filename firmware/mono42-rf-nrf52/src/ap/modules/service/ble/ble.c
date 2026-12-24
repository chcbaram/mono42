#include "service/ble/ble.h"
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/hci.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/settings/settings.h>


static K_MUTEX_DEFINE(mutex_ble);
static bool is_enabled = false;




bool bleEnable(void)
{
  int err = 0;

  k_mutex_lock(&mutex_ble, K_FOREVER);
  if (!is_enabled)
  {
    err = bt_enable(NULL);
    if (err == 0 || err == -EALREADY)
      err = settings_load();                    // 등록된 기기
    if (err)
      logPrintf("[E_] ble : enable %d\n", err);
    else
      logPrintf("[OK] ble : on\n");
    is_enabled = err == 0;
  }
  k_mutex_unlock(&mutex_ble);
  return is_enabled;
}

bool bleIsEnabled(void)
{
  return is_enabled;
}

bool bleGetRssi(struct bt_conn *conn, int8_t *p_rssi)
{
  struct bt_hci_cp_read_rssi *cp;
  struct net_buf             *buf, *rsp = NULL;
  uint16_t                    handle;

  if (bt_hci_get_conn_handle(conn, &handle) != 0 || (buf = bt_hci_cmd_alloc(K_MSEC(10))) == NULL)
    return false;
  cp         = net_buf_add(buf, sizeof(*cp));
  cp->handle = sys_cpu_to_le16(handle);
  if (bt_hci_cmd_send_sync(BT_HCI_OP_READ_RSSI, buf, &rsp) != 0 || rsp == NULL)
    return false;
  *p_rssi = ((struct bt_hci_rp_read_rssi *)rsp->data)->rssi;
  net_buf_unref(rsp);
  return *p_rssi != 127;                        // 127 = 아직 모른다 (갓 붙었을 때)
}
