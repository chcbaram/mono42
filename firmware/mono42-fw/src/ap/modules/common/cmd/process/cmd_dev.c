#include "cmd_dev.h"
#include "service/rf/rf.h"
#include "cmd_file.h"
#include "cmd_game.h"
#include "rtc.h"
#include "ui/app/game/game.h"
#include "service/storage/storage.h"
#include "service/asset/asset.h"
#include "ff.h"
#include "fs.h"
#include "pico/unique_id.h"
#include "touch/ft3269.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>


#ifdef _USE_HW_CMD

#define HOST_ALIVE_MS     3000                // PING 을 이만큼 안에 받았으면 연결
#define SD_FREE_CACHE_MS  5000                // f_getfree 를 다시 셀 간격 (FSINFO 가 있으면 빠르지만 아끼다)
#define HW_ST(ok)         ((ok) ? DEV_HW_ST_OK : DEV_HW_ST_FAIL)


static void cliDev(cli_args_t *args);
static uint32_t devHwMake(uint8_t *p_buf, uint32_t buf_len);

static volatile uint32_t ping_ms   = 0;
static volatile bool     is_pinged = false;
static bool              is_link   = false;
static uint32_t          ping_cnt  = 0;
static uint32_t          event_seq = 0;
static uint32_t          event_cnt[16];
static uint32_t          time_set_cnt = 0;

// 이벤트를 위해 지켜보는 것 (cmd 스레드만)
static bool     watch_init  = false;
static uint32_t pre_start   = 0;
static uint32_t pre_end     = 0;
static bool     pre_sd      = false;
static uint32_t pre_gen     = 0;

static uint32_t sd_free_ms  = 0;
static bool     sd_free_ok  = false;
static uint32_t sd_total_kb = 0;
static uint32_t sd_free_kb  = 0;
static uint32_t sd_free_us  = 0;




void cmdDevInit(void)
{
  cmdFileInit();
  cmdGameInit();
  cliAdd("dev", cliDev);
}

bool cmdDevIsHostAlive(void)
{
  return is_pinged && millis() - ping_ms < HOST_ALIVE_MS;
}

void cmdDevHostClear(void)     { is_pinged = false; }
void cmdDevSetLink(bool is_up) { is_link = is_up; }
bool cmdDevIsLinkUp(void)      { return is_link; }

static uint32_t devFlags(void)
{
  game_status_t st;
  uint32_t      f = DEV_FLAG_FW_UPDATE | DEV_FLAG_FILES | DEV_FLAG_GAME | DEV_FLAG_INPUT | DEV_FLAG_MIRROR | DEV_FLAG_FLASH_GAMES | DEV_FLAG_RAM_RUN | DEV_FLAG_HW_INFO | DEV_FLAG_RF_UPDATE;

  gameGetStatus(&st);
  if (storageIsReady())                          f |= DEV_FLAG_SD_READY;
  if (st.is_running)                             f |= DEV_FLAG_GAME_RUNNING;
  if (batteryIsInit() && batteryIsCharging())    f |= DEV_FLAG_CHARGING;
  if (cmdDevIsHostAlive())                       f |= DEV_FLAG_HOST;
  if (rfGetCaps() & (RF_CAP_PAD | RF_CAP_STUDIO))                 f |= DEV_FLAG_BLE;      // 쓸 수 있는 기능이 있을 때만 (35)
  return f;
}

// SD 용량 (KB). 꽂고 빼면 다시, 아니면 SD_FREE_CACHE_MS 마다
static void sdFreeUpdate(bool force)
{
  FATFS *p_fs;
  DWORD  free_clust;
  uint32_t t0;

  if (!storageIsReady())
  {
    sd_free_ok  = false;
    sd_total_kb = 0;
    sd_free_kb  = 0;
    return;
  }
  if (sd_free_ok && !force && millis() - sd_free_ms < SD_FREE_CACHE_MS)
    return;
  t0 = micros();
  if (f_getfree("", &free_clust, &p_fs) == FR_OK)
  {
    uint32_t clust_kb = (uint32_t)p_fs->csize * FF_MIN_SS / 1024;   // 섹터 512 B
    sd_total_kb = (uint32_t)(p_fs->n_fatent - 2) * clust_kb;
    sd_free_kb  = (uint32_t)free_clust * clust_kb;
    sd_free_ok  = true;
  }
  sd_free_us = micros() - t0;
  sd_free_ms = millis();
}

static void devInfoMake(dev_info_t *p)
{
  const game_runtime_t *rt = gameGetRuntime();
  const asset_head_t   *ah = assetGetHead();
  game_status_t         st;
  pico_unique_board_id_t uid;
  int32_t               lfs_size = fsIsInit() ? fsGetSize() : 0;
  int32_t               lfs_free = fsIsInit() ? fsGetFree() : 0;

  memset(p, 0, sizeof(*p));
  gameGetStatus(&st);
  pico_get_unique_board_id(&uid);
  sdFreeUpdate(false);

  p->proto       = DEV_PROTO_VER;
  p->flags       = devFlags();
  memcpy(p->uid, uid.id, sizeof(p->uid));
  snprintf(p->model,       sizeof(p->model),       "%s", _DEF_BOARD_MODEL);
  snprintf(p->version,     sizeof(p->version),     "%s", _DEF_FIRMWATRE_VERSION);
  snprintf(p->runtime_rev, sizeof(p->runtime_rev), "%s", rt->runtime_rev);
  p->api         = rt->api;
  p->screen_w    = rt->screen_w;
  p->screen_h    = rt->screen_h;
  p->fps         = rt->fps;
  p->battery     = batteryIsInit() ? (uint8_t)constrain(batteryGetPercent(), 0, 100) : 0xFF;
  gameListLock();
  p->game_count  = (uint16_t)gameCount();
  p->game_builtin = (uint16_t)gameCountWhere(GAME_BUILTIN);
  gameListUnlock();
  p->sd_total_kb = sd_total_kb;
  p->sd_free_kb  = sd_free_kb;
  if (st.is_running)
    snprintf(p->cur_game, sizeof(p->cur_game), "%s", st.id);
  p->uptime_ms   = millis();
  p->max_data    = CMD_MAX_DATA_LENGTH;
  p->lua_heap_kb = rt->heap_kb;
  p->lua_sram_kb = rt->sram_kb;
  p->lfs_total_kb = lfs_size > 0 ? (uint32_t)lfs_size / 1024 : 0;
  p->lfs_free_kb  = lfs_free > 0 ? (uint32_t)lfs_free / 1024 : 0;
  if (ah != NULL)
  {
    p->asset_ver = ah->ver;
    p->asset_crc = ah->crc;
  }
  p->model_id   = factoryGetModelId();
  p->hw_rev     = factoryGetHwRev();
  p->hw_rev_src = factoryIsValid() ? DEV_HW_REV_SRC_FACTORY : DEV_HW_REV_SRC_BUILD;
  if (factoryIsValid())
    snprintf(p->serial, sizeof(p->serial), "%s", factoryGet()->serial);
}

// DEV_HW 항목 하나. 넘치면 넣지 않는다
static bool hwAdd(uint8_t *p_buf, uint32_t buf_len, uint32_t *p_ofs, dev_hw_kind_t kind, dev_chip_t chip,
                  dev_hw_state_t state, uint32_t attr, const char *name)
{
  dev_hw_body_t body;
  uint32_t      name_len = strlen(name) + 1;
  uint32_t      len      = sizeof(body) + name_len;

  if (len > 255 || *p_ofs + 2 + len > buf_len)
    return false;
  body.chip  = (uint16_t)chip;
  body.state = (uint8_t)state;
  body.rev   = 0;
  body.attr  = attr;
  p_buf[(*p_ofs)++] = (uint8_t)kind;
  p_buf[(*p_ofs)++] = (uint8_t)len;
  memcpy(&p_buf[*p_ofs], &body, sizeof(body));
  memcpy(&p_buf[*p_ofs + sizeof(body)], name, name_len);
  *p_ofs += len;
  return true;
}

// 이 모델의 부품 목록 (66). 새 모델은 보드 헤더 · _USE_HW_* 에 맞춰 여기를 고친다
static uint32_t devHwMake(uint8_t *p_buf, uint32_t buf_len)
{
  dev_hw_head_t *head = (dev_hw_head_t *)p_buf;
  uint32_t       ofs  = sizeof(dev_hw_head_t);
  uint32_t       cnt  = 0;

  memset(head, 0, sizeof(*head));
  head->ver        = DEV_HW_VER;
  head->model_id   = factoryGetModelId();
  head->hw_rev     = factoryGetHwRev();
  head->hw_rev_src = factoryIsValid() ? DEV_HW_REV_SRC_FACTORY : DEV_HW_REV_SRC_BUILD;
  snprintf(head->model, sizeof(head->model), "%s", _DEF_BOARD_MODEL);

  cnt += hwAdd(p_buf, buf_len, &ofs, DEV_HW_MCU, DEV_CHIP_RP2350B, DEV_HW_ST_OK, clockGetSysMhz(), "RP2350B");
  cnt += hwAdd(p_buf, buf_len, &ofs, DEV_HW_DISPLAY, DEV_CHIP_ST7305, HW_ST(st7305IsInit()),
               HW_ST7305_WIDTH | (HW_ST7305_HEIGHT << 16), "ST7305 RLCD");
  cnt += hwAdd(p_buf, buf_len, &ofs, DEV_HW_TOUCH, DEV_CHIP_FT3269, HW_ST(ft3269IsInit()), HW_TOUCH_MAX_CH, "FT3269");
  cnt += hwAdd(p_buf, buf_len, &ofs, DEV_HW_IMU, DEV_CHIP_LSM6DS3TR, HW_ST(imuIsInit()), 0, "LSM6DS3TR-C");
  cnt += hwAdd(p_buf, buf_len, &ofs, DEV_HW_RTC, DEV_CHIP_RV8803, HW_ST(rtcIsInit()), 0, "RV-8803-C7");
  cnt += hwAdd(p_buf, buf_len, &ofs, DEV_HW_FUEL, DEV_CHIP_MAX17048, HW_ST(batteryIsInit()), 0, "MAX17048");
  cnt += hwAdd(p_buf, buf_len, &ofs, DEV_HW_AUDIO, DEV_CHIP_MAX98357A, HW_ST(i2sIsInit()),
               i2sIsInit() ? i2sGetSampleRate() : 0, "MAX98357A");
  cnt += hwAdd(p_buf, buf_len, &ofs, DEV_HW_VIBRATOR, DEV_CHIP_ERM_MOTOR, HW_ST(pwmIsInit()), 0, "ERM motor");
  cnt += hwAdd(p_buf, buf_len, &ofs, DEV_HW_SD, DEV_CHIP_SD_CARD, HW_ST(sdIsInit()), 0, "microSD 4-bit");
  cnt += hwAdd(p_buf, buf_len, &ofs, DEV_HW_PSRAM, DEV_CHIP_APS6404L, HW_ST(psramIsInit()),
               psramIsInit() ? psramGetLength() / 1024 : 0, "APS6404L");
  cnt += hwAdd(p_buf, buf_len, &ofs, DEV_HW_FLASH, DEV_CHIP_W25Q128, DEV_HW_ST_OK, PICO_FLASH_SIZE_BYTES / 1024, "W25Q128JV");
  cnt += hwAdd(p_buf, buf_len, &ofs, DEV_HW_BLE, DEV_CHIP_NRF52840, HW_ST(rfIsReady()), rfGetCaps(), "nRF52840");   // 답이 없으면 fail (비었거나 고장)
  head->count = (uint8_t)cnt;
  return ofs;
}

bool cmdDevProcess(cmd_t *p_cmd)
{
  switch (p_cmd->packet.cmd)
  {
    case DEV_CMD_INFO:
    {
      dev_info_t info;
      devInfoMake(&info);
      cmdSendResp(p_cmd, DEV_CMD_INFO, CMD_OK, (uint8_t *)&info, sizeof(info));
      return true;
    }

    case DEV_CMD_PING:
    {
      dev_ping_t ping;

      ping_ms   = millis();
      is_pinged = true;
      ping_cnt++;
      ping.flags     = devFlags();
      ping.uptime_ms = millis();
      ping.event_seq = event_seq;
      cmdSendResp(p_cmd, DEV_CMD_PING, CMD_OK, (uint8_t *)&ping, sizeof(ping));
      return true;
    }

    case DEV_CMD_HW:
    {
      static uint8_t buf[CMD_MAX_DATA_LENGTH] PSRAM_BSS;   // cmd 스레드만. 정적 SRAM 을 늘리지 않는다
      uint32_t       len = devHwMake(buf, sizeof(buf));

      cmdSendResp(p_cmd, DEV_CMD_HW, CMD_OK, buf, len);
      return true;
    }

    case DEV_CMD_HW_SET:
    {
      dev_hw_set_t req;
      uint16_t     err = CMD_OK;

      if (p_cmd->packet.length < sizeof(req))
      {
        err = ERR_PARAM_RANGE;
      }
      else
      {
        memcpy(&req, p_cmd->packet.data, sizeof(req));
        req.serial[sizeof(req.serial) - 1] = 0;
        if (req.magic != DEV_HW_SET_MAGIC)
          err = ERR_PARAM_RANGE;
        else if (req.model_id == 0 ? !factoryClear() : !factoryWrite(req.model_id, req.hw_rev, req.serial, req.epoch))
          err = ERR_BOOT_FLASH_WRITE;               // 공용 오류 번호 (플래시 쓰기 실패)
        logPrintf("[%s] DEV_HW_SET model 0x%04X rev %d '%s'\n", err == CMD_OK ? "OK" : "E_", req.model_id, req.hw_rev,
                  req.serial);
      }
      cmdSendResp(p_cmd, DEV_CMD_HW_SET, err, NULL, 0);
      return true;
    }

    case DEV_CMD_TIME_SET:
    {
      uint32_t epoch;
      int16_t  tz;
      uint16_t err = CMD_OK;

      if (p_cmd->packet.length < 6)
      {
        err = ERR_PARAM_RANGE;
      }
      else
      {
        memcpy(&epoch, &p_cmd->packet.data[0], 4);
        memcpy(&tz, &p_cmd->packet.data[4], 2);
        if (!rtcIsInit() || !rtcSetTimeZone(tz) || !rtcSetEpochTime(epoch))
          err = ERR_PARAM_RANGE;
        else
          time_set_cnt++;
      }
      cmdSendResp(p_cmd, DEV_CMD_TIME_SET, err, NULL, 0);
      return true;
    }

    default:
      if (p_cmd->packet.cmd >= 0x0100 && p_cmd->packet.cmd <= 0x01FF)
      {
        cmdSendResp(p_cmd, p_cmd->packet.cmd, ERR_CMD_NO_CMD, NULL, 0);
        return true;
      }
      return false;
  }
}

void cmdDevEvent(cmd_t *p_cmd, dev_evt_t code, const void *p_data, uint32_t len)
{
  static uint8_t buf[CMD_MAX_DATA_LENGTH];

  if (len > sizeof(buf) - 1)
    len = sizeof(buf) - 1;
  buf[0] = (uint8_t)code;
  if (len > 0)
    memcpy(&buf[1], p_data, len);
  event_seq++;
  if (code < 16)
    event_cnt[code]++;
  cmdSend(p_cmd, PKT_TYPE_EVENT, DEV_CMD_EVENT, CMD_OK, buf, 1 + len);   // 포트가 닫혀 있으면 버려진다 (seq 는 오른다)
}

void cmdDevUpdate(cmd_t *p_cmd)
{
  game_status_t st;
  bool          sd;
  uint32_t      gen;

  gameGetStatus(&st);
  sd  = storageIsReady();
  gen = gameListGen();
  if (!watch_init)                               // 처음 본 상태는 알리지 않는다
  {
    watch_init = true;
    pre_start  = st.start_cnt;
    pre_end    = st.end_cnt;
    pre_sd     = sd;
    pre_gen    = gen;
    return;
  }

  if (st.start_cnt != pre_start)
  {
    char id[32] = {0};
    pre_start = st.start_cnt;
    snprintf(id, sizeof(id), "%s", st.id);
    cmdDevEvent(p_cmd, DEV_EVT_GAME_START, id, sizeof(id));
  }
  if (st.end_cnt != pre_end)
  {
    cmdGameLogFlush(p_cmd);                        // 마지막 로그 줄이 GAME_END 보다 앞에
    uint8_t  buf[32 + 1 + 160] = {0};
    uint32_t el = strlen(st.err);

    pre_end = st.end_cnt;
    snprintf((char *)buf, 32, "%s", st.id);
    buf[32] = (uint8_t)st.end_reason;
    memcpy(&buf[33], st.err, el);
    cmdDevEvent(p_cmd, DEV_EVT_GAME_END, buf, 33 + el);
  }
  if (sd != pre_sd)
  {
    pre_sd = sd;
    sdFreeUpdate(true);
    cmdDevEvent(p_cmd, sd ? DEV_EVT_SD_IN : DEV_EVT_SD_OUT, NULL, 0);
  }
  if (gen != pre_gen)
  {
    uint8_t buf[6];
    uint16_t cnt;

    pre_gen = gen;
    gameListLock();
    cnt = (uint16_t)gameCount();
    gameListUnlock();
    memcpy(&buf[0], &gen, 4);
    memcpy(&buf[4], &cnt, 2);
    cmdDevEvent(p_cmd, DEV_EVT_LIST_CHANGED, buf, sizeof(buf));
  }
}


void cliDev(cli_args_t *args)
{
  if (args->argc == 1 && args->isStr(0, "info"))
  {
    dev_info_t info;
    uint32_t   t0 = micros();

    devInfoMake(&info);
    cliPrintf("size     : %d B, made in %d us (sd free %d us)\n", (int)sizeof(info), (int)(micros() - t0), (int)sd_free_us);
    cliPrintf("proto    : %d, flags 0x%08X\n", info.proto, (unsigned)info.flags);
    cliPrintf("uid      : %02X%02X%02X%02X%02X%02X%02X%02X\n", info.uid[0], info.uid[1], info.uid[2], info.uid[3],
              info.uid[4], info.uid[5], info.uid[6], info.uid[7]);
    cliPrintf("model    : %s %s, id 0x%04X rev %d (src %d) serial '%s'\n", info.model, info.version, info.model_id,
              info.hw_rev, info.hw_rev_src, info.serial);
    cliPrintf("runtime  : %s, api %d, %dx%d %d fps, heap %d KB (sram %d)\n", info.runtime_rev, info.api,
              info.screen_w, info.screen_h, info.fps, info.lua_heap_kb, info.lua_sram_kb);
    cliPrintf("games    : %d (builtin %d), running '%s'\n", info.game_count, info.game_builtin, info.cur_game);
    cliPrintf("sd       : %d / %d MB free\n", (int)(info.sd_free_kb / 1024), (int)(info.sd_total_kb / 1024));
    cliPrintf("lfs      : %d / %d KB free\n", (int)info.lfs_free_kb, (int)info.lfs_total_kb);
    cliPrintf("asset    : ver %d crc %08X\n", (int)info.asset_ver, (unsigned)info.asset_crc);
    cliPrintf("battery  : %d %%\n", info.battery);
    cliPrintf("max data : %d B\n", info.max_data);
    return;
  }

  if (args->argc == 1 && args->isStr(0, "hw"))
  {
    static const char *kind_name[] = {"?", "mcu", "display", "touch", "imu", "rtc", "fuel", "audio", "vibrator",
                                      "sd", "psram", "flash", "ble", "wifi"};
    static const char *st_name[]   = {"none", "ok", "fail", "unknown"};
    uint8_t       *buf = malloc(CMD_MAX_DATA_LENGTH);
    dev_hw_head_t *head;
    uint32_t       len, ofs;

    if (buf == NULL)
    {
      cliPrintf("no mem\n");
      return;
    }
    len  = devHwMake(buf, CMD_MAX_DATA_LENGTH);
    head = (dev_hw_head_t *)buf;
    cliPrintf("model    : %s id 0x%04X rev %d (src %d), %d items, %d B\n", head->model, head->model_id, head->hw_rev,
              head->hw_rev_src, head->count, (int)len);
    ofs = sizeof(dev_hw_head_t);
    for (int i = 0; i < head->count && ofs + 2 <= len; i++)
    {
      uint8_t       kind = buf[ofs];
      uint8_t       elen = buf[ofs + 1];
      dev_hw_body_t body;

      memcpy(&body, &buf[ofs + 2], sizeof(body));
      cliPrintf("  %-8s chip %2d %-14s %-7s attr %d\n", kind < 14 ? kind_name[kind] : "?", body.chip,
                (const char *)&buf[ofs + 2 + sizeof(body)], body.state < 4 ? st_name[body.state] : "?", (int)body.attr);
      ofs += 2 + elen;
    }
    free(buf);
    return;
  }

  if (args->argc == 1 && args->isStr(0, "host"))
  {
    cliPrintf("host     : %s, ping %d, last %d ms ago\n", cmdDevIsHostAlive() ? "alive" : "-", (int)ping_cnt,
              is_pinged ? (int)(millis() - ping_ms) : -1);
    cliPrintf("events   : seq %d (start %d, end %d, sd in %d, out %d, list %d)\n", (int)event_seq,
              (int)event_cnt[0], (int)event_cnt[1], (int)event_cnt[2], (int)event_cnt[3], (int)event_cnt[4]);
    cliPrintf("time set : %d\n", (int)time_set_cnt);
    return;
  }

  if (args->argc == 1 && args->isStr(0, "game"))
  {
    cmdGameCliInfo();
    return;
  }

  if (args->argc == 1 && args->isStr(0, "file"))
  {
    cmdFileCliInfo();
    return;
  }

  cliPrintf("dev info   : DEV_INFO content\n");
  cliPrintf("dev hw     : DEV_HW model · rev · parts (66)\n");
  cliPrintf("dev host   : PING · events · TIME_SET\n");
  cliPrintf("dev file   : file / game / save commands (61)\n");
  cliPrintf("dev game   : run / shot / key / stat / log (62)\n");
}

#endif
