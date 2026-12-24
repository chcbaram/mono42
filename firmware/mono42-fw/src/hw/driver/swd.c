#include "swd.h"


#ifdef _USE_HW_SWD

#define PIN_DIO           MONO42_BLE_SWDIO_PIN
#define PIN_CLK           MONO42_BLE_SWCLK_PIN

#define ACK_OK            1
#define ACK_WAIT          2
#define ACK_FAULT         4
#define WAIT_RETRY_MAX    2000                // 한 번 약 25 us — 플래시 한 워드 쓰기 (최대 338 us) 를 넉넉히 넘는다

#define DP_ABORT          0x0                 // W
#define DP_DPIDR          0x0                 // R
#define DP_CTRL           0x4
#define DP_SELECT         0x8                 // W
#define DP_RDBUFF         0xC                 // R

#define AP_CSW            0x00
#define AP_TAR            0x04
#define AP_DRW            0x0C
#define CSW_WORD_INC      0x23000052          // 32 비트, 주소 자동 증가 (1 KB 경계에서 되돌아간다)

#define AP_MEM            0
#define AP_CTRL           1                   // nRF52 CTRL-AP
#define CTRL_RESET        0x00
#define CTRL_ERASEALL     0x04
#define CTRL_ERASESTATUS  0x08
#define CTRL_APPROTECT    0x0C                // b0 : 1 = 열림
#define CTRL_IDR          0xFC

#define DHCSR             0xE000EDF0
#define AIRCR             0xE000ED0C
#define NVMC_READY        0x4001E400
#define NVMC_CONFIG       0x4001E504
#define NVMC_ERASEPAGE    0x4001E508
#define FICR_CODESIZE     0x10000014
#define FICR_PART         0x10000100
#define FICR_VARIANT      0x10000104
#define UICR_PSELRESET    0x10001200
#define UICR_APPROTECT    0x10001208


static uint8_t  last_ack  = 0;
static uint32_t cur_sel   = 0xFFFFFFFF;




static inline void clkDelay(void)
{
  busy_wait_at_least_cycles(HW_SWD_HALF_CYCLES);
}

static inline void dioOut(void) { sio_hw->gpio_oe_set = 1U << PIN_DIO; }
static inline void dioIn(void)  { sio_hw->gpio_oe_clr = 1U << PIN_DIO; }

static void wrBits(uint32_t data, uint32_t bits)
{
  while (bits--)
  {
    if (data & 1)
      sio_hw->gpio_set = 1U << PIN_DIO;
    else
      sio_hw->gpio_clr = 1U << PIN_DIO;
    sio_hw->gpio_clr = 1U << PIN_CLK;
    clkDelay();
    sio_hw->gpio_set = 1U << PIN_CLK;         // 모듈은 오르는 끝에서 읽는다
    clkDelay();
    data >>= 1;
  }
}

static uint32_t rdBits(uint32_t bits)
{
  uint32_t data = 0;

  for (uint32_t i = 0; i < bits; i++)
  {
    sio_hw->gpio_clr = 1U << PIN_CLK;
    clkDelay();
    if (sio_hw->gpio_in & (1U << PIN_DIO))
      data |= 1U << i;
    sio_hw->gpio_set = 1U << PIN_CLK;
    clkDelay();
  }
  return data;
}

static bool transferOnce(bool ap, bool rd, uint8_t addr, uint32_t *p_data)
{
  uint32_t req = (ap ? 1 : 0) | (rd ? 2 : 0) | (addr & 0x0C);

  req = 0x81 | (req << 1) | ((uint32_t)__builtin_parity(req) << 5);
  dioOut();
  wrBits(req, 8);
  dioIn();
  rdBits(1);                                  // 방향 바꾸기
  last_ack = (uint8_t)rdBits(3);

  if (last_ack != ACK_OK)
  {
    rdBits(1);
    dioOut();
    if (last_ack != ACK_WAIT && last_ack != ACK_FAULT)
      wrBits(0, 32);                          // 답이 없다 — 자료 구간을 흘려 보낸다
    return false;
  }

  if (rd)
  {
    uint32_t data = rdBits(32);
    uint32_t par  = rdBits(1);

    rdBits(1);
    dioOut();
    wrBits(0, 8);
    if (par != (uint32_t)__builtin_parity(data))
    {
      last_ack = 0;
      return false;
    }
    *p_data = data;
  }
  else
  {
    rdBits(1);
    dioOut();
    wrBits(*p_data, 32);
    wrBits((uint32_t)__builtin_parity(*p_data), 1);
    wrBits(0, 8);
  }
  return true;
}

static bool transfer(bool ap, bool rd, uint8_t addr, uint32_t *p_data)
{
  for (int i = 0; i < WAIT_RETRY_MAX; i++)
  {
    if (transferOnce(ap, rd, addr, p_data))
      return true;
    if (last_ack != ACK_WAIT)
      break;
  }
  if (last_ack == ACK_FAULT || last_ack == ACK_WAIT)
  {
    uint8_t  ack = last_ack;
    uint32_t clr = 0x1F;                      // 붙은 오류 지우기 · 걸린 전송 버리기

    transferOnce(false, false, DP_ABORT, &clr);
    last_ack = ack;
  }
  return false;
}

static bool dpWrite(uint8_t addr, uint32_t data) { return transfer(false, false, addr, &data); }
static bool dpRead(uint8_t addr, uint32_t *p)    { return transfer(false, true, addr, p); }

static bool apSelect(uint8_t ap, uint8_t reg)
{
  uint32_t sel = ((uint32_t)ap << 24) | (reg & 0xF0);

  if (sel == cur_sel)
    return true;
  if (!dpWrite(DP_SELECT, sel))
    return false;
  cur_sel = sel;
  return true;
}

static bool apWrite(uint8_t ap, uint8_t reg, uint32_t data)
{
  return apSelect(ap, reg) && transfer(true, false, reg, &data);
}

static bool apRead(uint8_t ap, uint8_t reg, uint32_t *p)
{
  uint32_t dummy;

  return apSelect(ap, reg) && transfer(true, true, reg, &dummy) && dpRead(DP_RDBUFF, p);
}

static bool memWrite(uint32_t addr, uint32_t data)
{
  uint32_t dummy;

  // RDBUFF 읽기로 쓰기가 끝난 것까지 본다 (버스 오류면 FAULT)
  return apWrite(AP_MEM, AP_TAR, addr) && apWrite(AP_MEM, AP_DRW, data) && dpRead(DP_RDBUFF, &dummy);
}

static bool memRead(uint32_t addr, uint32_t *p)
{
  return apWrite(AP_MEM, AP_TAR, addr) && apRead(AP_MEM, AP_DRW, p);
}

static bool lineReset(void)
{
  uint32_t id;

  dioOut();
  wrBits(0xFFFFFFFF, 32);
  wrBits(0xFFFFFFFF, 28);
  wrBits(0xE79E, 16);                         // JTAG → SWD
  wrBits(0xFFFFFFFF, 32);
  wrBits(0xFFFFFFFF, 28);
  wrBits(0, 8);
  cur_sel = 0xFFFFFFFF;
  return dpRead(DP_DPIDR, &id);
}

static bool powerUp(void)
{
  uint32_t st;

  if (!dpWrite(DP_ABORT, 0x1E) || !dpWrite(DP_SELECT, 0))
    return false;
  cur_sel = 0;
  if (!dpWrite(DP_CTRL, 0x50000000))
    return false;
  for (int i = 0; i < 100; i++)
  {
    if (dpRead(DP_CTRL, &st) && (st & 0xA0000000) == 0xA0000000)
      return true;
    delay(1);
  }
  return false;
}

bool swdOpen(void)
{
  gpio_init(PIN_CLK);
  gpio_init(PIN_DIO);
  gpio_put(PIN_CLK, 1);
  gpio_put(PIN_DIO, 1);
  gpio_disable_pulls(PIN_CLK);
  gpio_pull_up(PIN_DIO);
  gpio_set_dir(PIN_CLK, GPIO_OUT);
  gpio_set_dir(PIN_DIO, GPIO_OUT);

  for (int i = 0; i < 3; i++)
  {
    if (lineReset() && powerUp())
      return true;
  }
  swdClose();
  return false;
}

void swdClose(void)
{
  uint8_t ack = last_ack;

  if (cur_sel != 0xFFFFFFFF)
    dpWrite(DP_CTRL, 0);                      // 디버그 전원 요청을 놓는다
  last_ack = ack;
  cur_sel  = 0xFFFFFFFF;
  gpio_set_dir(PIN_CLK, GPIO_IN);
  gpio_set_dir(PIN_DIO, GPIO_IN);
  gpio_disable_pulls(PIN_CLK);
  gpio_disable_pulls(PIN_DIO);
}

uint8_t swdGetAck(void)
{
  return last_ack;
}

bool swdNrfInfo(swd_nrf_info_t *p)
{
  uint32_t v;

  memset(p, 0, sizeof(*p));
  if (!dpRead(DP_DPIDR, &p->dpidr) || !apRead(AP_CTRL, CTRL_IDR, &p->ctrl_idr) || !apRead(AP_CTRL, CTRL_APPROTECT, &v))
    return false;
  p->is_locked = (v & 1) == 0;
  if (p->is_locked)
    return true;

  if (!apWrite(AP_MEM, AP_CSW, CSW_WORD_INC))
    return false;
  if (!memRead(FICR_CODESIZE, &v))
    return false;
  p->flash_kb = v * (SWD_NRF_PAGE / 1024);
  return memRead(FICR_PART, &p->part) && memRead(FICR_VARIANT, &p->variant) &&
         memRead(UICR_APPROTECT, &p->uicr_approtect) && memRead(UICR_PSELRESET, &p->uicr_pselreset) &&
         memRead(0, &p->vector[0]) && memRead(4, &p->vector[1]);
}

static bool nvmcWait(uint32_t timeout_ms)
{
  uint32_t pre = millis(), v;

  while (millis() - pre < timeout_ms)
  {
    if (memRead(NVMC_READY, &v) && (v & 1))
      return true;
  }
  return false;
}

static bool nvmcMode(uint32_t mode)           // 0 읽기 · 1 쓰기 · 2 지우기
{
  return memWrite(NVMC_CONFIG, mode) && nvmcWait(10);
}

bool swdNrfHalt(void)
{
  uint32_t v;

  if (!apWrite(AP_MEM, AP_CSW, CSW_WORD_INC))
    return false;
  for (int i = 0; i < 10; i++)
  {
    if (memWrite(DHCSR, 0xA05F0003) && memRead(DHCSR, &v) && (v & (1U << 17)))
      return true;
    delay(1);
  }
  return false;
}

bool swdNrfUnlock(void)
{
  uint32_t v, pre;

  if (!apWrite(AP_CTRL, CTRL_ERASEALL, 1))
    return false;
  pre = millis();
  delay(10);
  do
  {
    if (apRead(AP_CTRL, CTRL_ERASESTATUS, &v) && v == 0)
      break;
    if (millis() - pre > 2000)
      return false;
    delay(5);
  } while (1);

  apWrite(AP_CTRL, CTRL_ERASEALL, 0);
  apWrite(AP_CTRL, CTRL_RESET, 1);
  delay(1);
  apWrite(AP_CTRL, CTRL_RESET, 0);
  delay(5);
  if (!lineReset() || !powerUp())
    return false;
  if (!apRead(AP_CTRL, CTRL_APPROTECT, &v) || (v & 1) == 0)
    return false;

  // 새 칩 (Fxx) 은 UICR 가 비어 있으면 다음 리셋에 다시 잠긴다 → HwDisabled 0x5A 를 써 둔다
  return swdNrfHalt() && nvmcMode(1) && memWrite(UICR_APPROTECT, 0xFFFFFF5A) && nvmcWait(10) && nvmcMode(0);
}

bool swdNrfErasePage(uint32_t addr)
{
  return nvmcMode(2) && memWrite(NVMC_ERASEPAGE, addr) && nvmcWait(200) && nvmcMode(0);
}

bool swdNrfWrite(uint32_t addr, const uint8_t *p_data, uint32_t length)
{
  uint32_t dummy;
  bool     ret = true;

  if (!nvmcMode(1))
    return false;
  for (uint32_t i = 0; ret && i < length; i += 4)
  {
    uint32_t w = 0xFFFFFFFF;

    memcpy(&w, &p_data[i], length - i < 4 ? length - i : 4);
    if (i == 0 || ((addr + i) & 0x3FF) == 0)
      ret = apWrite(AP_MEM, AP_TAR, addr + i);
    ret = ret && apWrite(AP_MEM, AP_DRW, w);  // 앞 워드를 쓰는 중이면 WAIT — transfer() 가 다시 한다
  }
  ret = ret && dpRead(DP_RDBUFF, &dummy) && nvmcWait(10);
  return nvmcMode(0) && ret;
}

bool swdNrfRead(uint32_t addr, uint8_t *p_data, uint32_t length)
{
  uint32_t v;

  for (uint32_t i = 0; i < length; i += 4)
  {
    // 읽기는 한 번 늦게 나온다. 1 KB 마다 주소를 다시 주고 첫 값을 미리 부른다
    if (i == 0 || ((addr + i) & 0x3FF) == 0)
    {
      if (!apWrite(AP_MEM, AP_TAR, addr + i) || !transfer(true, true, AP_DRW, &v))
        return false;
    }
    if (((addr + i + 4) & 0x3FF) == 0 || i + 4 >= length)
    {
      if (!dpRead(DP_RDBUFF, &v))
        return false;
    }
    else if (!transfer(true, true, AP_DRW, &v))
    {
      return false;
    }
    memcpy(&p_data[i], &v, length - i < 4 ? length - i : 4);
  }
  return true;
}

bool swdNrfRd32(uint32_t addr, uint32_t *p_data)
{
  return apWrite(AP_MEM, AP_CSW, CSW_WORD_INC) && memRead(addr, p_data);
}

bool swdNrfRun(void)
{
  // 멈춤을 풀고 CTRL-AP 로 리셋 — 디버그 모드에서 완전히 빠져나온다
  bool ret = memWrite(DHCSR, 0xA05F0000);

  ret &= apWrite(AP_CTRL, CTRL_RESET, 1);
  delay(1);
  ret &= apWrite(AP_CTRL, CTRL_RESET, 0);
  return ret;
}

#endif
