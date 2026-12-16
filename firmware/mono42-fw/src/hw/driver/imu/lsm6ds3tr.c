#include "imu/lsm6ds3tr.h"


#ifdef _USE_HW_LSM6DS3TR
#include "i2c.h"
#include "cli.h"
#include "imu/lsm6ds3tr_regs.h"


/*
 * LSM6DS3TR-C (34) — xiao-stm32c5 판 그대로, INT1 받는 곳만 pico GPIO 인터럽트로 바꿨다. 칩 레지스터만 다룬다. 단위 · CLI imu 는 imu.c
 *
 *   ssd1306.c 와 같은 모양: lsm6ds3trInit · lsm6ds3trInitDriver 만 공개, 나머지는 imu_driver_t 로.
 *   가속도와 자이로는 같은 ODR 로 둔다. BDU 로 상 · 하위 바이트가 다른 표본에서 섞이지 않게 하고,
 *   IF_INC 로 온도 · 자이로 · 가속도 14 B 를 한 번에 읽는다.
 *
 *   ODR 은 요청 값 이상인 가장 가까운 값으로 올려 맞춘다(800 → 833). 범위는 정확히 맞아야 한다.
 *   Zephyr lsm6dso · Linux st_lsm6dsx 와 같다. 레지스터 쓰기가 성공한 뒤에만 지금 값으로 기억한다.
 *
 *   LPF · 고성능 모드 같은 칩 고유 설정은 imu_driver_t 로 내지 않는다. 칩 기본값(전원 켤 때 값)을 쓰고,
 *   시험할 때는 CLI lsm6ds3tr 로 바꾼다 (knob_tbl, 이름은 ST lsm6ds3tr-c_reg.h 의 필드 이름).
 *
 *   INT1 = MONO42_IMU_INT1_PIN: 가속도 데이터 준비를 펄스 모드(75 us)로 낸다. 래치 모드는 읽기를
 *   놓치면 다음 에지가 오지 않는다. 상승 에지에서 imu.c 가 건 콜백을 부른다.
 *
 *   FIFO: setFifo(N) 이면 자이로 · 가속도를 ODR 그대로 FIFO 에 쌓고(스트림 모드), 표본 N 개(6N 워드)가
 *   되면 INT1 을 올린다. FTH 는 레벨 신호라 수위가 N 아래로 내려가야 다음 상승 에지가 온다 — 읽는 쪽이
 *   다 비워야 한다. 온도는 FIFO 에 넣지 않고 읽을 때 따로 한 번 읽는다 (온도 갱신은 52 Hz 뿐).
 *   FIFO_DATA_OUT 은 연속으로 읽으면 0x3F 다음에 0x3E 로 돌아온다 (ST fifo_raw_data_get · Linux st_lsm6dsx 와 같다).
 *   ODR 을 바꾸면 FIFO ODR 도 같이 바꾸고 FIFO 를 비운다.
 */
#define I2C_TIMEOUT_MS 10
#define ODR_DEF        LSM6DS3TR_ODR_208Hz // 게임 기울기에는 넉넉하다 (27 fps)
#define ACC_FS_DEF     LSM6DS3TR_FS_XL_4g
#define GYRO_FS_DEF    LSM6DS3TR_FS_G_2000dps
#define INT_PIN        MONO42_IMU_INT1_PIN

#define CTRL1_XL_MASK  0xFC // ODR_XL · FS_XL (LPF1_BW_SEL · BW0_XL 은 남긴다)
#define CTRL2_G_MASK   0xFE // ODR_G · FS_G · FS_125
#define FIFO_READ_MAX  16   // 한 번에 읽는 표본 (192 B)


typedef struct
{
  uint16_t value;
  uint8_t  code;
  float    scale; // 1 LSB 의 물리량 (g · dps)
} lsm_tbl_t;

typedef struct
{
  const char *p_name;
  uint8_t     reg;
  uint8_t     shift;
  uint8_t     bits;
  const char *p_desc;
} lsm_knob_t;


#if CLI_USE(HW_LSM6DS3TR)
static void cliCmd(cli_args_t *args);
#endif
static bool             lsm6ds3trSetCallBack(void (*p_func)(void));
static bool             lsm6ds3trGetId(uint8_t *p_id);
static bool             lsm6ds3trSetOdr(uint16_t odr_hz);
static bool             lsm6ds3trSetAccRange(uint16_t fs_g);
static bool             lsm6ds3trSetGyroRange(uint16_t fs_dps);
static bool             lsm6ds3trGetConfig(imu_config_t *p_config);
static bool             lsm6ds3trRead(int16_t *p_temp, int16_t *p_gyro, int16_t *p_acc);
static bool             lsm6ds3trSetFifo(uint16_t watermark);
static bool             lsm6ds3trReadFifo(imu_sample_t *p_buf, uint16_t max, uint16_t *p_count, uint16_t *p_level, bool *p_overrun);
static bool             lsm6ds3trReadTemp(int16_t *p_temp);
static bool             lsm6ds3trSetEnable(bool enable);
static bool             lsm6ds3trWriteFifo(void);
static bool             lsm6ds3trReadReg(uint8_t reg, uint8_t *p_data, uint32_t length);
static bool             lsm6ds3trWriteReg(uint8_t reg, uint8_t data);
static bool             lsm6ds3trUpdateReg(uint8_t reg, uint8_t mask, uint8_t data);
static bool             lsm6ds3trWriteCtrl(const lsm_tbl_t *p_odr_new, const lsm_tbl_t *p_acc_new, const lsm_tbl_t *p_gyro_new);
static const lsm_tbl_t *lsm6ds3trFind(const lsm_tbl_t *p_tbl, uint32_t cnt, uint16_t value);
static const lsm_tbl_t *lsm6ds3trFindUp(const lsm_tbl_t *p_tbl, uint32_t cnt, uint16_t value);
static const lsm_tbl_t *lsm6ds3trFindCode(const lsm_tbl_t *p_tbl, uint32_t cnt, uint8_t code);
static bool             lsm6ds3trInitReg(void);
static void             lsm6ds3trInitISR(void);
static void             lsm6ds3trISR(void);

static uint8_t          i2c_ch = HW_I2C_CH_IMU;
static const lsm_tbl_t *p_odr  = NULL;
static const lsm_tbl_t *p_acc  = NULL;
static const lsm_tbl_t *p_gyro = NULL;
static void (*drdy_cb)(void)   = NULL;
static bool is_enable          = true;
static uint16_t fifo_wtm       = 0; // 표본 수. 0 = FIFO 끔

static const lsm_tbl_t odr_tbl[] =
{
  {12,   LSM6DS3TR_ODR_12Hz5,  0},
  {26,   LSM6DS3TR_ODR_26Hz,   0},
  {52,   LSM6DS3TR_ODR_52Hz,   0},
  {104,  LSM6DS3TR_ODR_104Hz,  0},
  {208,  LSM6DS3TR_ODR_208Hz,  0},
  {416,  LSM6DS3TR_ODR_416Hz,  0},
  {833,  LSM6DS3TR_ODR_833Hz,  0},
  {1660, LSM6DS3TR_ODR_1k66Hz, 0},
  {3330, LSM6DS3TR_ODR_3k33Hz, 0},
  {6660, LSM6DS3TR_ODR_6k66Hz, 0},
};

// 감도 (데이터시트 표 3): ±2 g 0.061 mg, ±4 g 0.122, ±8 g 0.244, ±16 g 0.488
//
static const lsm_tbl_t acc_tbl[] =
{
  {2,  LSM6DS3TR_FS_XL_2g,  0.061e-3f},
  {4,  LSM6DS3TR_FS_XL_4g,  0.122e-3f},
  {8,  LSM6DS3TR_FS_XL_8g,  0.244e-3f},
  {16, LSM6DS3TR_FS_XL_16g, 0.488e-3f},
};

// 감도: 125 dps 4.375 mdps, 250 8.75, 500 17.5, 1000 35, 2000 70
//
static const lsm_tbl_t gyro_tbl[] =
{
  {125,  LSM6DS3TR_FS_G_125dps,  4.375e-3f},
  {250,  LSM6DS3TR_FS_G_250dps,  8.75e-3f },
  {500,  LSM6DS3TR_FS_G_500dps,  17.5e-3f },
  {1000, LSM6DS3TR_FS_G_1000dps, 35e-3f   },
  {2000, LSM6DS3TR_FS_G_2000dps, 70e-3f   },
};

// 칩 고유 설정 — CLI 시험용. 비트 위치는 ST lsm6ds3tr-c_reg.h (Zephyr hal_st) 로 확인했다
// ODR · 범위는 여기 없다 (imu odr · acc · gyro 로)
//
// clang-format off
static const lsm_knob_t knob_tbl[] =
{
  {"drdy_pulsed",  LSM6DS3TR_DRDY_PULSE_CFG_G, 7, 1, "DRDY pulse 75us (0: latched)"},
  {"bw0_xl",       LSM6DS3TR_CTRL1_XL,         0, 1, "XL analog AA BW (0: 1.5k, 1: 400 Hz)"},
  {"lpf1_bw_sel",  LSM6DS3TR_CTRL1_XL,         1, 1, "XL LPF1 BW (0: ODR/2, 1: ODR/4)"},
  {"bdu",          LSM6DS3TR_CTRL3_C,          6, 1, "block data update"},
  {"lpf1_sel_g",   LSM6DS3TR_CTRL4_C,          1, 1, "G LPF1 enable"},
  {"drdy_mask",    LSM6DS3TR_CTRL4_C,          3, 1, "DRDY masked until filters settle"},
  {"ftype",        LSM6DS3TR_CTRL6_C,          0, 2, "G LPF1 bandwidth (0~3)"},
  {"xl_hm_mode",   LSM6DS3TR_CTRL6_C,          4, 1, "XL high-perf (1: disable)"},
  {"hpm_g",        LSM6DS3TR_CTRL7_G,          4, 2, "G HPF cutoff (0~3)"},
  {"hp_en_g",      LSM6DS3TR_CTRL7_G,          6, 1, "G HPF enable"},
  {"g_hm_mode",    LSM6DS3TR_CTRL7_G,          7, 1, "G high-perf (1: disable)"},
  {"hpcf_xl",      LSM6DS3TR_CTRL8_XL,         5, 2, "XL LPF2/HPF cutoff (0~3)"},
  {"lpf2_xl_en",   LSM6DS3TR_CTRL8_XL,         7, 1, "XL LPF2 enable"},
};
// clang-format on




bool lsm6ds3trInit(void)
{
  uint8_t id = 0;


#if CLI_USE(HW_LSM6DS3TR)
  cliAdd("lsm6ds3tr", cliCmd);
#endif

  if (!i2cIsBegin(i2c_ch))
    i2cBegin(i2c_ch, HW_I2C_SENSOR_KHZ);

  if (!lsm6ds3trGetId(&id) || id != LSM6DS3TR_WHO_AM_I_VALUE)
    return false;

  if (!lsm6ds3trInitReg())
    return false;

  lsm6ds3trInitISR();
  return true;
}

bool lsm6ds3trInitDriver(imu_driver_t *p_driver)
{
  p_driver->p_name       = "LSM6DS3TR-C";
  p_driver->init         = lsm6ds3trInit;
  p_driver->getId        = lsm6ds3trGetId;
  p_driver->setOdr       = lsm6ds3trSetOdr;
  p_driver->setAccRange  = lsm6ds3trSetAccRange;
  p_driver->setGyroRange = lsm6ds3trSetGyroRange;
  p_driver->getConfig    = lsm6ds3trGetConfig;
  p_driver->read         = lsm6ds3trRead;
  p_driver->setCallBack  = lsm6ds3trSetCallBack;
  p_driver->setFifo      = lsm6ds3trSetFifo;
  p_driver->readFifo     = lsm6ds3trReadFifo;
  p_driver->readTemp     = lsm6ds3trReadTemp;
  p_driver->setEnable    = lsm6ds3trSetEnable;
  return true;
}

void lsm6ds3trISR(void)
{
  if (gpio_get_irq_event_mask(INT_PIN) & GPIO_IRQ_EDGE_RISE)
  {
    gpio_acknowledge_irq(INT_PIN, GPIO_IRQ_EDGE_RISE);
    if (drdy_cb != NULL)
      drdy_cb();
  }
}

bool lsm6ds3trSetCallBack(void (*p_func)(void))
{
  drdy_cb = p_func;
  return true;
}

bool lsm6ds3trGetId(uint8_t *p_id)
{
  return lsm6ds3trReadReg(LSM6DS3TR_WHO_AM_I, p_id, 1);
}

bool lsm6ds3trSetOdr(uint16_t odr_hz)
{
  return lsm6ds3trWriteCtrl(lsm6ds3trFindUp(odr_tbl, sizeof(odr_tbl) / sizeof(odr_tbl[0]), odr_hz), p_acc, p_gyro);
}

bool lsm6ds3trSetAccRange(uint16_t fs_g)
{
  return lsm6ds3trWriteCtrl(p_odr, lsm6ds3trFind(acc_tbl, sizeof(acc_tbl) / sizeof(acc_tbl[0]), fs_g), p_gyro);
}

bool lsm6ds3trSetGyroRange(uint16_t fs_dps)
{
  return lsm6ds3trWriteCtrl(p_odr, p_acc, lsm6ds3trFind(gyro_tbl, sizeof(gyro_tbl) / sizeof(gyro_tbl[0]), fs_dps));
}

bool lsm6ds3trGetConfig(imu_config_t *p_config)
{
  if (p_odr == NULL || p_acc == NULL || p_gyro == NULL)
    return false;

  p_config->odr_hz      = p_odr->value;
  p_config->acc_fs      = p_acc->value;
  p_config->gyro_fs     = p_gyro->value;
  p_config->acc_scale   = p_acc->scale;
  p_config->gyro_scale  = p_gyro->scale;
  p_config->temp_scale  = 1.0f / LSM6DS3TR_TEMP_LSB_PER_C;
  p_config->temp_offset = 25.0f;
  return true;
}

bool lsm6ds3trRead(int16_t *p_temp, int16_t *p_gyro, int16_t *p_acc)
{
  uint8_t buf[14];


  if (!lsm6ds3trReadReg(LSM6DS3TR_OUT_TEMP_L, buf, sizeof(buf)))
    return false;

  *p_temp = (int16_t)(buf[0] | (buf[1] << 8));
  for (int i = 0; i < 3; i++)
  {
    p_gyro[i] = (int16_t)(buf[2 + i * 2] | (buf[3 + i * 2] << 8));
    p_acc[i]  = (int16_t)(buf[8 + i * 2] | (buf[9 + i * 2] << 8));
  }
  return true;
}

bool lsm6ds3trSetFifo(uint16_t watermark)
{
  if (watermark * LSM6DS3TR_FIFO_SAMPLE_WORDS >= LSM6DS3TR_FIFO_WORDS)
    return false;

  fifo_wtm = watermark;
  return lsm6ds3trWriteFifo();
}

// 앞 표본이 덜 읽혔으면(패턴 ≠ 0) 그 나머지를 버려 표본 경계에 맞춘 뒤, 다 찬 표본만 max 개까지 읽는다
//
bool lsm6ds3trReadFifo(imu_sample_t *p_buf, uint16_t max, uint16_t *p_count, uint16_t *p_level, bool *p_overrun)
{
  uint8_t  status[4];
  uint8_t  buf[FIFO_READ_MAX * LSM6DS3TR_FIFO_SAMPLE_WORDS * 2];
  uint16_t words;
  uint16_t pattern;
  uint16_t count;
  uint16_t done = 0;


  *p_count   = 0;
  *p_level   = 0;
  *p_overrun = false;

  if (!lsm6ds3trReadReg(LSM6DS3TR_FIFO_STATUS1, status, sizeof(status)))
    return false;

  if (status[1] & LSM6DS3TR_FIFO_OVER_RUN)
  {
    *p_overrun = true;
    return lsm6ds3trWriteFifo();
  }

  words   = status[0] | ((status[1] & 0x07) << 8);
  pattern = status[2] | ((status[3] & 0x03) << 8);
  if (pattern != 0)
  {
    uint16_t skip = LSM6DS3TR_FIFO_SAMPLE_WORDS - pattern;

    if (words < skip)
      return true;
    if (!lsm6ds3trReadReg(LSM6DS3TR_FIFO_DATA_OUT_L, buf, skip * 2))
      return false;
    words -= skip;
  }

  *p_level = words / LSM6DS3TR_FIFO_SAMPLE_WORDS;
  count    = cmin(*p_level, max);

  while (done < count)
  {
    uint16_t n = cmin(count - done, FIFO_READ_MAX);

    if (!lsm6ds3trReadReg(LSM6DS3TR_FIFO_DATA_OUT_L, buf, n * LSM6DS3TR_FIFO_SAMPLE_WORDS * 2))
      return false;

    for (uint16_t i = 0; i < n; i++)
    {
      const uint8_t *p = &buf[i * LSM6DS3TR_FIFO_SAMPLE_WORDS * 2];

      for (int j = 0; j < 3; j++)
      {
        p_buf[done + i].gyro[j] = (int16_t)(p[j * 2] | (p[j * 2 + 1] << 8));
        p_buf[done + i].acc[j]  = (int16_t)(p[6 + j * 2] | (p[7 + j * 2] << 8));
      }
    }
    done     += n;
    *p_count  = done;
  }
  return true;
}

bool lsm6ds3trReadTemp(int16_t *p_temp)
{
  uint8_t buf[2];


  if (!lsm6ds3trReadReg(LSM6DS3TR_OUT_TEMP_L, buf, sizeof(buf)))
    return false;

  *p_temp = (int16_t)(buf[0] | (buf[1] << 8));
  return true;
}

// ODR 0 = power-down (가속도 · 자이로 모두). 레지스터는 남으므로 ODR 만 되돌리면 된다
//
bool lsm6ds3trSetEnable(bool enable)
{
  bool pre = is_enable;


  is_enable = enable;
  if (!lsm6ds3trWriteCtrl(p_odr, p_acc, p_gyro))
  {
    is_enable = pre;
    return false;
  }
  return true;
}

// 바이패스로 한 번 두어 FIFO 를 비운 뒤 다시 켠다. INT1 도 FTH · 데이터 준비 중 하나로 바꾼다
//
bool lsm6ds3trWriteFifo(void)
{
  uint16_t fth = fifo_wtm * LSM6DS3TR_FIFO_SAMPLE_WORDS;


  if (!lsm6ds3trWriteReg(LSM6DS3TR_FIFO_CTRL5, LSM6DS3TR_FIFO_MODE_BYPASS))
    return false;

  if (fifo_wtm == 0 || p_odr == NULL)
    return lsm6ds3trWriteReg(LSM6DS3TR_INT1_CTRL, LSM6DS3TR_INT1_DRDY_XL);

  if (!lsm6ds3trWriteReg(LSM6DS3TR_FIFO_CTRL1, fth & 0xFF))
    return false;
  if (!lsm6ds3trWriteReg(LSM6DS3TR_FIFO_CTRL2, (fth >> 8) & 0x07))
    return false;
  if (!lsm6ds3trWriteReg(LSM6DS3TR_FIFO_CTRL3, (LSM6DS3TR_FIFO_DEC_1 << 3) | LSM6DS3TR_FIFO_DEC_1))
    return false;
  if (!lsm6ds3trWriteReg(LSM6DS3TR_FIFO_CTRL4, 0))
    return false;
  if (!lsm6ds3trWriteReg(LSM6DS3TR_INT1_CTRL, LSM6DS3TR_INT1_FTH))
    return false;
  return lsm6ds3trWriteReg(LSM6DS3TR_FIFO_CTRL5, (p_odr->code << 3) | LSM6DS3TR_FIFO_MODE_STREAM);
}

bool lsm6ds3trReadReg(uint8_t reg, uint8_t *p_data, uint32_t length)
{
  return i2cReadBytes(i2c_ch, LSM6DS3TR_I2C_ADDR, reg, p_data, length, I2C_TIMEOUT_MS);
}

bool lsm6ds3trWriteReg(uint8_t reg, uint8_t data)
{
  return i2cWriteByte(i2c_ch, LSM6DS3TR_I2C_ADDR, reg, data, I2C_TIMEOUT_MS);
}

bool lsm6ds3trUpdateReg(uint8_t reg, uint8_t mask, uint8_t data)
{
  uint8_t value;


  if (!lsm6ds3trReadReg(reg, &value, 1))
    return false;
  value = (value & ~mask) | (data & mask);
  return lsm6ds3trWriteReg(reg, value);
}

bool lsm6ds3trWriteCtrl(const lsm_tbl_t *p_odr_new, const lsm_tbl_t *p_acc_new, const lsm_tbl_t *p_gyro_new)
{
  uint8_t ctrl1_xl;
  uint8_t ctrl2_g;
  uint8_t odr;


  if (p_odr_new == NULL || p_acc_new == NULL || p_gyro_new == NULL)
    return false;

  odr      = is_enable ? p_odr_new->code : 0; // 재운 동안 바꾼 설정은 깨울 때 쓰인다
  ctrl1_xl = (odr << 4) | (p_acc_new->code << 2);
  ctrl2_g  = (odr << 4) | (p_gyro_new->code << 1);

  if (!lsm6ds3trUpdateReg(LSM6DS3TR_CTRL1_XL, CTRL1_XL_MASK, ctrl1_xl))
    return false;
  if (!lsm6ds3trUpdateReg(LSM6DS3TR_CTRL2_G, CTRL2_G_MASK, ctrl2_g))
    return false;

  p_odr  = p_odr_new;
  p_acc  = p_acc_new;
  p_gyro = p_gyro_new;

  if (fifo_wtm != 0)
    return lsm6ds3trWriteFifo();
  return true;
}

const lsm_tbl_t *lsm6ds3trFind(const lsm_tbl_t *p_tbl, uint32_t cnt, uint16_t value)
{
  for (uint32_t i = 0; i < cnt; i++)
  {
    if (p_tbl[i].value == value)
      return &p_tbl[i];
  }
  return NULL;
}

// 표는 작은 값부터. 요청 이상인 첫 값 (Zephyr lsm6dso_freq_to_odr_val 과 같다)
const lsm_tbl_t *lsm6ds3trFindUp(const lsm_tbl_t *p_tbl, uint32_t cnt, uint16_t value)
{
  for (uint32_t i = 0; i < cnt; i++)
  {
    if (p_tbl[i].value >= value)
      return &p_tbl[i];
  }
  return NULL;
}

const lsm_tbl_t *lsm6ds3trFindCode(const lsm_tbl_t *p_tbl, uint32_t cnt, uint8_t code)
{
  for (uint32_t i = 0; i < cnt; i++)
  {
    if (p_tbl[i].code == code)
      return &p_tbl[i];
  }
  return NULL;
}

bool lsm6ds3trInitReg(void)
{
  lsm6ds3trWriteReg(LSM6DS3TR_CTRL3_C, LSM6DS3TR_CTRL3_SW_RESET);
  delay(10);

  if (!lsm6ds3trWriteReg(LSM6DS3TR_CTRL3_C, LSM6DS3TR_CTRL3_BDU | LSM6DS3TR_CTRL3_IF_INC))
    return false;
  if (!lsm6ds3trWriteReg(LSM6DS3TR_DRDY_PULSE_CFG_G, LSM6DS3TR_DRDY_PULSED))
    return false;
  if (!lsm6ds3trWriteReg(LSM6DS3TR_INT1_CTRL, LSM6DS3TR_INT1_DRDY_XL))
    return false;

  return lsm6ds3trWriteCtrl(lsm6ds3trFindCode(odr_tbl, sizeof(odr_tbl) / sizeof(odr_tbl[0]), ODR_DEF),
                            lsm6ds3trFindCode(acc_tbl, sizeof(acc_tbl) / sizeof(acc_tbl[0]), ACC_FS_DEF),
                            lsm6ds3trFindCode(gyro_tbl, sizeof(gyro_tbl) / sizeof(gyro_tbl[0]), GYRO_FS_DEF));
}

// 핀 방향은 gpioInit() 이 정했다 (입력). 칩이 푸시풀로 몬다
//
void lsm6ds3trInitISR(void)
{
  gpio_add_raw_irq_handler(INT_PIN, lsm6ds3trISR);
  gpio_set_irq_enabled(INT_PIN, GPIO_IRQ_EDGE_RISE, true);
  irq_set_enabled(IO_IRQ_BANK0, true);
}


#if CLI_USE(HW_LSM6DS3TR)
void cliCmd(cli_args_t *args)
{
  bool    ret = false;
  uint8_t data;


  if (args->argc == 1 && args->isStr(0, "info"))
  {
    for (uint32_t i = 0; i < sizeof(knob_tbl) / sizeof(knob_tbl[0]); i++)
    {
      const lsm_knob_t *p_knob = &knob_tbl[i];

      if (lsm6ds3trReadReg(p_knob->reg, &data, 1))
        cliPrintf("%-12s : %d   (0x%02X[%d]) %s\n",
                  p_knob->p_name,
                  (data >> p_knob->shift) & ((1 << p_knob->bits) - 1),
                  p_knob->reg,
                  p_knob->shift,
                  p_knob->p_desc);
      else
        cliPrintf("%-12s : read fail\n", p_knob->p_name);
    }
    ret = true;
  }

  if (args->argc == 3 && args->isStr(0, "set"))
  {
    uint32_t value = args->getData(2);

    for (uint32_t i = 0; i < sizeof(knob_tbl) / sizeof(knob_tbl[0]); i++)
    {
      const lsm_knob_t *p_knob = &knob_tbl[i];
      uint8_t           mask   = ((1 << p_knob->bits) - 1) << p_knob->shift;

      if (!args->isStr(1, p_knob->p_name))
        continue;

      if (value >= (1U << p_knob->bits))
        cliPrintf("%s : 0 ~ %d\n", p_knob->p_name, (1 << p_knob->bits) - 1);
      else if (lsm6ds3trUpdateReg(p_knob->reg, mask, value << p_knob->shift))
        cliPrintf("%s = %d : OK\n", p_knob->p_name, (int)value);
      else
        cliPrintf("%s : Fail\n", p_knob->p_name);
      ret = true;
    }
    if (!ret)
    {
      cliPrintf("unknown : %s\n", args->getStr(1));
      ret = true;
    }
  }

  if (args->argc == 3 && args->isStr(0, "read"))
  {
    uint8_t reg = args->getData(1);
    uint8_t len = constrain(args->getData(2), 1, 16);

    for (int i = 0; i < len; i++)
    {
      if (!lsm6ds3trReadReg(reg + i, &data, 1))
      {
        cliPrintf("read fail\n");
        break;
      }
      cliPrintf("0x%02X : 0x%02X\n", reg + i, data);
    }
    ret = true;
  }

  if (args->argc == 3 && args->isStr(0, "write"))
  {
    uint8_t reg = args->getData(1);

    data = args->getData(2);
    cliPrintf("0x%02X = 0x%02X : %s\n", reg, data, lsm6ds3trWriteReg(reg, data) ? "OK" : "Fail");
    ret = true;
  }

  if (!ret)
  {
    cliPrintf("lsm6ds3tr info\n");
    cliPrintf("lsm6ds3tr set   name value\n");
    cliPrintf("lsm6ds3tr read  reg len\n");
    cliPrintf("lsm6ds3tr write reg data\n");
  }
}
#endif

#endif
