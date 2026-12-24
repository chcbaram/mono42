#include "service/rf/rf_flash.h"
#include "service/rf/rf.h"


#define RF_SKIP_MAX       16                      // 한 걸음에 같은 페이지는 이만큼까지 이어서 본다 (읽기만 하면 빠르다)

static volatile bool   is_lock = false;
static uint16_t        lock_err;
static const uint8_t  *p_src;
static uint32_t        src_len;
static uint32_t        src_ofs;
static uint32_t        wr_cnt;
static uint8_t         rd_buf[SWD_NRF_PAGE] PSRAM_BSS;




bool rfSwdLock(void)
{
  bool is_mine = false;

  taskENTER_CRITICAL();
  if (!is_lock)
    is_lock = is_mine = true;
  taskEXIT_CRITICAL();

  lock_err = ERR_RF_BUSY;
  if (!is_mine)
    return false;
  if (rfHold(true))
  {
    if (swdOpen())
      return true;
    lock_err = ERR_RF_NO_MODULE;
    rfHold(false);
  }
  is_lock = false;
  return false;
}

uint16_t rfSwdLockErr(void)
{
  return lock_err;
}

void rfSwdUnlock(void)
{
  swdClose();
  rfHold(false);
  is_lock = false;
}

// 첫 두 워드가 nRF52840 의 SRAM (256 KB) 안 스택 · 이미지 안 Thumb 주소여야 한다. RP2350 이미지를 잘못 고른 것을 막는다
bool rfImageIsOk(const uint8_t *p_img, uint32_t length)
{
  uint32_t v[2];

  if (length <= 256 || length > RF_IMAGE_MAX)
    return false;
  memcpy(v, p_img, sizeof(v));
  return v[0] > 0x20000000 && v[0] <= 0x20040000 && (v[0] & 3) == 0 && (v[1] & 1) == 1 && v[1] < length;
}

uint16_t rfFlashBegin(const uint8_t *p_img, uint32_t length, bool unlock)
{
  swd_nrf_info_t si;
  uint16_t       err = OK;

  if (!rfImageIsOk(p_img, length))
    return ERR_RF_BAD_IMAGE;
  if (!rfSwdLock())
    return lock_err;

  if (!swdNrfInfo(&si))
    err = ERR_RF_NO_MODULE;
  else if (si.is_locked && !unlock)
    err = ERR_RF_LOCKED;
  else if (si.is_locked && !(swdNrfUnlock() && swdNrfInfo(&si)))
    err = ERR_RF_LOCKED;
  else if (si.part != 0x52840)
    err = ERR_RF_NO_MODULE;
  else if (!swdNrfHalt())
    err = ERR_RF_WRITE;

  if (err != OK)
  {
    rfSwdUnlock();
    return err;
  }
  p_src   = p_img;
  src_len = length;
  src_ofs = 0;
  wr_cnt  = 0;
  return OK;
}

bool rfFlashStep(rf_flash_prog_t *p_prog, uint16_t *p_err)
{
  bool ok = true, is_wr = false;

  for (int k = 0; ok && !is_wr && k < RF_SKIP_MAX && src_ofs < src_len; k++)
  {
    uint32_t       n = src_len - src_ofs < SWD_NRF_PAGE ? src_len - src_ofs : SWD_NRF_PAGE;
    const uint8_t *p = &p_src[src_ofs];

    ok = swdNrfRead(src_ofs, rd_buf, n);
    if (ok && memcmp(rd_buf, p, n) != 0)
    {
      is_wr = true;
      ok    = swdNrfErasePage(src_ofs) && swdNrfWrite(src_ofs, p, n) && swdNrfRead(src_ofs, rd_buf, n) && memcmp(rd_buf, p, n) == 0;
      wr_cnt++;
    }
    if (ok)
      src_ofs += n;
  }

  p_prog->total   = (src_len + SWD_NRF_PAGE - 1) / SWD_NRF_PAGE;
  p_prog->done    = (src_ofs + SWD_NRF_PAGE - 1) / SWD_NRF_PAGE;
  p_prog->written = wr_cnt;
  *p_err          = ok ? OK : ERR_RF_WRITE;
  if (ok && src_ofs < src_len)
    return false;

  if (ok)                                         // 실패하면 멈춘 채로 둔다 — 반만 쓴 이미지를 돌리지 않는다
    swdNrfRun();
  rfSwdUnlock();
  return true;
}
