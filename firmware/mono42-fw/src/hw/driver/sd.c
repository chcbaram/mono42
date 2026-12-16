/*
 * sd.c — microSD 4비트 (32)
 *
 * 공용 sd.h (11_game 판) 그대로. 통신은 lib/sdio_rp2350 (PIO + DMA), 카드 초기화와 읽기 · 쓰기 순서는 여기.
 *
 * ★ rp2350_sdio_* 는 모두 코어 SD_CORE 에서 부른다.
 *   라이브러리는 전송을 시킨 쪽과 DMA 인터럽트가 같은 코어라고 가정한다 (잠금이 없다). 코어가 다르면
 *   poll 이 마지막 블록의 CRC 검사가 끝나기 전에 "끝" 을 본다. 인터럽트는 rp2350_sdio_init() 을 부른
 *   코어에서 켜지므로 sdLock() 이 잠금과 함께 부른 스레드를 SD_CORE 로 옮기고, sdUnlock() 이 되돌린다.
 *
 * 쉬는 동안에는 카드 클럭을 멈춘다. 명령마다 마지막에 CMD13 을 SDIO_FLAG_STOP_CLK 로 보낸다.
 *
 * sdInit() 은 준비만 한다. 카드는 sdUpdate() 를 부르는 스레드 (ap 의 storage) 가 켠다
 * — 카드가 느리면 1 초까지 걸려 부팅 화면이 늦어진다.
 *
 * ★ PSRAM 으로 바로 읽지 않는다. PSRAM 쓰기 (10.8 MB/s, 30) 가 카드 (25 MB/s) 보다 느려 PIO 가 멈추는데,
 *   고속 모드의 받기 프로그램은 멈추면 읽는 시점이 어긋나 CRC 가 틀린다 → SRAM 의 bounce_buf 로 받아 옮긴다.
 *   쓰기는 멈추면 클럭도 같이 멈춰 PSRAM 에서 바로 보내도 된다. 4 바이트 정렬이 아닌 버퍼도 bounce_buf 를 거친다.
 *
 * sd.h 의 sdAddEventFunc() 는 쓰는 곳이 없어 만들지 않았다.
 */
#include "sd.h"


#ifdef _USE_HW_SD
#include "cli.h"
#include "gpio.h"
#include "sdio_rp2350.h"
#include "hardware/pio.h"


#define SD_CORE               0
#define SD_BLOCK_SIZE         512
#define SD_RETRY_MAX          3
#define SD_SETUP_HZ           12500000      // 4비트로 바꾼 뒤 속도를 정할 때까지
#define SD_READY_TIMEOUT_MS   1000
#define SD_BOUNCE_BLOCKS      32            // 16 KB
#define SD_DEBOUNCE_MS        100

#define SD_OCR_HCS            (1u << 30)
#define SD_OCR_READY          (1u << 31)
#define SD_R1_ERROR_BITS      0x7DFFE008u   // OUT_OF_RANGE (비트 31) 는 뺀다. 범위는 부르기 전에 본다
#define SD_R1_STATE(r)        (((r) >> 9) & 0x0F)
#define SD_STATE_TRAN         4


typedef enum
{
  SD_STEP_NONE,
  SD_STEP_CMD8,
  SD_STEP_ACMD41,
  SD_STEP_CID,
  SD_STEP_RCA,
  SD_STEP_CSD,
  SD_STEP_SELECT,
  SD_STEP_BUS_WIDTH,
  SD_STEP_CHECK,
  SD_STEP_READ,
  SD_STEP_WRITE,
  SD_STEP_READY,
} sd_step_t;


#if CLI_USE(HW_SD)
static void cliSd(cli_args_t *args);
#endif

static osMutexId_t          h_mutex    = NULL;
static UBaseType_t          pre_affinity;

static volatile bool        is_init    = false;
static volatile sd_state_t  sd_state   = SDCARD_IDLE;

static uint32_t             card_ocr;
static uint32_t             card_rca;
static uint8_t              card_cid[16];
static uint8_t              card_csd[16];
static uint32_t             card_blocks;
static rp2350_sdio_timing_t card_timing;
static uint32_t             card_clk_sys;             // card_timing 을 계산했을 때의 clk_sys

static sd_step_t            err_step   = SD_STEP_NONE;
static sdio_status_t        err_status = SDIO_OK;
static uint32_t             retry_cnt  = 0;

static uint32_t             bounce_buf[SD_BOUNCE_BLOCKS * SD_BLOCK_SIZE / 4];




bool sdInit(void)
{
  const osMutexAttr_t attr = {.name = "sd", .attr_bits = osMutexPrioInherit};

  h_mutex = osMutexNew(&attr);

  // 리셋 뒤 기본은 풀다운이다. 데이터 · 명령 선은 풀업이라야 한다
  for (int i = 0; i < 4; i++)
    gpio_pull_up(MONO42_SD_D0_PIN + i);
  gpio_pull_up(MONO42_SD_CMD_PIN);
  gpio_disable_pulls(MONO42_SD_CLK_PIN);

  logPrintf("[%s] sdInit()\n", h_mutex != NULL ? "OK" : "E_");
  logPrintf("     sdcard %s\n", sdIsDetected() ? "found" : "not found");

#if CLI_USE(HW_SD)
  cliAdd("sd", cliSd);
#endif
  return h_mutex != NULL;
}

static void sdLock(void)
{
  osMutexAcquire(h_mutex, osWaitForever);
  pre_affinity = vTaskCoreAffinityGet(NULL);
  vTaskCoreAffinitySet(NULL, 1 << SD_CORE);
  while (get_core_num() != SD_CORE)
    taskYIELD();
}

static void sdUnlock(void)
{
  UBaseType_t affinity = pre_affinity;

  osMutexRelease(h_mutex);
  vTaskCoreAffinitySet(NULL, affinity);
}

static bool sdFail(sd_step_t step, sdio_status_t status)
{
  err_step   = step;
  err_status = status;
  return false;
}

static void sdSetTiming(rp2350_sdio_timing_t timing)
{
  card_timing  = timing;
  card_clk_sys = clock_get_hz(clk_sys);
  rp2350_sdio_init(timing);
}

static void sdClockStop(void)
{
  rp2350_sdio_stop();
  pio_sm_set_enabled(SDIO_PIO, SDIO_SM, false);
}

static sdio_status_t sdAppCmd(uint8_t cmd, uint32_t arg, uint32_t *p_reply, uint32_t flags)
{
  uint32_t      reply;
  sdio_status_t status;

  status = rp2350_sdio_command_u32(55, card_rca, &reply, 0);
  if (status != SDIO_OK)
    return status;
  return rp2350_sdio_command_u32(cmd, arg, p_reply, flags);
}

// 짧은 전송은 자리를 양보하며 돌고, 길어지면 (카드가 바쁠 때) 잔다
static void sdWaitStep(uint32_t pre_us)
{
  if (micros() - pre_us < 4000)
    osThreadYield();
  else
    delay(1);
}

static sdio_status_t sdWaitData(bool is_read)
{
  uint32_t      pre_us = micros();
  sdio_status_t status;

  while (1)
  {
    status = is_read ? rp2350_sdio_rx_poll(NULL) : rp2350_sdio_tx_poll(NULL);
    if (status != SDIO_BUSY)
      return status;
    sdWaitStep(pre_us);
  }
}

// 카드가 다음 명령을 받을 수 있을 때까지. 끝나면 카드 클럭이 멈춰 있다
static bool sdWaitReady(void)
{
  uint32_t      pre_us = micros();
  uint32_t      reply  = 0;
  sdio_status_t status = SDIO_ERR_STOP_TIMEOUT;

  while (micros() - pre_us < SD_READY_TIMEOUT_MS * 1000)
  {
    if (gpio_get(MONO42_SD_D0_PIN))
    {
      status = rp2350_sdio_command_u32(13, card_rca, &reply, SDIO_FLAG_STOP_CLK);
      if (status == SDIO_OK && SD_R1_STATE(reply) == SD_STATE_TRAN)
        return true;
      rp2350_sdio_stop();                             // 클럭을 다시 켜야 카드가 일을 끝낸다
    }
    if (!sdIsDetected())
      break;
    sdWaitStep(pre_us);
  }
  return sdFail(SD_STEP_READY, status);
}

static bool sdTransferOnce(bool is_read, uint32_t block, uint8_t *p_data, uint32_t count)
{
  uint32_t      addr = (card_ocr & SD_OCR_HCS) ? block : block * SD_BLOCK_SIZE;
  uint32_t      reply;
  uint8_t       cmd;
  sdio_status_t status;
  bool          is_sram   = (uint32_t)p_data >= SRAM_BASE && (uint32_t)p_data < SRAM_END;
  bool          is_bounce = ((uint32_t)p_data & 3) != 0 || (is_read && !is_sram);

  if (is_read)
    cmd = count > 1 ? 18 : 17;
  else
    cmd = count > 1 ? 25 : 24;

  status = rp2350_sdio_command_u32(cmd, addr, &reply, SDIO_FLAG_STOP_CLK);
  if (status == SDIO_OK && (reply & SD_R1_ERROR_BITS))
    status = SDIO_ERR_RESPONSE_CODE;

  // 명령 하나로 이어 받는다 (라이브러리가 한 번에 받는 것은 SDIO_MAX_BLOCKS_PER_REQ 까지)
  for (uint32_t done = 0; status == SDIO_OK && done < count;)
  {
    uint32_t n     = cmin(count - done, is_bounce ? SD_BOUNCE_BLOCKS : SDIO_MAX_BLOCKS_PER_REQ);
    uint8_t *p_pos = p_data + done * SD_BLOCK_SIZE;
    uint8_t *p_buf = is_bounce ? (uint8_t *)bounce_buf : p_pos;

    if (is_bounce && !is_read)
      memcpy(p_buf, p_pos, n * SD_BLOCK_SIZE);

    if (is_read)
      status = rp2350_sdio_rx_start(p_buf, n, SD_BLOCK_SIZE);
    else
      status = rp2350_sdio_tx_start(p_buf, n, SD_BLOCK_SIZE);
    if (status == SDIO_OK)
      status = sdWaitData(is_read);

    if (is_bounce && is_read && status == SDIO_OK)
      memcpy(p_pos, p_buf, n * SD_BLOCK_SIZE);
    done += n;
  }

  rp2350_sdio_stop();
  if (count > 1 || status != SDIO_OK)
    rp2350_sdio_command_u32(12, 0, &reply, SDIO_FLAG_NO_LOGMSG);

  if (status != SDIO_OK)
  {
    sdWaitReady();
    return sdFail(is_read ? SD_STEP_READ : SD_STEP_WRITE, status);
  }
  return sdWaitReady();
}

static bool sdTransfer(bool is_read, uint32_t block, uint8_t *p_data, uint32_t count)
{
  for (int i = 0; i < SD_RETRY_MAX; i++)
  {
    if (sdTransferOnce(is_read, block, p_data, count))
      return true;
    if (!sdIsDetected())
      return false;
    retry_cnt++;
  }
  return false;
}

static uint32_t sdGetCsdBlocks(const uint8_t *csd)
{
  if ((csd[0] >> 6) == 1)                             // CSD 2.0 (SDHC · SDXC)
    return ((((uint32_t)csd[7] & 0x3F) << 16 | (uint32_t)csd[8] << 8 | csd[9]) + 1) * 1024;

  uint32_t c_size = ((uint32_t)csd[6] & 0x03) << 10 | (uint32_t)csd[7] << 2 | csd[8] >> 6;
  uint32_t mult   = (csd[9] & 0x03) << 1 | csd[10] >> 7;
  uint32_t bl_len = csd[5] & 0x0F;

  return (c_size + 1) << (mult + 2 + bl_len - 9);
}

// CMD6 으로 고속 (50 MHz) 을 켠다. 카드가 못 하면 false
static bool sdSetHighSpeed(void)
{
  uint8_t *p_stat = (uint8_t *)bounce_buf;
  uint32_t reply;
  bool     ret = false;

  if (rp2350_sdio_command_u32(6, 0x80FFFF01, &reply, SDIO_FLAG_STOP_CLK) == SDIO_OK &&
      rp2350_sdio_rx_start(p_stat, 1, 64) == SDIO_OK &&
      sdWaitData(true) == SDIO_OK)
  {
    ret = (p_stat[16] & 0x0F) == 1;                   // 골라진 기능 (그룹 1)
  }
  rp2350_sdio_stop();
  delay(1);                                           // 바뀌는 데 8 클럭
  return ret;
}

static bool sdOpen(void)
{
  sdio_status_t        status = SDIO_OK;
  uint32_t             reply  = 0;
  uint32_t             pre_ms;
  rp2350_sdio_timing_t timing;

  card_rca = 0;
  card_ocr = 0;

  sdSetTiming(rp2350_sdio_get_timing(SDIO_INITIALIZE));
  delay(2);                                           // 74 클럭 이상

  // 전송 도중에 MCU 만 리셋됐을 수 있다. CMD0 때 D3 가 낮으면 SPI 모드로 들어간다
  rp2350_sdio_command_u32(12, 0, &reply, SDIO_FLAG_NO_LOGMSG);
  pre_ms = millis();
  while ((!gpio_get(MONO42_SD_D0_PIN) || !gpio_get(MONO42_SD_D0_PIN + 3)) && millis() - pre_ms < 500)
    delay(1);

  for (int i = 0; i < 5; i++)
  {
    delay(1);
    rp2350_sdio_command(0, 0, NULL, 0, SDIO_FLAG_NO_LOGMSG);
    delay(1);
    reply  = 0;
    status = rp2350_sdio_command_u32(8, 0x1AA, &reply, SDIO_FLAG_NO_LOGMSG);
    if (status == SDIO_OK && reply == 0x1AA)
      break;
  }
  if (status != SDIO_OK || reply != 0x1AA)
    return sdFail(SD_STEP_CMD8, status);              // 2 GB 이하의 아주 옛 카드 (1.x) 도 여기서 끝난다

  pre_ms = millis();
  while (1)
  {
    status = sdAppCmd(41, SDIO_CARD_OCR_MODE, &card_ocr, SDIO_FLAG_NO_CRC | SDIO_FLAG_NO_CMD_TAG);
    if (status != SDIO_OK)
      return sdFail(SD_STEP_ACMD41, status);
    if (card_ocr & SD_OCR_READY)
      break;
    if (millis() - pre_ms > 1000)
      return sdFail(SD_STEP_ACMD41, SDIO_ERR_RESPONSE_TIMEOUT);
    delay(5);
  }

  status = rp2350_sdio_command(2, 0, card_cid, 16, SDIO_FLAG_NO_CRC | SDIO_FLAG_NO_CMD_TAG);
  if (status != SDIO_OK)
    return sdFail(SD_STEP_CID, status);

  status = rp2350_sdio_command_u32(3, 0, &reply, 0);
  if (status != SDIO_OK)
    return sdFail(SD_STEP_RCA, status);
  card_rca = reply & 0xFFFF0000;

  status = rp2350_sdio_command(9, card_rca, card_csd, 16, SDIO_FLAG_NO_CRC | SDIO_FLAG_NO_CMD_TAG);
  if (status != SDIO_OK)
    return sdFail(SD_STEP_CSD, status);
  card_blocks = sdGetCsdBlocks(card_csd);

  status = rp2350_sdio_command_u32(7, card_rca, &reply, 0);
  if (status != SDIO_OK)
    return sdFail(SD_STEP_SELECT, status);

  status = sdAppCmd(6, 2, &reply, 0);                 // 4비트
  if (status != SDIO_OK)
    return sdFail(SD_STEP_BUS_WIDTH, status);

  // 12.5 MHz 로 올려 데이터 선을 확인한다 (섹터 0 읽기. 쓰지 않는다)
  timing = rp2350_sdio_get_timing(SDIO_INITIALIZE);
  timing.cmd_clk_divider  = (clock_get_hz(clk_sys) + SD_SETUP_HZ - 1) / SD_SETUP_HZ;
  timing.data_clk_divider = timing.cmd_clk_divider;
  sdSetTiming(timing);
  if (!sdTransfer(true, 0, (uint8_t *)bounce_buf, 1))
  {
    err_step = SD_STEP_CHECK;
    return false;
  }

  // 고속 50 MHz → 안 되면 25 MHz
  if (sdSetHighSpeed())
  {
    sdSetTiming(rp2350_sdio_get_timing(SDIO_HIGHSPEED));
    if (sdTransfer(true, 0, (uint8_t *)bounce_buf, 1))
      return true;
  }
  sdSetTiming(rp2350_sdio_get_timing(SDIO_STANDARD));
  if (!sdTransfer(true, 0, (uint8_t *)bounce_buf, 1))
  {
    err_step = SD_STEP_CHECK;
    return false;
  }
  return true;
}

bool sdReInit(void)
{
  bool ret;

  sdLock();
  err_step   = SD_STEP_NONE;
  err_status = SDIO_OK;
  ret        = sdOpen();
  if (!ret)
    sdClockStop();
  is_init = ret;
  sdUnlock();

  return ret;
}

bool sdDeInit(void)
{
  sdLock();
  if (is_init)
    sdClockStop();
  is_init = false;
  sdUnlock();
  return true;
}

bool sdIsInit(void)
{
  return is_init;
}

bool sdIsDetected(void)
{
  return gpioPinRead(SD_CD) == _DEF_LOW;              // 이 보드는 카드가 있으면 Low (31)
}

// 바뀐 순간에만 CONNECTED · DISCONNECTED 를 돌려주고 나머지는 IDLE (11_game 과 같다)
sd_state_t sdUpdate(void)
{
  static uint32_t pre_time = 0;
  static uint8_t  try_cnt  = 0;
  sd_state_t      ret      = SDCARD_IDLE;

  if (!sdIsDetected())
  {
    // 어느 상태에서든 (ERROR 에서도) 빼면 처음으로
    if (sd_state != SDCARD_DISCONNECTED)
    {
      sdDeInit();
      sd_state = SDCARD_DISCONNECTED;
      ret      = SDCARD_DISCONNECTED;
    }
    return ret;
  }

  switch (sd_state)
  {
    case SDCARD_IDLE:
    case SDCARD_DISCONNECTED:
      try_cnt  = 0;
      pre_time = millis();
      sd_state = SDCARD_CONNECTTING;
      break;

    case SDCARD_CONNECTTING:
      if (millis() - pre_time < SD_DEBOUNCE_MS)
        break;
      if (sdReInit())
      {
        sd_state = SDCARD_CONNECTED;
        ret      = SDCARD_CONNECTED;
      }
      else if (++try_cnt >= 3)
      {
        sd_state = SDCARD_ERROR;
        ret      = SDCARD_ERROR;
      }
      pre_time = millis();
      break;

    default:
      break;
  }
  return ret;
}

sd_state_t sdGetState(void)
{
  return sd_state;
}

const char *sdGetStateMsg(void)
{
  switch (sd_state)
  {
    case SDCARD_IDLE:         return "IDLE";
    case SDCARD_CONNECTTING:  return "CONNECTING";
    case SDCARD_CONNECTED:    return "CONNECTED";
    case SDCARD_DISCONNECTED: return "DISCONNECTED";
    default:                  return "ERROR";
  }
}

bool sdGetInfo(sd_info_t *p_info)
{
  if (!is_init)
    return false;

  memset(p_info, 0, sizeof(*p_info));
  p_info->card_type         = (card_ocr & SD_OCR_HCS) ? 1 : 0;
  p_info->card_version      = card_csd[0] >> 6;
  p_info->card_class        = (uint32_t)card_csd[4] << 4 | card_csd[5] >> 4;
  p_info->rel_card_Add      = card_rca >> 16;
  p_info->block_numbers     = card_blocks;
  p_info->block_size        = SD_BLOCK_SIZE;
  p_info->log_block_numbers = card_blocks;
  p_info->log_block_size    = SD_BLOCK_SIZE;
  p_info->card_size         = card_blocks / 2048;     // MB
  return true;
}

bool sdIsBusy(void)
{
  return osMutexGetOwner(h_mutex) != NULL;            // 쓰기는 카드가 끝낼 때까지 기다리고 돌아온다
}

bool sdIsReady(uint32_t timeout)
{
  uint32_t pre_time = millis();

  while (sdIsBusy())
  {
    if (millis() - pre_time >= timeout)
      return false;
    delay(1);
  }
  return is_init;
}

static bool sdAccess(bool is_read, uint32_t block, uint8_t *p_data, uint32_t count)
{
  bool ret = true;

  if (count == 0)
    return false;

  sdLock();
  if (!is_init || block >= card_blocks || count > card_blocks - block)
  {
    ret = false;
  }
  else
  {
    // 클럭을 바꿨으면 (25) 같은 속도로 다시 맞춘다
    if (card_clk_sys != clock_get_hz(clk_sys))
      sdSetTiming(rp2350_sdio_get_timing(card_timing.mode));

    ret = sdTransfer(is_read, block, p_data, count);
  }
  sdUnlock();
  return ret;
}

// timeout_ms 는 쓰지 않는다. 라이브러리가 한 번 (최대 128 블록) 에 1 초로 끊는다
bool sdReadBlocks(uint32_t block_addr, uint8_t *p_data, uint32_t num_of_blocks, uint32_t timeout_ms)
{
  (void)timeout_ms;
  return sdAccess(true, block_addr, p_data, num_of_blocks);
}

bool sdWriteBlocks(uint32_t block_addr, uint8_t *p_data, uint32_t num_of_blocks, uint32_t timeout_ms)
{
  (void)timeout_ms;
  return sdAccess(false, block_addr, p_data, num_of_blocks);
}

bool sdEraseBlocks(uint32_t start_addr, uint32_t end_addr)
{
  (void)start_addr;
  (void)end_addr;
  return false;                                       // 만들지 않았다 (FatFs 는 쓰지 않는다)
}




#if CLI_USE(HW_SD)
void cliSd(cli_args_t *args)
{
  bool ret = false;

  if (args->argc == 1 && args->isStr(0, "info"))
  {
    sd_info_t                info;
    rp2350_sdio_crc_errors_t crc;

    cliPrintf("detected   : %d\n", sdIsDetected());
    cliPrintf("state      : %s\n", sdGetStateMsg());
    if (sdGetInfo(&info))
    {
      cliPrintf("type       : %s, CSD %d.0\n", info.card_type ? "SDHC/SDXC" : "SDSC", (int)info.card_version + 1);
      cliPrintf("size       : %d MB, %u blocks\n", (int)info.card_size, (unsigned)info.block_numbers);
      cliPrintf("name       : %.5s, maker 0x%02X, serial %02X%02X%02X%02X\n", (const char *)&card_cid[3], card_cid[0],
                card_cid[9], card_cid[10], card_cid[11], card_cid[12]);
      cliPrintf("clock      : %d kHz (%s)\n", (int)(card_clk_sys / card_timing.data_clk_divider / 1000),
                card_timing.use_high_speed ? "high speed" : "standard");
    }
    rp2350_sdio_get_crc_errors(&crc);
    cliPrintf("crc error  : read %u, write %u, response %u\n", (unsigned)crc.read_errors, (unsigned)crc.write_errors,
              (unsigned)crc.response_errors);
    cliPrintf("retry      : %u\n", (unsigned)retry_cnt);
    cliPrintf("last error : step %d, status %d\n", err_step, err_status);
    ret = true;
  }

  if (args->argc == 2 && args->isStr(0, "read"))
  {
    static uint32_t buf[SD_BLOCK_SIZE / 4];
    uint8_t        *p_buf = (uint8_t *)buf;

    if (sdReadBlocks((uint32_t)args->getData(1), p_buf, 1, 100))
    {
      for (int i = 0; i < SD_BLOCK_SIZE; i += 16)
      {
        cliPrintf("%03X : ", i);
        for (int j = 0; j < 16; j++)
          cliPrintf("%02X ", p_buf[i + j]);
        cliPrintf("\n");
      }
    }
    else
    {
      cliPrintf("sdReadBlocks() fail\n");
    }
    ret = true;
  }

  if (!ret)
  {
    cliPrintf("sd info\n");
    cliPrintf("sd read block\n");
  }
}
#endif

#endif
