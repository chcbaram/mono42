/*
 * ft3269.c — FocalTech FT3269 정전식 터치 (34, 당겨서)
 *
 * 출처: LCD 제조사 osptek 예제 (github.com/osptek/display-rlcd-4.2inch-300x400,
 *       examples/esp32s3-4.2-st7305-bringup/main/ft3269_touch). 레지스터는 FocalTech 공통 배치.
 *
 *   I2C 0x38, 100 kHz (제조사 예제 값). 버스 = HW_TOUCH_I2C_CH (I2C1, LCD 커넥터)
 *   리셋: Low 가 리셋. High 2 ms → Low 20 ms → High, 300 ms 기다린 뒤 칩 ID
 *   0x02       : 점 개수 (아래 4 비트)
 *   0x03 ~     : 점마다 6 바이트 — [0] event(7:6) · x(11:8), [1] x(7:0), [2] id(7:4) · y(11:8), [3] y(7:0)
 *   0xA3       : 칩 ID
 *   0xA5 = 0   : 전원 모드 active
 *
 *   0xA4 = 0   : INT 를 누르는 동안 Low 로 (기본 01 은 보고마다 펄스)
 *
 * 리셋 핀은 gpio 채널 GPIO_TP_RST, INT 는 GPIO_TP_INT. INT 가 High 면 읽지 않는다 (ft3269GetInfo).
 */
#include "touch/ft3269.h"


#ifdef _USE_HW_TOUCH
#include "i2c.h"
#include "gpio.h"


#define FT_ADDR             0x38
#define FT_I2C_KHZ          100
#define FT_TIMEOUT_MS       10

#define FT_REG_TD_STATUS    0x02
#define FT_REG_TOUCH1_XH    0x03
#define FT_REG_CHIP_ID      0xA3
#define FT_REG_G_MODE       0xA4
#define FT_REG_POWER_MODE   0xA5

#define FT_RECORD_BYTES     6

static bool    is_init = false;
static uint8_t chip_id = 0;
static uint32_t skip_cnt   = 0;              // INT 가 High 라 읽지 않은 수
static uint8_t  last_count = 0;




bool ft3269Init(void)
{
  uint8_t ch = HW_TOUCH_I2C_CH;

  if (!i2cIsBegin(ch))
    i2cBegin(ch, FT_I2C_KHZ);

  gpioPinWrite(GPIO_TP_RST, _DEF_HIGH);
  delay(2);
  gpioPinWrite(GPIO_TP_RST, _DEF_LOW);
  delay(20);
  gpioPinWrite(GPIO_TP_RST, _DEF_HIGH);
  delay(300);

  is_init = i2cReadByte(ch, FT_ADDR, FT_REG_CHIP_ID, &chip_id, FT_TIMEOUT_MS);
  if (is_init)
  {
    i2cWriteByte(ch, FT_ADDR, FT_REG_POWER_MODE, 0x00, FT_TIMEOUT_MS);
    i2cWriteByte(ch, FT_ADDR, FT_REG_G_MODE, 0x00, FT_TIMEOUT_MS);      // INT: 누르는 동안 Low 유지 (기본 01 = 펄스)
  }

  logPrintf("[%s] ft3269Init()\n", is_init ? "OK" : "E_");
  if (is_init)
    logPrintf("     i2c ch%d addr 0x%02X, chip id 0x%02X\n", ch + 1, FT_ADDR, chip_id);
  return is_init;
}

bool ft3269IsInit(void)
{
  return is_init;
}

uint8_t ft3269GetChipId(void)
{
  return chip_id;
}

bool ft3269ReadReg(uint8_t reg, uint8_t *p_data, uint32_t length)
{
  return i2cReadBytes(HW_TOUCH_I2C_CH, FT_ADDR, reg, p_data, length, FT_TIMEOUT_MS);
}

static bool ft3269ReadInfo(ft3269_info_t *p_info);

// INT 가 High 이고 앞에도 터치가 없었으면 I2C 를 읽지 않는다.
// 늘 20 ms 마다 읽으면 칩이 가끔 NACK 한다 (약 1 ~ 2 %, 34-touch.md). INT 를 보면 쉬는 동안은 아예 묻지 않는다.
// INT 가 High 로 돌아온 뒤 한 번은 읽어 뗀 것 (count 0) 을 받는다.
bool ft3269GetInfo(ft3269_info_t *p_info)
{
  if (gpioPinRead(GPIO_TP_INT) == _DEF_HIGH && last_count == 0)
  {
    p_info->count = 0;
    skip_cnt++;
    return is_init;
  }

  bool ret = ft3269ReadInfo(p_info);
  if (ret)
    last_count = p_info->count;
  else if (gpioPinRead(GPIO_TP_INT) == _DEF_HIGH)
    last_count = 0;                         // 뗀 뒤 읽기가 실패해도 다음에는 쉰다
  return ret;
}

uint32_t ft3269GetSkipCount(void)
{
  return skip_cnt;
}

bool ft3269ReadInfo(ft3269_info_t *p_info)
{
  uint8_t status;
  uint8_t raw[FT_RECORD_BYTES * FT3269_MAX_POINT];

  p_info->count = 0;
  if (!is_init)
    return false;

  if (!ft3269ReadReg(FT_REG_TD_STATUS, &status, 1))
    return false;

  uint8_t count = status & 0x0F;
  if (count == 0)
    return true;
  if (count > FT3269_MAX_POINT)
    return false;                           // 잘못 읽은 값

  if (!ft3269ReadReg(FT_REG_TOUCH1_XH, raw, FT_RECORD_BYTES * count))
    return false;

  for (uint32_t i = 0; i < count; i++)
  {
    uint8_t *p = &raw[i * FT_RECORD_BYTES];

    p_info->point[i].event = p[0] >> 6;
    p_info->point[i].x     = ((uint16_t)(p[0] & 0x0F) << 8) | p[1];
    p_info->point[i].id    = p[2] >> 4;
    p_info->point[i].y     = ((uint16_t)(p[2] & 0x0F) << 8) | p[3];
  }
  p_info->count = count;
  return true;
}

#endif
