/*
 * battery.c — 배터리 잔량 · 충전 상태 (34)
 *
 * 헤더는 공용 battery.h (esp32-c6-fw 판) 그대로.
 *
 *   연료 게이지 MAX17048 (I2C0 0x36) : 전압 · 잔량. VBAT 로 돌아 기기를 꺼도 계속 잰다.
 *     레지스터는 16비트, 상위 바이트 먼저. 두 바이트를 한 번에 읽어야 한다.
 *   충전 IC TP4056 의 CHRG# → CHG_STAT (GPIO40) : Low = 충전 중.
 *
 *   배터리가 없을 때: 충전 IC 가 빈 출력 콘덴서를 되풀이해 채우느라 CHG_STAT 이 주기적으로 잠깐 Low 가 된다
 *   (2 번 보드에서 봤다). 게이지는 이때도 4.2 V 근처를 읽으므로 전압으로는 가릴 수 없다.
 *   → 짧은 시간에 Low 가 여러 번 오면 배터리가 없다고 본다. USB 가 없는데 돌고 있으면 배터리가 있는 것이다.
 */
#include "battery.h"


#ifdef _USE_HW_BATTERY
#include "cli.h"
#include "i2c.h"
#include "gpio.h"
#include "usb.h"


#define BATT_ADDR           0x36
#define BATT_TIMEOUT_MS     10

#define REG_VCELL           0x02    // 78.125 uV / LSB
#define REG_SOC             0x04    // 1/256 %
#define REG_VERSION         0x08    // 0x001x
#define REG_CRATE           0x16    // 0.208 % / 시간, 부호 있음

#define CHG_FALL_CNT        3       // 이 시간 안에 이만큼 Low 로 떨어지면 배터리 없음
#define CHG_FALL_WINDOW_MS  15000
#define CHG_FALL_GAP_MS     50      // 이보다 가까운 에지는 하나로 본다


#if CLI_USE(HW_BATTERY)
static void cliBattery(cli_args_t *args);
#endif
static void chgIsr(void);
static bool battRead(uint8_t reg, uint16_t *p_data);

static bool              is_init = false;
static uint16_t          version = 0;
static volatile uint32_t fall_ms[CHG_FALL_CNT];
static volatile uint32_t fall_cnt = 0;




bool batteryInit(void)
{
  if (!i2cIsBegin(HW_BATTERY_I2C_CH))
    i2cBegin(HW_BATTERY_I2C_CH, HW_I2C_SENSOR_KHZ);

  is_init = battRead(REG_VERSION, &version) && (version & 0xFFF0) == 0x0010;

  gpio_add_raw_irq_handler(MONO42_CHG_STAT_PIN, chgIsr);
  gpio_set_irq_enabled(MONO42_CHG_STAT_PIN, GPIO_IRQ_EDGE_FALL, true);
  irq_set_enabled(IO_IRQ_BANK0, true);

  logPrintf("[%s] batteryInit()\n", is_init ? "OK" : "E_");
  if (is_init)
    logPrintf("     MAX17048 0x%04X, %d mV, %d %%\n", version,
              (int)(batteryGetVoltage() * 1000), (int)batteryGetPercent());

#if CLI_USE(HW_BATTERY)
  cliAdd("battery", cliBattery);
#endif
  return is_init;
}

bool batteryIsInit(void)
{
  return is_init;
}

bool batteryIsConnected(void)
{
  if (!is_init)
    return false;
  if (!usbIsConnect())
    return true;
  if (fall_cnt < CHG_FALL_CNT)
    return true;

  // 다음에 덮을 자리 = 가장 오래된 것
  return millis() - fall_ms[fall_cnt % CHG_FALL_CNT] > CHG_FALL_WINDOW_MS;
}

bool batteryIsCharging(void)
{
  return gpioPinRead(CHG_STAT) == _DEF_LOW && batteryIsConnected();
}

// 읽지 못하면 0
int32_t batteryGetPercent(void)
{
  uint16_t data;

  if (!is_init || !battRead(REG_SOC, &data))
    return 0;
  return constrain((data + 128) / 256, 0, 100);
}

float batteryGetVoltage(void)
{
  uint16_t data;

  if (!is_init || !battRead(REG_VCELL, &data))
    return 0.0f;
  return data * 78.125e-6f;
}

bool battRead(uint8_t reg, uint16_t *p_data)
{
  uint8_t buf[2];

  if (!i2cReadBytes(HW_BATTERY_I2C_CH, BATT_ADDR, reg, buf, 2, BATT_TIMEOUT_MS))
    return false;
  *p_data = (uint16_t)(buf[0] << 8 | buf[1]);
  return true;
}

void chgIsr(void)
{
  static uint32_t pre_ms = 0;

  if (gpio_get_irq_event_mask(MONO42_CHG_STAT_PIN) & GPIO_IRQ_EDGE_FALL)
  {
    gpio_acknowledge_irq(MONO42_CHG_STAT_PIN, GPIO_IRQ_EDGE_FALL);

    uint32_t now = millis();
    if (now - pre_ms >= CHG_FALL_GAP_MS)
    {
      fall_ms[fall_cnt % CHG_FALL_CNT] = now;
      fall_cnt++;
    }
    pre_ms = now;
  }
}




#if CLI_USE(HW_BATTERY)
static void cliBatteryInfo(void)
{
  uint16_t crate = 0;

  battRead(REG_CRATE, &crate);
  int rate10 = (int16_t)crate * 208 / 100;      // 0.1 % / 시간

  cliPrintf("%4d mV  %3d %%  rate %s%d.%d %%/h  connected %d  charging %d  CHG_STAT %d (fall %d)\n",
            (int)(batteryGetVoltage() * 1000), (int)batteryGetPercent(),
            rate10 < 0 ? "-" : "", abs(rate10) / 10, abs(rate10) % 10,
            batteryIsConnected(), batteryIsCharging(), gpioPinRead(CHG_STAT), (int)fall_cnt);
}

void cliBattery(cli_args_t *args)
{
  bool ret = false;

  if (args->argc == 1 && args->isStr(0, "info"))
  {
    cliPrintf("init : %s, MAX17048 0x%04X\n", is_init ? "OK" : "fail", version);
    cliBatteryInfo();
    ret = true;
  }

  if (args->argc == 1 && args->isStr(0, "show"))
  {
    while (cliKeepLoop())
    {
      cliBatteryInfo();
      delay(1000);
    }
    ret = true;
  }

  if (!ret)
  {
    cliPrintf("battery info\n");
    cliPrintf("battery show\n");
  }
}
#endif

#endif
