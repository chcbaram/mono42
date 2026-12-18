#include "common/cmd/process/cmd_boot.h"
#include "boot/boot.h"
#include "boot_cmd.h"


#ifdef _USE_HW_CMD


/*
 * 부트로더 cmd 셋 (MONO42 43) — xiao cmd_boot.c 를 RP2350 · 외부 QSPI 플래시에 맞췄다.
 * 명령 번호 · 응답은 common/hw/include/boot_cmd.h (앱과 같은 파일).
 *
 *   대상 (FW_BEGIN 의 target)
 *     FW     앱 자리 0x040000 ~ (TAG 섹터 4 KB + 이미지). PC 는 mkapp.py 와 같은 묶음 (TAG + 이미지) 을 보낸다
 *     ASSET  자산 자리 0x620000 ~ 2 MB (글꼴, M42A)
 *     BOOT   읽기 · CRC 만
 *
 *   쓰는 순서 (끊겨도 부트로더가 머물 수 있게) — xiao 는 부트로더가 TAG 를 만들었지만 여기서는 PC 가 만든 것을 쓴다
 *     FW_BEGIN  FW 면 TAG 섹터를 먼저 지운다 → 옛 앱은 이제 판정에서 빠진다 (no app)
 *     FW_CRC    PC 가 64 KB 블록마다 CRC 를 견줘 바뀐 블록만 고른다
 *     FW_ERASE  [offset][len] 그 블록만 지운다 (SDK 가 64 KB 블록 지우기를 쓴다 — 4 KB 45 ms, 64 KB 150 ms)
 *     FW_WRITE  [offset][data] 페이지 (256 B) 단위
 *     (TAG 섹터를 맨 마지막에 FW_WRITE)
 *     FW_END    다시 판정 → [size][crc]. 맞지 않으면 오류 (부트로더에 머문다)
 *     FW_JUMP   리셋 → bootUp 이 TAG 를 보고 점프
 *
 *   지우기 · 쓰기 동안 XIP 가 멈춘다 (인터럽트도). USB 는 NAK 로 버티고 PC 는 기다린다.
 */
#define BOOT_READ_MAX             512
#define BOOT_WRITE_ALIGN          HW_FLASH_PAGE_SIZE
#define BOOT_IMG_NONE             0         // xiao BootImgType_t 와 같은 값
#define BOOT_IMG_RAW              1
#define BOOT_IMG_VER              2
#define BOOT_IMG_TAG              3


typedef struct
{
  uint32_t ofs;                     // 플래시 오프셋
  uint32_t size;
  bool     is_write;
} boot_area_t;


static void cmdBootInfo(cmd_t *p_cmd);
static void cmdBootVersion(cmd_t *p_cmd);
static void cmdBootFirmBegin(cmd_t *p_cmd);
static void cmdBootFirmErase(cmd_t *p_cmd);
static void cmdBootFirmWrite(cmd_t *p_cmd);
static void cmdBootFirmRead(cmd_t *p_cmd);
static void cmdBootFirmEnd(cmd_t *p_cmd);
static void cmdBootFirmVerify(cmd_t *p_cmd);
static void cmdBootFirmCrc(cmd_t *p_cmd);
static void cmdBootFirmJump(cmd_t *p_cmd);
static void cmdBootReset(cmd_t *p_cmd);

static const boot_area_t area_tbl[] =
{
  [BOOT_TARGET_FW]    = {MONO42_FLASH_APP_OFS,   MONO42_FLASH_SLOT_OFS - MONO42_FLASH_APP_OFS, true},
  [BOOT_TARGET_BOOT]  = {MONO42_FLASH_BOOT_OFS,  MONO42_FLASH_APP_OFS - MONO42_FLASH_BOOT_OFS, false},
  [BOOT_TARGET_DATA]  = {0, 0, false},
  [BOOT_TARGET_ASSET] = {MONO42_FLASH_ASSET_OFS, MONO42_FLASH_ASSET_SIZE,                      true},
};

//-- FW_BEGIN ~ FW_END 사이의 전송 상태
static int32_t  wr_length = -1;     // 호스트가 신고한 크기. -1 이면 전송 중이 아니다
static uint8_t  wr_target = BOOT_TARGET_FW;
static uint32_t wr_bytes  = 0;      // 이번에 쓴 바이트 (바뀐 블록만 쓰면 크기보다 작다)
static uint32_t wr_ms     = 0;      // FW_BEGIN 부터

static uint8_t  buf[BOOT_READ_MAX];


// 응답을 보내고 리셋하기 전에 기다린다. RTOS 가 없어 delay() 동안 USB 가 돌지 않으므로 직접 돌린다




bool cmdBootProcess(cmd_t *p_cmd)
{
  bool ret = true;


  // 깨진 패킷(체크섬 · 길이)은 실행하지 않고 같은 명령 번호로 오류만 돌려준다
  if (p_cmd->packet.err_code != OK)
  {
    cmdSendResp(p_cmd, p_cmd->packet.cmd, p_cmd->packet.err_code, NULL, 0);
    return ret;
  }

  switch (p_cmd->packet.cmd)
  {
    case BOOT_CMD_INFO:      cmdBootInfo(p_cmd);       break;
    case BOOT_CMD_VERSION:   cmdBootVersion(p_cmd);    break;
    case BOOT_CMD_FW_BEGIN:  cmdBootFirmBegin(p_cmd);  break;
    case BOOT_CMD_FW_ERASE:  cmdBootFirmErase(p_cmd);  break;
    case BOOT_CMD_FW_WRITE:  cmdBootFirmWrite(p_cmd);  break;
    case BOOT_CMD_FW_READ:   cmdBootFirmRead(p_cmd);   break;
    case BOOT_CMD_FW_END:    cmdBootFirmEnd(p_cmd);    break;
    case BOOT_CMD_FW_VERIFY: cmdBootFirmVerify(p_cmd); break;
    case BOOT_CMD_FW_CRC:    cmdBootFirmCrc(p_cmd);    break;
    case BOOT_CMD_FW_UPDATE:
    case BOOT_CMD_FW_JUMP:   cmdBootFirmJump(p_cmd);   break;
    case BOOT_CMD_RESET:     cmdBootReset(p_cmd);      break;

    default:
      // BAUD 도 여기로 온다. USB CDC 라 보율이 없다
      cmdSendResp(p_cmd, p_cmd->packet.cmd, ERR_BOOT_WRONG_CMD, NULL, 0);
      ret = false;
      break;
  }

  return ret;
}

static uint8_t imgType(boot_result_t result)
{
  switch (result)
  {
    case BOOT_JUMP:
    case BOOT_STAY_KEY:
    case BOOT_STAY_REQ:     return BOOT_IMG_TAG;      // 머문 까닭이 앱이 아니다 — 아래에서 다시 본다
    case BOOT_STAY_NO_APP:  return BOOT_IMG_NONE;
    case BOOT_STAY_BAD_TAG: return BOOT_IMG_RAW;
    default:                return BOOT_IMG_VER;      // TAG 는 있는데 CRC · 벡터 표가 맞지 않다
  }
}

void cmdBootInfo(cmd_t *p_cmd)
{
  boot_info_t info;


  memset(&info, 0, sizeof(info));
  info.magic         = MAGIC_NUMBER;
  info.mode          = _DEF_DEV_MODE;
  info.boot_addr     = XIP_BASE + MONO42_FLASH_BOOT_OFS;
  info.boot_size     = MONO42_FLASH_APP_OFS - MONO42_FLASH_BOOT_OFS;
  info.firm_addr     = BOOT_APP_TAG_ADDR;
  info.firm_vec_addr = BOOT_APP_IMG_ADDR;
  info.firm_size     = MONO42_FLASH_SLOT_OFS - MONO42_FLASH_APP_OFS;
  info.tag_size      = BOOT_TAG_SIZE;
  info.max_fw_size   = BOOT_APP_IMG_MAX;
  info.family_id     = _DEF_UF2_FAMILY_ID;
  info.cmd_ver       = BOOT_CMD_VER;
  info.data_addr     = XIP_BASE + MONO42_FLASH_ASSET_OFS;
  info.data_size     = MONO42_FLASH_ASSET_SIZE;
  snprintf(info.name,    sizeof(info.name),    "%s", _DEF_BOARD_NAME);
  snprintf(info.version, sizeof(info.version), "%s", _DEF_FIRMWATRE_VERSION);

  cmdSendResp(p_cmd, p_cmd->packet.cmd, OK, (uint8_t *)&info, sizeof(info));
}

void cmdBootVersion(cmd_t *p_cmd)
{
  boot_version_t   ver;
  const app_tag_t *p_tag = (const app_tag_t *)BOOT_APP_TAG_ADDR;


  memset(&ver, 0, sizeof(ver));
  ver.img_type = imgType(bootCheckApp());
  if (ver.img_type != BOOT_IMG_NONE && ver.img_type != BOOT_IMG_RAW)
  {
    ver.fw_size = p_tag->size;
    ver.fw_crc  = p_tag->crc;
    snprintf(ver.name,    sizeof(ver.name),    "%s", "MONO42-FW");
    snprintf(ver.version, sizeof(ver.version), "%.31s", p_tag->ver);
  }
  cmdSendResp(p_cmd, p_cmd->packet.cmd, OK, (uint8_t *)&ver, sizeof(ver));
}

// [offset][len] 이 대상 안인지. 넘침도 막는다
static bool inArea(uint8_t target, uint32_t offset, uint32_t len)
{
  if (target >= count_of(area_tbl) || area_tbl[target].size == 0)
    return false;
  return len > 0 && offset <= area_tbl[target].size && len <= area_tbl[target].size - offset;
}

void cmdBootFirmBegin(cmd_t *p_cmd)
{
  cmd_packet_t *p_packet = &p_cmd->packet;
  uint16_t      err_code = OK;
  uint32_t      size     = 0;
  uint8_t       target   = BOOT_TARGET_FW;


  if (p_packet->length < 4)
  {
    err_code = ERR_BOOT_WRONG_CMD;
  }
  else
  {
    memcpy(&size, &p_packet->data[0], 4);
    if (p_packet->length >= 5) target = p_packet->data[4];

    if (target >= count_of(area_tbl) || area_tbl[target].is_write != true || !inArea(target, 0, size))
      err_code = ERR_BOOT_WRONG_RANGE;
  }

  // TAG 를 먼저 지운다. 전송이 중간에 끊겨도 TAG 가 없어 옛 (반쯤 덮인) 앱을 실행하지 않는다
  if (err_code == OK && target == BOOT_TARGET_FW)
  {
    if (flashErase(MONO42_FLASH_APP_OFS, BOOT_TAG_SIZE) != true)
      err_code = ERR_BOOT_FLASH_ERASE;
  }

  if (err_code == OK)
  {
    wr_length = (int32_t)size;
    wr_target = target;
    wr_bytes  = 0;
    wr_ms     = millis();
    bootProgBegin(target, size);
    logPrintf("[  ] cmd : begin %s %d bytes\n", target == BOOT_TARGET_FW ? "fw" : "asset", (int)size);
  }

  cmdSendResp(p_cmd, p_packet->cmd, err_code, NULL, 0);
}

void cmdBootFirmErase(cmd_t *p_cmd)
{
  cmd_packet_t *p_packet = &p_cmd->packet;
  uint16_t      err_code = OK;
  uint32_t      offset   = 0;
  uint32_t      len      = 0;
  uint32_t      pre_time = millis();


  if (wr_length <= 0)
  {
    err_code = ERR_BOOT_WRONG_CMD;
  }
  else
  {
    len = (uint32_t)wr_length;
    if (p_packet->length >= 8)
    {
      memcpy(&offset, &p_packet->data[0], 4);
      memcpy(&len,    &p_packet->data[4], 4);
    }
    len = (len + HW_FLASH_SECTOR_SIZE - 1) / HW_FLASH_SECTOR_SIZE * HW_FLASH_SECTOR_SIZE;

    if ((offset % HW_FLASH_SECTOR_SIZE) != 0 || !inArea(wr_target, offset, len))
      err_code = ERR_BOOT_WRONG_RANGE;
    else if (flashErase(area_tbl[wr_target].ofs + offset, len) != true)
      err_code = ERR_BOOT_FLASH_ERASE;
  }
  if (err_code != OK)
  {
    logPrintf("[E_] cmd : erase 0x%X %d bytes\n", (int)offset, (int)len);
    if (wr_length > 0)
      bootProgFail(err_code == ERR_BOOT_FLASH_ERASE ? "flash erase" : "erase range");
  }
  else
  {
    bootProgErase(offset, len);
  }
  (void)pre_time;

  cmdSendResp(p_cmd, p_packet->cmd, err_code, NULL, 0);
}

void cmdBootFirmWrite(cmd_t *p_cmd)
{
  cmd_packet_t *p_packet = &p_cmd->packet;
  uint16_t      err_code = OK;
  uint32_t      offset   = 0;
  uint32_t      n        = 0;


  if (p_packet->length < 4 || wr_length <= 0)
  {
    err_code = ERR_BOOT_WRONG_CMD;
  }
  else
  {
    n = p_packet->length - 4;
    memcpy(&offset, &p_packet->data[0], 4);

    // 페이지 시작에 맞춘다 — 한 페이지를 두 번 쓰지 않게 (NOR 는 1 → 0 만 된다)
    if ((offset % BOOT_WRITE_ALIGN) != 0 || n == 0 || !inArea(wr_target, offset, n))
      err_code = ERR_BOOT_WRONG_RANGE;
    else if (flashWrite(area_tbl[wr_target].ofs + offset, &p_packet->data[4], n) != true)
      err_code = ERR_BOOT_FLASH_WRITE;
    else
      wr_bytes += n;
  }
  if (err_code == OK)
    bootProgWrite(offset, n);
  else if (wr_length > 0)
    bootProgFail(err_code == ERR_BOOT_FLASH_WRITE ? "flash write" : "write range");

  cmdSendResp(p_cmd, p_packet->cmd, err_code, NULL, 0);
}

void cmdBootFirmRead(cmd_t *p_cmd)
{
  cmd_packet_t *p_packet = &p_cmd->packet;
  uint16_t      err_code = OK;
  uint32_t      offset   = 0;
  uint32_t      len      = 0;
  uint8_t       target   = BOOT_TARGET_FW;


  if (p_packet->length < 8)
  {
    err_code = ERR_BOOT_WRONG_CMD;
  }
  else
  {
    memcpy(&offset, &p_packet->data[0], 4);
    memcpy(&len,    &p_packet->data[4], 4);
    if (p_packet->length >= 9) target = p_packet->data[8];

    if (len > BOOT_READ_MAX || !inArea(target, offset, len))
      err_code = ERR_BOOT_WRONG_RANGE;
    else if (flashRead(area_tbl[target].ofs + offset, buf, len) != true)
      err_code = ERR_BOOT_FLASH_READ;
  }

  if (err_code == OK)
    cmdSendResp(p_cmd, p_packet->cmd, OK, buf, len);
  else
    cmdSendResp(p_cmd, p_packet->cmd, err_code, NULL, 0);
}

void cmdBootFirmCrc(cmd_t *p_cmd)
{
  cmd_packet_t *p_packet = &p_cmd->packet;
  uint16_t      err_code = OK;
  uint32_t      offset   = 0;
  uint32_t      len      = 0;
  uint8_t       target   = BOOT_TARGET_FW;
  uint32_t      crc      = 0;


  if (p_packet->length < 8)
  {
    err_code = ERR_BOOT_WRONG_CMD;
  }
  else
  {
    memcpy(&offset, &p_packet->data[0], 4);
    memcpy(&len,    &p_packet->data[4], 4);
    if (p_packet->length >= 9) target = p_packet->data[8];

    if (!inArea(target, offset, len))
      err_code = ERR_BOOT_WRONG_RANGE;
    else
      crc = bootCrc32((const uint8_t *)(XIP_BASE + area_tbl[target].ofs + offset), len);
  }

  if (err_code == OK)
    cmdSendResp(p_cmd, p_packet->cmd, OK, (uint8_t *)&crc, 4);
  else
    cmdSendResp(p_cmd, p_packet->cmd, err_code, NULL, 0);
}

// 다시 판정한다. FW: 앱 TAG · CRC · 벡터 표. ASSET: 크기만큼 CRC
void cmdBootFirmEnd(cmd_t *p_cmd)
{
  uint16_t err_code = OK;
  uint32_t resp[2]  = {0, 0};


  if (wr_length <= 0)
  {
    err_code = ERR_BOOT_WRONG_CMD;
  }
  else if (wr_target == BOOT_TARGET_FW)
  {
    const app_tag_t *p_tag  = (const app_tag_t *)BOOT_APP_TAG_ADDR;
    boot_result_t    result = bootCheckApp();

    if (result == BOOT_JUMP)
    {
      char msg[40];

      resp[0] = p_tag->size;
      resp[1] = p_tag->crc;
      snprintf(msg, sizeof(msg), "OK %.31s", p_tag->ver);
      bootProgEnd(true, msg);
    }
    else
    {
      err_code = result == BOOT_STAY_BAD_CRC ? ERR_BOOT_FW_CRC : ERR_BOOT_INVALID_FW;
      bootProgEnd(false, bootResultStr(result));
    }
    logPrintf("[%s] cmd : end fw %s, wrote %d bytes, %d ms\n", err_code == OK ? "OK" : "E_",
              bootResultStr(result), (int)wr_bytes, (int)(millis() - wr_ms));
  }
  else
  {
    resp[0] = (uint32_t)wr_length;
    resp[1] = bootCrc32((const uint8_t *)(XIP_BASE + area_tbl[wr_target].ofs), (uint32_t)wr_length);

    // 화면용 판정 (46): M42A 머리의 crc (머리 48 B 뒤 전부) 를 본다. 응답은 그대로 — PC 가 전체 crc 로 견준다
    const uint32_t *p_head = (const uint32_t *)(XIP_BASE + area_tbl[wr_target].ofs);
    bool            ok     = p_head[0] == 0x4132344D && p_head[3] == (uint32_t)wr_length &&   // "M42A", size
                             bootCrc32((const uint8_t *)p_head + 48, (uint32_t)wr_length - 48) == p_head[4];
    char            msg[40];
    snprintf(msg, sizeof(msg), ok ? "OK crc %08X" : "asset crc FAIL", (unsigned)resp[1]);
    bootProgEnd(ok, msg);
    logPrintf("[OK] cmd : end asset crc %08X, wrote %d bytes, %d ms\n", (unsigned)resp[1], (int)wr_bytes,
              (int)(millis() - wr_ms));
  }

  if (err_code == OK)
    cmdSendResp(p_cmd, p_cmd->packet.cmd, OK, (uint8_t *)resp, sizeof(resp));
  else
    cmdSendResp(p_cmd, p_cmd->packet.cmd, err_code, NULL, 0);

  wr_length = -1;
}

void cmdBootFirmVerify(cmd_t *p_cmd)
{
  uint8_t img = imgType(bootCheckApp());

  cmdSendResp(p_cmd, p_cmd->packet.cmd, img == BOOT_IMG_TAG ? OK : ERR_BOOT_INVALID_FW, &img, 1);
}

// FW_UPDATE · FW_JUMP : 앱이 맞으면 리셋한다 (bootUp 이 점프). 앱이 없으면 오류
void cmdBootFirmJump(cmd_t *p_cmd)
{
  if (bootCheckApp() != BOOT_JUMP)
  {
    cmdSendResp(p_cmd, p_cmd->packet.cmd, ERR_BOOT_INVALID_FW, NULL, 0);
    return;
  }

  cmdSendResp(p_cmd, p_cmd->packet.cmd, OK, NULL, 0);
  logPrintf("[  ] cmd : jump\n");
  delay(50);                        // 응답이 PC 로 나갈 시간 (delay 가 usb 를 돌린다)
  resetToResetBy(RESET_BIT_JUMP);
}

void cmdBootReset(cmd_t *p_cmd)
{
  cmdSendResp(p_cmd, p_cmd->packet.cmd, OK, NULL, 0);
  delay(50);
  resetToReset();
}

#endif
