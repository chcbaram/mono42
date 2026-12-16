/*
 * rtc.c — 날짜 · 시계 RV-8803-C7 (34)
 *
 * 헤더는 공용 rtc.h (nu54v-dk 판 + rtcIsInit). epoch 은 UTC, rtc_info_t 등은 시간대가 적용된 지역 시각.
 *
 *   I2C0 0x32. 전원은 VBAT (전용 3.3 V LDO) — 배터리가 있으면 기기를 꺼도 간다.
 *   칩에는 UTC 를 적는다. 시간대를 바꿔도 시계는 그대로다.
 *   시간대는 칩의 사용자 RAM 1 바이트 (0x07) 에 15 분 단위로 둔다 — 시각과 같이 남고 같이 사라진다.
 *
 *   전원이 끊겼으면 칩이 V2F 를 세운다 → rtcIsTimeSet() 이 거짓. 시각을 쓰면 V1F · V2F 를 지운다.
 *   칩은 초가 넘어갈 때 잠깐 (61 us) I2C 에 답하지 않는다 → 다시 해 본다 (Linux rtc-rv8803 과 같다).
 *   읽는 도중 초가 59 → 0 으로 넘어가면 분 이상이 섞일 수 있다 → 초가 59 면 한 번 더 읽는다 (역시 Linux).
 *
 *   rtcSync() 는 할 일이 없다 (칩이 스스로 간다). rtcSetReg / rtcGetReg 는 남는 RAM 이 없어 false.
 */
#include "rtc.h"


#ifdef _USE_HW_RTC
#include "cli.h"
#include "i2c.h"


#define RTC_ADDR            0x32
#define RTC_TIMEOUT_MS      10
#define RTC_RETRY           4

#define REG_SEC             0x00    // 0x00 초 ~ 0x06 년 (BCD), 요일 0x03 은 비트 하나
#define REG_RAM             0x07
#define REG_FLAG            0x0E
#define REG_CTRL            0x0F

#define FLAG_V1F            (1 << 0)
#define FLAG_V2F            (1 << 1)
#define CTRL_RESET          (1 << 0)

#define RTC_TZ_DEFAULT_MIN  540             // UTC+9 (한국)
#define RTC_TZ_UNIT_MIN     15
#define RTC_EPOCH_2000      946684800UL
#define RTC_EPOCH_2100      4102444800UL


#if CLI_USE(HW_RTC)
static void cliRtc(cli_args_t *args);
#endif
static bool     rtcRead(uint8_t reg, uint8_t *p_data, uint32_t length);
static bool     rtcWrite(uint8_t reg, uint8_t *p_data, uint32_t length);
static bool     rtcReadEpoch(uint32_t *p_epoch);
static uint32_t rtcCivilToEpoch(uint32_t year, uint32_t month, uint32_t day,
                                uint32_t hour, uint32_t minute, uint32_t second);
static void     rtcEpochToCivil(uint32_t epoch, rtc_info_t *p_info);

static bool    is_init = false;
static int16_t tz_min  = RTC_TZ_DEFAULT_MIN;




bool rtcInit(void)
{
  uint8_t flag = 0;
  uint8_t data = 0;

  if (!i2cIsBegin(HW_RTC_I2C_CH))
    i2cBegin(HW_RTC_I2C_CH, HW_I2C_SENSOR_KHZ);

  is_init = rtcRead(REG_FLAG, &flag, 1);

  if (is_init)
  {
    // 알람 · 타이머 인터럽트는 쓰지 않는다. RESET 비트가 서 있으면 시계가 멈춰 있다
    is_init = rtcWrite(REG_CTRL, &data, 1);
  }
  if (is_init)
  {
    if (flag & FLAG_V2F)
    {
      data = (uint8_t)(int8_t)(RTC_TZ_DEFAULT_MIN / RTC_TZ_UNIT_MIN);
      is_init = rtcWrite(REG_RAM, &data, 1);
    }
    else if (rtcRead(REG_RAM, &data, 1) && (int8_t)data >= -12 * 4 && (int8_t)data <= 14 * 4)
    {
      tz_min = (int8_t)data * RTC_TZ_UNIT_MIN;
    }
  }

  logPrintf("[%s] rtcInit()\n", is_init ? "OK" : "E_");
  if (is_init)
  {
    rtc_info_t info;

    if (rtcGetInfo(&info))
      logPrintf("     20%02d-%02d-%02d %02d:%02d:%02d UTC%+d:%02d\n", info.date.year, info.date.month, info.date.day,
                info.time.hours, info.time.minutes, info.time.seconds, tz_min / 60, abs(tz_min) % 60);
    else
      logPrintf("     time not set\n");
  }

#if CLI_USE(HW_RTC)
  cliAdd("rtc", cliRtc);
#endif
  return is_init;
}

bool rtcIsInit(void)
{
  return is_init;
}

bool rtcIsTimeSet(void)
{
  uint8_t flag;

  return is_init && rtcRead(REG_FLAG, &flag, 1) && (flag & FLAG_V2F) == 0;
}

bool rtcSync(void)
{
  return rtcIsTimeSet();
}

uint32_t rtcGetEpochTime(void)
{
  uint32_t epoch;

  if (!rtcIsTimeSet() || !rtcReadEpoch(&epoch))
    return 0;
  return epoch;
}

bool rtcSetEpochTime(uint32_t epoch)
{
  rtc_info_t info;
  uint8_t    buf[7];
  uint8_t    data;

  if (!is_init || epoch < RTC_EPOCH_2000 || epoch >= RTC_EPOCH_2100)
    return false;

  rtcEpochToCivil(epoch, &info);
  buf[0] = (uint8_t)(info.time.seconds / 10 << 4 | info.time.seconds % 10);
  buf[1] = (uint8_t)(info.time.minutes / 10 << 4 | info.time.minutes % 10);
  buf[2] = (uint8_t)(info.time.hours   / 10 << 4 | info.time.hours   % 10);
  buf[3] = (uint8_t)(1 << info.date.week);
  buf[4] = (uint8_t)(info.date.day     / 10 << 4 | info.date.day     % 10);
  buf[5] = (uint8_t)(info.date.month   / 10 << 4 | info.date.month   % 10);
  buf[6] = (uint8_t)(info.date.year    / 10 << 4 | info.date.year    % 10);

  // 세우고 → 쓰고 → 다시 돌린다 (1/100 초도 0 부터)
  data = CTRL_RESET;
  if (!rtcWrite(REG_CTRL, &data, 1))
    return false;

  bool ret = rtcWrite(REG_SEC, buf, sizeof(buf));

  // 쓰기에 실패해도 시계는 다시 돌린다
  data = 0;
  ret &= rtcWrite(REG_CTRL, &data, 1);
  if (!ret)
    return false;

  // V1F · V2F 를 지워야 시각이 맞춰진 것으로 본다. 시간대도 다시 적는다 (전원이 끊겼다 온 뒤일 수 있다)
  data = 0;
  ret  = rtcWrite(REG_FLAG, &data, 1);
  data = (uint8_t)(int8_t)(tz_min / RTC_TZ_UNIT_MIN);
  ret &= rtcWrite(REG_RAM, &data, 1);
  return ret;
}

int16_t rtcGetTimeZone(void)
{
  return tz_min;
}

// 15 분 단위만 받는다 (실제 시간대는 모두 15 분의 배수)
bool rtcSetTimeZone(int16_t offset_min)
{
  uint8_t data;

  if (!is_init || offset_min % RTC_TZ_UNIT_MIN != 0 || offset_min < -12 * 60 || offset_min > 14 * 60)
    return false;

  data = (uint8_t)(int8_t)(offset_min / RTC_TZ_UNIT_MIN);
  if (!rtcWrite(REG_RAM, &data, 1))
    return false;

  tz_min = offset_min;
  return true;
}

// 지역 시각 (시간대 적용)
//
bool rtcGetInfo(rtc_info_t *rtc_info)
{
  uint32_t epoch = rtcGetEpochTime();

  if (epoch == 0)
    return false;

  rtcEpochToCivil(epoch + tz_min * 60, rtc_info);
  return true;
}

bool rtcGetTime(rtc_time_t *rtc_time)
{
  rtc_info_t info;

  if (!rtcGetInfo(&info))
    return false;
  *rtc_time = info.time;
  return true;
}

bool rtcGetDate(rtc_date_t *rtc_date)
{
  rtc_info_t info;

  if (!rtcGetInfo(&info))
    return false;
  *rtc_date = info.date;
  return true;
}

bool rtcSetInfo(rtc_info_t *rtc_info)
{
  const rtc_date_t *d = &rtc_info->date;
  const rtc_time_t *t = &rtc_info->time;

  if (d->year > 99 || d->month < 1 || d->month > 12 || d->day < 1 || d->day > 31 ||
      t->hours > 23 || t->minutes > 59 || t->seconds > 59)
    return false;

  uint32_t epoch = rtcCivilToEpoch(2000 + d->year, d->month, d->day, t->hours, t->minutes, t->seconds);

  return rtcSetEpochTime(epoch - tz_min * 60);
}

bool rtcSetTime(rtc_time_t *rtc_time)
{
  rtc_info_t info;

  if (!rtcGetInfo(&info))
  {
    // 시각이 없으면 날짜는 2026-01-01 로 둔다
    info.date.year  = 26;
    info.date.month = 1;
    info.date.day   = 1;
  }
  info.time = *rtc_time;
  return rtcSetInfo(&info);
}

bool rtcSetDate(rtc_date_t *rtc_date)
{
  rtc_info_t info;

  if (!rtcGetInfo(&info))
    memset(&info.time, 0, sizeof(info.time));
  info.date = *rtc_date;
  return rtcSetInfo(&info);
}

bool rtcSetReg(uint32_t index, uint32_t data)
{
  (void)index;
  (void)data;
  return false;
}

bool rtcGetReg(uint32_t index, uint32_t *p_data)
{
  (void)index;
  (void)p_data;
  return false;
}


//-- 칩
//
bool rtcRead(uint8_t reg, uint8_t *p_data, uint32_t length)
{
  for (int i = 0; i < RTC_RETRY; i++)
  {
    if (i2cReadBytes(HW_RTC_I2C_CH, RTC_ADDR, reg, p_data, length, RTC_TIMEOUT_MS))
      return true;
    busy_wait_us(100);
  }
  return false;
}

bool rtcWrite(uint8_t reg, uint8_t *p_data, uint32_t length)
{
  for (int i = 0; i < RTC_RETRY; i++)
  {
    if (i2cWriteBytes(HW_RTC_I2C_CH, RTC_ADDR, reg, p_data, length, RTC_TIMEOUT_MS))
      return true;
    busy_wait_us(100);
  }
  return false;
}

static uint32_t bcd(uint8_t v)
{
  return (v >> 4) * 10 + (v & 0x0F);
}

bool rtcReadEpoch(uint32_t *p_epoch)
{
  uint8_t buf[7];
  uint8_t again[7];

  if (!rtcRead(REG_SEC, buf, sizeof(buf)))
    return false;
  if ((buf[0] & 0x7F) == 0x59)
  {
    if (!rtcRead(REG_SEC, again, sizeof(again)))
      return false;
    if ((again[0] & 0x7F) != 0x59)
      memcpy(buf, again, sizeof(buf));
  }

  uint32_t month = bcd(buf[5] & 0x1F);
  uint32_t day   = bcd(buf[4] & 0x3F);

  if (month < 1 || month > 12 || day < 1 || day > 31)
    return false;

  *p_epoch = rtcCivilToEpoch(2000 + bcd(buf[6]), month, day,
                             bcd(buf[2] & 0x3F), bcd(buf[1] & 0x7F), bcd(buf[0] & 0x7F));
  return true;
}


// epoch ↔ 연월일 (Howard Hinnant 의 days_from_civil / civil_from_days) — nu54v-dk rtc.c 와 같다
//
uint32_t rtcCivilToEpoch(uint32_t year, uint32_t month, uint32_t day,
                         uint32_t hour, uint32_t minute, uint32_t second)
{
  int32_t  y    = (int32_t)year - (month <= 2 ? 1 : 0);
  int32_t  era  = (y >= 0 ? y : y - 399) / 400;
  uint32_t yoe  = (uint32_t)(y - era * 400);
  uint32_t doy  = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
  uint32_t doe  = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  int32_t  days = era * 146097 + (int32_t)doe - 719468;

  return (uint32_t)days * 86400 + hour * 3600 + minute * 60 + second;
}

void rtcEpochToCivil(uint32_t epoch, rtc_info_t *p_info)
{
  int32_t  days = (int32_t)(epoch / 86400);
  uint32_t secs = epoch % 86400;

  int32_t  z   = days + 719468;
  int32_t  era = (z >= 0 ? z : z - 146096) / 146097;
  uint32_t doe = (uint32_t)(z - era * 146097);
  uint32_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  int32_t  y   = (int32_t)yoe + era * 400;
  uint32_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  uint32_t mp  = (5 * doy + 2) / 153;
  uint32_t d   = doy - (153 * mp + 2) / 5 + 1;
  uint32_t m   = mp + (mp < 10 ? 3 : -9);

  y += (m <= 2);

  p_info->date.year  = (uint8_t)(y - 2000);
  p_info->date.month = (uint8_t)m;
  p_info->date.day   = (uint8_t)d;
  p_info->date.week  = (uint8_t)((days + 4) % 7);      // 0 = 일요일 (1970-01-01 은 목요일)

  p_info->time.hours   = (uint8_t)(secs / 3600);
  p_info->time.minutes = (uint8_t)((secs % 3600) / 60);
  p_info->time.seconds = (uint8_t)(secs % 60);
}




#if CLI_USE(HW_RTC)
static void cliRtcInfo(void)
{
  static const char *week_str[7] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
  rtc_info_t info;

  if (!rtcGetInfo(&info))
  {
    cliPrintf("time not set (rtc set epoch [sec])\n");
    return;
  }
  cliPrintf("20%02d-%02d-%02d (%s) %02d:%02d:%02d  UTC%+d:%02d\n",
            info.date.year, info.date.month, info.date.day, week_str[info.date.week],
            info.time.hours, info.time.minutes, info.time.seconds, tz_min / 60, abs(tz_min) % 60);
}

void cliRtc(cli_args_t *args)
{
  bool ret = false;

  if (args->argc == 1 && args->isStr(0, "info"))
  {
    uint8_t flag = 0;

    cliPrintf("init  : %s\n", is_init ? "OK" : "fail");
    if (rtcRead(REG_FLAG, &flag, 1))
      cliPrintf("flag  : 0x%02X (V1F %d, V2F %d = power lost)\n", flag, flag & 1, flag >> 1 & 1);
    cliPrintf("epoch : %u\n", (unsigned)rtcGetEpochTime());
    cliRtcInfo();
    ret = true;
  }

  if (args->argc == 1 && args->isStr(0, "show"))
  {
    while (cliKeepLoop())
    {
      cliRtcInfo();
      delay(1000);
    }
    ret = true;
  }

  if (args->argc == 1 && args->isStr(0, "regs"))
  {
    uint8_t buf[16];

    if (rtcRead(0x00, buf, sizeof(buf)))
    {
      for (int i = 0; i < 16; i++)
        cliPrintf("%02X%s", buf[i], i == 15 ? "\n" : " ");
    }
    else
    {
      cliPrintf("read fail\n");
    }
    ret = true;
  }

  if (args->argc == 5 && args->isStr(0, "set") && args->isStr(1, "date"))
  {
    rtc_date_t date = {0};

    date.year  = (uint8_t)(args->getData(2) % 100);
    date.month = (uint8_t)args->getData(3);
    date.day   = (uint8_t)args->getData(4);
    cliPrintf("set date : %s\n", rtcSetDate(&date) ? "OK" : "Fail");
    cliRtcInfo();
    ret = true;
  }

  if (args->argc == 5 && args->isStr(0, "set") && args->isStr(1, "time"))
  {
    rtc_time_t time;

    time.hours   = (uint8_t)args->getData(2);
    time.minutes = (uint8_t)args->getData(3);
    time.seconds = (uint8_t)args->getData(4);
    cliPrintf("set time : %s\n", rtcSetTime(&time) ? "OK" : "Fail");
    cliRtcInfo();
    ret = true;
  }

  if (args->argc == 3 && args->isStr(0, "set") && args->isStr(1, "epoch"))
  {
    cliPrintf("set epoch : %s\n", rtcSetEpochTime((uint32_t)args->getData(2)) ? "OK" : "Fail");
    cliRtcInfo();
    ret = true;
  }

  if (args->argc == 2 && args->isStr(0, "tz"))
  {
    cliPrintf("tz : %s\n", rtcSetTimeZone((int16_t)args->getData(1)) ? "OK" : "Fail");
    cliRtcInfo();
    ret = true;
  }

  if (!ret)
  {
    cliPrintf("rtc info\n");
    cliPrintf("rtc show\n");
    cliPrintf("rtc regs\n");
    cliPrintf("rtc set date [year] [month] [day]   (local)\n");
    cliPrintf("rtc set time [h] [m] [s]            (local)\n");
    cliPrintf("rtc set epoch [sec]                 (UTC)\n");
    cliPrintf("rtc tz [min]                        (540 = UTC+9)\n");
  }
}
#endif

#endif
