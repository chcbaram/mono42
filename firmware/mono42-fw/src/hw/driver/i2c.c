/*
 * i2c.c — I2C0 · I2C1 (34 터치를 당겨 할 때 들임)
 *
 * 헤더는 공용 i2c.h (64 개 프로젝트 판) 그대로. 바탕은 baram-hola-mini 의 RP 판 i2c.c.
 *
 *   _DEF_I2C1 = i2c0 (GPIO4 SDA · GPIO5 SCL) : IMU · RTC · 연료 게이지 (34)
 *   _DEF_I2C2 = i2c1 (GPIO14 SDA · GPIO15 SCL) : 터치 FT3269 (LCD 커넥터)
 *
 * hola-mini 판에서 바꾼 것
 *   - 버스마다 잠금 (FreeRTOS mutex, 스케줄러가 돌 때만). 버스 하나를 여러 스레드가 쓸 수 있다
 *   - 실패하면 err 수를 센다 (원래는 세지 않았다)
 *   - i2cIsDeviceReady 에 시간 제한 (원래는 i2c_read_blocking 이라 버스가 걸리면 멈췄다)
 *   - delayUs 는 busy_wait_us (원래는 빈 루프 1000 번 × us)
 *   - reg_addr 는 바이트로 꺼내 보낸다 (원래는 uint16_t 주소를 그대로 — 리틀 엔디안이라 우연히 맞았다)
 */
#include "i2c.h"


#ifdef _USE_HW_I2C
#include "cli.h"
#include "hardware/i2c.h"
#include "FreeRTOS.h"
#include "semphr.h"
#include <string.h>


#if CLI_USE(HW_I2C)
static void cliI2C(cli_args_t *args);
#endif

typedef struct
{
  i2c_inst_t *h_i2c;
  uint32_t    sda_pin;
  uint32_t    scl_pin;
} i2c_tbl_t;

static const i2c_tbl_t i2c_tbl[I2C_MAX_CH] =
{
  {i2c0, MONO42_I2C0_SDA_PIN, MONO42_I2C0_SCL_PIN},
  {i2c1, MONO42_I2C1_SDA_PIN, MONO42_I2C1_SCL_PIN},
};

static bool              is_init = false;
static bool              is_begin[I2C_MAX_CH];
static uint32_t          i2c_timeout[I2C_MAX_CH];
static uint32_t          i2c_errcount[I2C_MAX_CH];
static uint32_t          i2c_freq[I2C_MAX_CH];
static uint32_t          i2c_baud[I2C_MAX_CH];          // 실제 속도 (i2c_init 이 돌려준다)
static SemaphoreHandle_t mutex[I2C_MAX_CH];

static bool i2cReservedAddr(uint8_t addr);


static void lock(uint8_t ch)
{
  if (mutex[ch] != NULL && rtosIsRunning()) xSemaphoreTake(mutex[ch], portMAX_DELAY);
}

static void unLock(uint8_t ch)
{
  if (mutex[ch] != NULL && rtosIsRunning()) xSemaphoreGive(mutex[ch]);
}

static bool result(uint8_t ch, bool ok)
{
  if (!ok)
    i2c_errcount[ch]++;
  return ok;
}



bool i2cInit(void)
{
  for (int i = 0; i < I2C_MAX_CH; i++)
  {
    i2c_timeout[i]  = 10;
    i2c_errcount[i] = 0;
    i2c_freq[i]     = 0;
    is_begin[i]     = false;
    mutex[i]        = xSemaphoreCreateMutex();
  }

  is_init = true;
  logPrintf("[OK] i2cInit()\n");

#if CLI_USE(HW_I2C)
  cliAdd("i2c", cliI2C);
#endif
  return true;
}

bool i2cIsInit(void)
{
  return is_init;
}

bool i2cBegin(uint8_t ch, uint32_t freq_khz)
{
  if (ch >= I2C_MAX_CH)
    return false;

  lock(ch);
  i2c_freq[ch] = freq_khz;
  i2cReset(ch);

  i2c_baud[ch] = i2c_init(i2c_tbl[ch].h_i2c, freq_khz * 1000);
  gpio_set_function(i2c_tbl[ch].scl_pin, GPIO_FUNC_I2C);
  gpio_set_function(i2c_tbl[ch].sda_pin, GPIO_FUNC_I2C);
  gpio_pull_up(i2c_tbl[ch].scl_pin);
  gpio_pull_up(i2c_tbl[ch].sda_pin);
  is_begin[ch] = true;
  unLock(ch);

  return true;
}

bool i2cIsBegin(uint8_t ch)
{
  if (ch >= I2C_MAX_CH)
    return false;
  return is_begin[ch];
}

// 버스가 걸렸을 때 (장치가 SDA 를 잡고 있을 때) SCL 9 번 + STOP 으로 풀어 준다
void i2cReset(uint8_t ch)
{
  const i2c_tbl_t *p = &i2c_tbl[ch];

  gpio_init(p->scl_pin);
  gpio_init(p->sda_pin);
  gpio_put(p->scl_pin, 1);
  gpio_put(p->sda_pin, 1);
  gpio_set_dir(p->scl_pin, GPIO_OUT);
  gpio_set_dir(p->sda_pin, GPIO_OUT);
  busy_wait_us(5);

  for (int i = 0; i < 9; i++)
  {
    gpio_put(p->scl_pin, 0);
    busy_wait_us(5);
    gpio_put(p->scl_pin, 1);
    busy_wait_us(5);
  }

  gpio_put(p->scl_pin, 0);
  busy_wait_us(5);
  gpio_put(p->sda_pin, 0);
  busy_wait_us(5);
  gpio_put(p->scl_pin, 1);
  busy_wait_us(5);
  gpio_put(p->sda_pin, 1);
}

bool i2cIsDeviceReady(uint8_t ch, uint8_t dev_addr)
{
  uint8_t rx_data;
  bool    ret;

  if (ch >= I2C_MAX_CH || !is_begin[ch] || i2cReservedAddr(dev_addr))
    return false;

  lock(ch);
  ret = i2c_read_timeout_us(i2c_tbl[ch].h_i2c, dev_addr, &rx_data, 1, false, 2000) == 1;
  unLock(ch);
  return ret;
}

bool i2cRecovery(uint8_t ch)
{
  if (ch >= I2C_MAX_CH)
    return false;
  return i2cBegin(ch, i2c_freq[ch]);
}

static bool readReg(uint8_t ch, uint16_t dev_addr, const uint8_t *p_reg, uint32_t reg_len,
                    uint8_t *p_data, uint32_t length, uint32_t timeout)
{
  bool ret = false;

  if (ch >= I2C_MAX_CH || !is_begin[ch])
    return false;

  lock(ch);
  if (i2c_write_timeout_us(i2c_tbl[ch].h_i2c, dev_addr, p_reg, reg_len, true, timeout * 1000) == (int)reg_len)
  {
    ret = i2c_read_timeout_us(i2c_tbl[ch].h_i2c, dev_addr, p_data, length, false, timeout * 1000) == (int)length;
  }
  unLock(ch);
  return result(ch, ret);
}

static bool writeReg(uint8_t ch, uint16_t dev_addr, const uint8_t *p_reg, uint32_t reg_len,
                     const uint8_t *p_data, uint32_t length, uint32_t timeout)
{
  uint8_t tx_buf[2 + length];
  bool    ret;

  if (ch >= I2C_MAX_CH || !is_begin[ch])
    return false;

  memcpy(tx_buf, p_reg, reg_len);
  memcpy(&tx_buf[reg_len], p_data, length);

  lock(ch);
  ret = i2c_write_timeout_us(i2c_tbl[ch].h_i2c, dev_addr, tx_buf, reg_len + length, false, timeout * 1000) ==
        (int)(reg_len + length);
  unLock(ch);
  return result(ch, ret);
}

bool i2cReadByte(uint8_t ch, uint16_t dev_addr, uint16_t reg_addr, uint8_t *p_data, uint32_t timeout)
{
  return i2cReadBytes(ch, dev_addr, reg_addr, p_data, 1, timeout);
}

bool i2cReadBytes(uint8_t ch, uint16_t dev_addr, uint16_t reg_addr, uint8_t *p_data, uint32_t length, uint32_t timeout)
{
  uint8_t reg = (uint8_t)reg_addr;
  return readReg(ch, dev_addr, &reg, 1, p_data, length, timeout);
}

bool i2cReadA16Bytes(uint8_t ch, uint16_t dev_addr, uint16_t reg_addr, uint8_t *p_data, uint32_t length, uint32_t timeout)
{
  uint8_t reg[2] = {(uint8_t)(reg_addr >> 8), (uint8_t)reg_addr};
  return readReg(ch, dev_addr, reg, 2, p_data, length, timeout);
}

bool i2cWriteByte(uint8_t ch, uint16_t dev_addr, uint16_t reg_addr, uint8_t data, uint32_t timeout)
{
  return i2cWriteBytes(ch, dev_addr, reg_addr, &data, 1, timeout);
}

bool i2cWriteBytes(uint8_t ch, uint16_t dev_addr, uint16_t reg_addr, uint8_t *p_data, uint32_t length, uint32_t timeout)
{
  uint8_t reg = (uint8_t)reg_addr;
  return writeReg(ch, dev_addr, &reg, 1, p_data, length, timeout);
}

bool i2cWriteA16Bytes(uint8_t ch, uint16_t dev_addr, uint16_t reg_addr, uint8_t *p_data, uint32_t length, uint32_t timeout)
{
  uint8_t reg[2] = {(uint8_t)(reg_addr >> 8), (uint8_t)reg_addr};
  return writeReg(ch, dev_addr, reg, 2, p_data, length, timeout);
}

bool i2cReadData(uint8_t ch, uint16_t dev_addr, uint8_t *p_data, uint32_t length, uint32_t timeout)
{
  bool ret;

  if (ch >= I2C_MAX_CH || !is_begin[ch])
    return false;

  lock(ch);
  ret = i2c_read_timeout_us(i2c_tbl[ch].h_i2c, dev_addr, p_data, length, false, timeout * 1000) == (int)length;
  unLock(ch);
  return result(ch, ret);
}

bool i2cWriteData(uint8_t ch, uint16_t dev_addr, uint8_t *p_data, uint32_t length, uint32_t timeout)
{
  bool ret;

  if (ch >= I2C_MAX_CH || !is_begin[ch])
    return false;

  lock(ch);
  ret = i2c_write_timeout_us(i2c_tbl[ch].h_i2c, dev_addr, p_data, length, false, timeout * 1000) == (int)length;
  unLock(ch);
  return result(ch, ret);
}

void i2cSetTimeout(uint8_t ch, uint32_t timeout)
{
  if (ch < I2C_MAX_CH)
    i2c_timeout[ch] = timeout;
}

uint32_t i2cGetTimeout(uint8_t ch)
{
  return (ch < I2C_MAX_CH) ? i2c_timeout[ch] : 0;
}

void i2cClearErrCount(uint8_t ch)
{
  if (ch < I2C_MAX_CH)
    i2c_errcount[ch] = 0;
}

uint32_t i2cGetErrCount(uint8_t ch)
{
  return (ch < I2C_MAX_CH) ? i2c_errcount[ch] : 0;
}

bool i2cReservedAddr(uint8_t addr)
{
  return (addr & 0x78) == 0 || (addr & 0x78) == 0x78;
}




#if CLI_USE(HW_I2C)
void cliI2C(cli_args_t *args)
{
  bool     ret = false;
  uint8_t  ch;
  uint16_t dev_addr;
  uint16_t reg_addr;
  uint16_t length;
  uint8_t  data;

  if (args->argc == 1 && args->isStr(0, "info"))
  {
    for (int i = 0; i < I2C_MAX_CH; i++)
    {
      cliPrintf("ch%d  i2c%d  sda %2d scl %2d  begin %s  %3d kHz  err %d\n", i + 1, i,
                (int)i2c_tbl[i].sda_pin, (int)i2c_tbl[i].scl_pin, is_begin[i] ? "yes" : "no ",
                is_begin[i] ? (int)(i2c_baud[i] / 1000) : 0, (int)i2c_errcount[i]);
    }
    ret = true;
  }

  if (args->argc == 2 && args->isStr(0, "scan"))
  {
    ch = constrain(args->getData(1), 1, I2C_MAX_CH) - 1;
    if (!is_begin[ch])
      i2cBegin(ch, 100);

    uint32_t found = 0;
    for (uint32_t i = 0x08; i < 0x78; i++)
    {
      if (i2cIsDeviceReady(ch, i))
      {
        cliPrintf("I2C CH%d Addr 0x%02X : OK\n", ch + 1, (int)i);
        found++;
      }
    }
    cliPrintf("I2C CH%d %d device(s)\n", ch + 1, (int)found);
    ret = true;
  }

  if (args->argc == 3 && args->isStr(0, "begin"))
  {
    ch = constrain(args->getData(1), 1, I2C_MAX_CH) - 1;
    cliPrintf("I2C CH%d Begin %s\n", ch + 1, i2cBegin(ch, args->getData(2)) ? "OK" : "Fail");
    ret = true;
  }

  if (args->argc == 5 && args->isStr(0, "read"))
  {
    ch       = constrain(args->getData(1), 1, I2C_MAX_CH) - 1;
    dev_addr = args->getData(2);
    reg_addr = args->getData(3);
    length   = args->getData(4);

    for (uint32_t i = 0; i < length; i++)
    {
      if (i2cReadByte(ch, dev_addr, reg_addr + i, &data, 100))
      {
        cliPrintf("%d I2C - 0x%02X : 0x%02X\n", ch + 1, reg_addr + i, data);
      }
      else
      {
        cliPrintf("%d I2C - Fail\n", ch + 1);
        break;
      }
    }
    ret = true;
  }

  if (args->argc == 5 && args->isStr(0, "write"))
  {
    ch       = constrain(args->getData(1), 1, I2C_MAX_CH) - 1;
    dev_addr = args->getData(2);
    reg_addr = args->getData(3);
    data     = args->getData(4);

    if (i2cWriteByte(ch, dev_addr, reg_addr, data, 100))
      cliPrintf("%d I2C - 0x%02X : 0x%02X\n", ch + 1, reg_addr, data);
    else
      cliPrintf("%d I2C - Fail\n", ch + 1);
    ret = true;
  }

  if (!ret)
  {
    cliPrintf("i2c info\n");
    cliPrintf("i2c begin ch[1~%d] khz\n", I2C_MAX_CH);
    cliPrintf("i2c scan ch[1~%d]\n", I2C_MAX_CH);
    cliPrintf("i2c read ch dev_addr reg_addr length\n");
    cliPrintf("i2c write ch dev_addr reg_addr data\n");
  }
}
#endif

#endif
