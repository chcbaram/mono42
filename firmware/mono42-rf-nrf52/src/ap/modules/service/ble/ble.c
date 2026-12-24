#include "service/ble/ble.h"
#include <zephyr/bluetooth/bluetooth.h>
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
