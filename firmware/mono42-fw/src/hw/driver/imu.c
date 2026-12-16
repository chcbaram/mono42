#include "imu.h"


#ifdef _USE_HW_IMU
#include "cli.h"
#include "log.h"
#include "i2c.h"
#include <math.h>
#include "FreeRTOS.h"
#ifdef _USE_HW_LSM6DS3TR
#include "imu/lsm6ds3tr.h"
#endif


/*
 * IMU (34) — 일반 IMU. 칩은 _USE_HW_<칩> 으로 고른다 (이 보드: LSM6DS3TR-C). xiao-stm32c5 판 + imuSetEnable
 *
 *   칩은 imu/lsm6ds3tr.c 가 imu_driver_t 를 채우고, 여기는 칩을 모른다.
 *   기본 ODR · 범위와 받을 수 있는 값은 칩이 정한다. 여기는 getConfig 로 묻기만 한다.
 *   raw 값과 배율만 낸다. 기울기 계산과 화면 방향으로 축 바꾸기는 쓰는 쪽에서 한다 (런타임 54).
 *   데이터 준비 인터럽트는 칩 드라이버가 받아 setCallBack 으로 넘긴다.
 *   인터럽트에서 수를 세고 시각을 적은 뒤, 위에서 건 콜백(imuSetCallBack)을 부른다.
 *   FIFO: imuSetFifo(N) 이면 INT1 은 데이터 준비가 아니라 "FIFO 에 N 개" 다. imuReadFifo 가 표본과 함께
 *   마지막 INT1 시각 · 수를 돌려준다 — 표본 시각은 부르는 쪽이 정한다. noise · dump · rate 는 FIFO 를 끈 채로 쓴다.
 */


#if CLI_USE(HW_IMU)
static void cliPrintRaw(const imu_raw_t *p_raw);
static void cliNoise(uint32_t cnt);
static void cliDump(uint32_t cnt);
static void cliCmd(cli_args_t *args);
#endif
static void imuDrdyCallback(void);

static bool              is_init   = false;
static bool              is_enable = true;
static imu_driver_t      imu;
static imu_config_t      imu_config;
static volatile uint32_t int_cnt  = 0;
static volatile uint32_t drdy_us  = 0;
static uint16_t          fifo_wtm = 0;
static uint32_t          fifo_read_cnt;
static uint32_t          fifo_sample_cnt;
static uint32_t          fifo_overrun_cnt;
static void (*volatile user_cb)(void) = NULL;




bool imuInit(void)
{
  bool ret = false;


#ifdef _USE_HW_LSM6DS3TR
  lsm6ds3trInitDriver(&imu);
#endif

  if (imu.init != NULL && imu.init())
  {
    ret  = imu.getConfig(&imu_config);
    ret &= imu.setCallBack(imuDrdyCallback);
  }

  is_init = ret;

  logPrintf("[%s] imuInit()\n", ret ? "OK" : "E_");
  if (ret)
  {
    logPrintf("     chip      : %s\n", imu.p_name);
    logPrintf("     odr       : %d Hz, acc %d g, gyro %d dps\n",
              imu_config.odr_hz, imu_config.acc_fs, imu_config.gyro_fs);
  }

#if CLI_USE(HW_IMU)
  cliAdd("imu", cliCmd);
#endif
  return ret;
}

bool imuIsInit(void)
{
  return is_init;
}

bool imuSetEnable(bool enable)
{
  if (!is_init || imu.setEnable == NULL || !imu.setEnable(enable))
    return false;

  is_enable = enable;
  return true;
}

bool imuRead(imu_raw_t *p_raw)
{
  if (!is_init || !is_enable)
    return false;

  p_raw->time_us = micros();
  p_raw->drdy_us = drdy_us;
  return imu.read(&p_raw->temp, p_raw->gyro, p_raw->acc);
}

bool imuSetOdr(uint16_t odr_hz)
{
  if (!is_init || !imu.setOdr(odr_hz))
    return false;

  return imu.getConfig(&imu_config);
}

bool imuSetAccRange(uint16_t fs_g)
{
  if (!is_init || !imu.setAccRange(fs_g))
    return false;

  return imu.getConfig(&imu_config);
}

bool imuSetGyroRange(uint16_t fs_dps)
{
  if (!is_init || !imu.setGyroRange(fs_dps))
    return false;

  return imu.getConfig(&imu_config);
}

void imuGetConfig(imu_config_t *p_config)
{
  *p_config = imu_config;
}

uint32_t imuGetIntCount(void)
{
  return int_cnt;
}

bool imuSetCallBack(void (*p_func)(void))
{
  user_cb = p_func;
  return is_init;
}

bool imuSetFifo(uint16_t watermark)
{
  if (!is_init || imu.setFifo == NULL || !imu.setFifo(watermark))
    return false;

  fifo_wtm = watermark;
  return true;
}

uint16_t imuGetFifo(void)
{
  return fifo_wtm;
}

// int_cnt 를 먼저 적어 둔다 — 읽는 동안 새 INT1 이 오면 다음 읽기에서 바뀐 것으로 보인다
//
bool imuReadFifo(imu_sample_t *p_buf, uint16_t max, imu_fifo_t *p_fifo)
{
  if (!is_init || !is_enable || imu.readFifo == NULL)
    return false;

  p_fifo->int_cnt = int_cnt;
  p_fifo->int_us  = drdy_us;
  if (!imu.readFifo(p_buf, max, &p_fifo->count, &p_fifo->level, &p_fifo->overrun))
    return false;
  if (p_fifo->count > 0 && !imu.readTemp(&p_fifo->temp))
    return false;

  fifo_read_cnt++;
  fifo_sample_cnt += p_fifo->count;
  if (p_fifo->overrun)
    fifo_overrun_cnt++;
  return true;
}

void imuDrdyCallback(void)
{
  int_cnt++;
  drdy_us = micros();
  if (user_cb != NULL)
    user_cb();
}


#if CLI_USE(HW_IMU)
void cliPrintRaw(const imu_raw_t *p_raw)
{
  int temp_c100 = (int)((p_raw->temp * imu_config.temp_scale + imu_config.temp_offset) * 100);


  cliPrintf("acc %6d %6d %6d mg, gyro %7d %7d %7d mdps, temp %d.%02d C\n",
            (int)(p_raw->acc[0] * imu_config.acc_scale * 1000),
            (int)(p_raw->acc[1] * imu_config.acc_scale * 1000),
            (int)(p_raw->acc[2] * imu_config.acc_scale * 1000),
            (int)(p_raw->gyro[0] * imu_config.gyro_scale * 1000),
            (int)(p_raw->gyro[1] * imu_config.gyro_scale * 1000),
            (int)(p_raw->gyro[2] * imu_config.gyro_scale * 1000),
            temp_c100 / 100,
            abs(temp_c100 % 100));
}

// 정지 상태 노이즈: DRDY 마다 하나씩 n 개. 축마다 평균 · 표준편차 · 최소 · 최대 (LSB)
//
void cliNoise(uint32_t cnt)
{
  const char *p_name[7] = {"acc  x", "acc  y", "acc  z", "gyro x", "gyro y", "gyro z", "temp  "};
  int64_t     sum[7]    = {0};
  int64_t     sum_sq[7] = {0};
  int16_t     min[7];
  int16_t     max[7];
  imu_raw_t   raw;
  uint32_t    pre_cnt;
  uint32_t    pre_time;
  uint32_t    start_ms = millis();
  float       mean[7];
  float       std[7];


  if (cnt < 2 || cnt > 100000)
  {
    cliPrintf("n : 2 ~ 100000\n");
    return;
  }

  for (uint32_t n = 0; n < cnt; n++)
  {
    pre_cnt  = int_cnt;
    pre_time = millis();
    while (int_cnt == pre_cnt)
    {
      if (millis() - pre_time >= 100)
      {
        cliPrintf("no drdy\n");
        return;
      }
    }
    if (!imuRead(&raw))
    {
      cliPrintf("read fail at %d\n", (int)n);
      return;
    }

    int16_t v[7] = {raw.acc[0], raw.acc[1], raw.acc[2], raw.gyro[0], raw.gyro[1], raw.gyro[2], raw.temp};

    for (int i = 0; i < 7; i++)
    {
      sum[i]    += v[i];
      sum_sq[i] += (int64_t)v[i] * v[i];
      min[i]     = (n == 0 || v[i] < min[i]) ? v[i] : min[i];
      max[i]     = (n == 0 || v[i] > max[i]) ? v[i] : max[i];
    }
  }

  cliPrintf("samples   : %d @ %d Hz, %d ms\n", (int)cnt, imu_config.odr_hz, (int)(millis() - start_ms));
  cliPrintf("            mean     std     min     max  (LSB)\n");
  for (int i = 0; i < 7; i++)
  {
    mean[i] = (float)sum[i] / cnt;
    std[i]  = sqrtf(fmaxf((float)sum_sq[i] / cnt - mean[i] * mean[i], 0));
    cliPrintf("%s  %7d %5d.%d  %6d  %6d\n", p_name[i], (int)lroundf(mean[i]), (int)std[i], (int)(std[i] * 10) % 10, min[i], max[i]);
  }
  cliPrintf("acc std   : %d %d %d ug\n",
            (int)(std[0] * imu_config.acc_scale * 1e6f), (int)(std[1] * imu_config.acc_scale * 1e6f), (int)(std[2] * imu_config.acc_scale * 1e6f));
  cliPrintf("gyro std  : %d %d %d mdps\n",
            (int)(std[3] * imu_config.gyro_scale * 1e3f), (int)(std[4] * imu_config.gyro_scale * 1e3f), (int)(std[5] * imu_config.gyro_scale * 1e3f));
  cliPrintf("gyro mean : %d %d %d mdps\n",
            (int)(mean[3] * imu_config.gyro_scale * 1e3f), (int)(mean[4] * imu_config.gyro_scale * 1e3f), (int)(mean[5] * imu_config.gyro_scale * 1e3f));
  cliPrintf("temp      : %d mC mean, %d mC std\n",
            (int)((mean[6] * imu_config.temp_scale + imu_config.temp_offset) * 1000), (int)(std[6] * imu_config.temp_scale * 1000));
}

// 원시 표본 내보내기 (PC 에서 FFT): DRDY 마다 n 개를 힙에 모은 뒤 한 줄씩. 모으는 동안은 출력하지 않아 표본을 놓치지 않는다
//
void cliDump(uint32_t cnt)
{
  imu_raw_t *p_buf;
  uint32_t   pre_cnt;
  uint32_t   pre_time;
  uint32_t   start_us;
  uint32_t   miss = 0;


  if (cnt < 2 || cnt > 2048)
  {
    cliPrintf("n : 2 ~ 2048\n");
    return;
  }
  p_buf = pvPortMalloc(cnt * sizeof(imu_raw_t));
  if (p_buf == NULL)
  {
    cliPrintf("no memory\n");
    return;
  }

  start_us = micros();
  for (uint32_t n = 0; n < cnt; n++)
  {
    pre_cnt  = int_cnt;
    pre_time = millis();
    while (int_cnt == pre_cnt)
    {
      if (millis() - pre_time >= 100)
        break;
    }
    if (int_cnt - pre_cnt > 1)
      miss++;
    if (!imuRead(&p_buf[n]))
      memset(&p_buf[n], 0, sizeof(imu_raw_t));
  }

  cliPrintf("dump %d @ %d Hz, %d us, miss %d\n", (int)cnt, imu_config.odr_hz, (int)(micros() - start_us), (int)miss);
  cliPrintf("us,ax,ay,az,gx,gy,gz,t\n");
  for (uint32_t n = 0; n < cnt; n++)
  {
    imu_raw_t *p = &p_buf[n];

    cliPrintf("%d,%d,%d,%d,%d,%d,%d,%d\n", (int)(p->time_us - p_buf[0].time_us),
              p->acc[0], p->acc[1], p->acc[2], p->gyro[0], p->gyro[1], p->gyro[2], p->temp);
  }
  vPortFree(p_buf);
}

void cliCmd(cli_args_t *args)
{
  bool      ret = false;
  imu_raw_t raw;


  if (args->argc == 1 && args->isStr(0, "info"))
  {
    uint8_t id = 0;

    if (imu.getId != NULL)
      imu.getId(&id);
    cliPrintf("init      : %d, %s\n", is_init, is_enable ? "on" : "off (sleep)");
    cliPrintf("chip      : %s, id 0x%02X, i2c ch%d\n", imu.p_name != NULL ? imu.p_name : "none", id, HW_I2C_CH_IMU + 1);
    cliPrintf("odr       : %d Hz\n", imu_config.odr_hz);
    cliPrintf("acc       : +-%d g, %d ug/LSB\n", imu_config.acc_fs, (int)(imu_config.acc_scale * 1e6f));
    cliPrintf("gyro      : +-%d dps, %d udps/LSB\n", imu_config.gyro_fs, (int)(imu_config.gyro_scale * 1e6f));
    cliPrintf("int1      : %d\n", (int)int_cnt);
    cliPrintf("fifo      : %d (0 = off), read %d, sample %d, overrun %d\n",
              fifo_wtm, (int)fifo_read_cnt, (int)fifo_sample_cnt, (int)fifo_overrun_cnt);
    cliPrintf("i2c err   : %d\n", (int)i2cGetErrCount(HW_I2C_CH_IMU));
    ret = true;
  }

  if (args->argc == 1 && (args->isStr(0, "on") || args->isStr(0, "off")))
  {
    cliPrintf("imu %s : %s\n", args->getStr(0), imuSetEnable(args->isStr(0, "on")) ? "OK" : "Fail");
    ret = true;
  }

  if (args->argc == 1 && args->isStr(0, "read"))
  {
    if (imuRead(&raw))
    {
      cliPrintf("raw acc %6d %6d %6d, gyro %6d %6d %6d, temp %d\n",
                raw.acc[0], raw.acc[1], raw.acc[2], raw.gyro[0], raw.gyro[1], raw.gyro[2], raw.temp);
      cliPrintRaw(&raw);
    }
    else
    {
      cliPrintf("read fail\n");
    }
    ret = true;
  }

  if (args->argc == 1 && args->isStr(0, "show"))
  {
    uint32_t pre_time = millis();

    while (cliKeepLoop())
    {
      if (millis() - pre_time >= 100)
      {
        pre_time = millis();
        if (imuRead(&raw))
          cliPrintRaw(&raw);
      }
      delay(1);
    }
    ret = true;
  }

  if (args->argc == 1 && args->isStr(0, "rate"))
  {
    uint32_t pre_cnt = int_cnt;
    uint32_t read_us = 0;
    uint32_t err_cnt = 0;
    uint32_t pre_time;

    delay(1000);
    cliPrintf("drdy      : %d Hz (odr %d Hz)\n", (int)(int_cnt - pre_cnt), imu_config.odr_hz);

    for (int i = 0; i < 100; i++)
    {
      pre_time = micros();
      if (!imuRead(&raw))
        err_cnt++;
      read_us += micros() - pre_time;
    }
    cliPrintf("read 14 B : %d us avg, err %d / 100\n", (int)(read_us / 100), (int)err_cnt);
    ret = true;
  }

  if (args->argc == 2 && args->isStr(0, "odr"))
  {
    if (imuSetOdr(args->getData(1)))
      cliPrintf("odr %d : OK, set %d Hz\n", (int)args->getData(1), imu_config.odr_hz);
    else
      cliPrintf("odr %d : Fail\n", (int)args->getData(1));
    ret = true;
  }

  if (args->argc == 2 && args->isStr(0, "acc"))
  {
    cliPrintf("acc %d g : %s\n", (int)args->getData(1), imuSetAccRange(args->getData(1)) ? "OK" : "Fail");
    ret = true;
  }

  if (args->argc == 2 && args->isStr(0, "gyro"))
  {
    cliPrintf("gyro %d dps : %s\n", (int)args->getData(1), imuSetGyroRange(args->getData(1)) ? "OK" : "Fail");
    ret = true;
  }

  if (args->argc >= 1 && args->argc <= 2 && args->isStr(0, "noise"))
  {
    cliNoise(args->argc == 2 ? args->getData(1) : 1000);
    ret = true;
  }

  if (args->argc == 2 && args->isStr(0, "fifo"))
  {
    uint16_t wtm = args->getData(1);

    cliPrintf("fifo %d : %s\n", wtm, imuSetFifo(wtm) ? "OK" : "Fail");
    ret = true;
  }

  // FIFO 를 1 초 동안 읽어 본다: 표본 수 · 첫 표본 값. 스트림을 끈 채로 (IMU 스레드도 FIFO 를 읽는다)
  if (args->argc == 1 && args->isStr(0, "fifo"))
  {
    imu_sample_t buf[32];
    imu_fifo_t   fifo;
    uint32_t     total     = 0;
    uint32_t     reads     = 0;
    uint32_t     level_max = 0;
    uint32_t     start_ms  = millis();

    if (fifo_wtm == 0)
    {
      cliPrintf("fifo off (imu fifo n)\n");
      return;
    }
    while (millis() - start_ms < 1000)
    {
      if (!imuReadFifo(buf, 32, &fifo))
      {
        cliPrintf("read fail\n");
        break;
      }
      if (fifo.overrun)
        cliPrintf("overrun\n");
      if (fifo.count > 0)
      {
        if (total == 0)
          cliPrintf("first     : acc %d %d %d, gyro %d %d %d, temp %d\n",
                    buf[0].acc[0], buf[0].acc[1], buf[0].acc[2], buf[0].gyro[0], buf[0].gyro[1], buf[0].gyro[2], fifo.temp);
        total += fifo.count;
        reads++;
      }
      level_max = cmax(level_max, fifo.level);
      delay(10);
    }
    cliPrintf("1 s       : %d samples in %d reads, level max %d, int1 %d\n",
              (int)total, (int)reads, (int)level_max, (int)int_cnt);
    ret = true;
  }

  if (args->argc == 2 && args->isStr(0, "dump"))
  {
    cliDump(args->getData(1));
    ret = true;
  }

  if (!ret)
  {
    cliPrintf("imu info\n");
    cliPrintf("imu on|off\n");
    cliPrintf("imu read\n");
    cliPrintf("imu show\n");
    cliPrintf("imu rate\n");
    cliPrintf("imu noise [n]  (keep still, default 1000)\n");
    cliPrintf("imu dump n     (raw csv, n <= 2048)\n");
    cliPrintf("imu fifo [n]   (n samples per INT1, 0 = off; no arg = read 1 s)\n");
    cliPrintf("imu odr  12|26|52|104|208|416|833|1660|3330|6660\n");
    cliPrintf("imu acc  2|4|8|16\n");
    cliPrintf("imu gyro 125|250|500|1000|2000\n");
  }
}
#endif

#endif
