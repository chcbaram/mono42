#include "common/cmd/process/cmd_boot.h"
#include "boot_cmd.h"
#include "hardware/regs/addressmap.h"


#ifdef _USE_HW_CMD


/*
 * 앱의 부트 · 업데이트 cmd (43) — 번호와 응답은 부트로더와 같다 (common/hw/include/boot_cmd.h).
 *
 *   INFO       mode APP. download.py 는 이것으로 앱인지 부트로더인지 본다
 *   VERSION    지금 앱의 TAG (부트로더의 VERSION 과 같은 모양)
 *   FW_CRC     [offset:4][len:4][target:1] → [crc:4]. 앱이 돌 때 먼저 견줘 보고 같으면 리셋하지 않는다 (읽기만)
 *   FW_UPDATE  응답 뒤 부팅 요청 (scratch MODE_BIT_BOOT) 을 남기고 리셋 → 부트로더에 머문다
 *   RESET      리셋
 *   그 밖      ERR_CMD_NO_CMD
 *
 * 앱이 돌면서 슬롯에 받는 길 (xiao 46) 은 나중이다 (BLE 업데이트 때).
 * TAG 배치는 tools/mkapp.py · 부트로더 boot.h 의 app_tag_t 와 같다.
 */
typedef struct
{
  uint32_t magic;
  uint32_t fmt;
  uint32_t addr;
  uint32_t size;
  uint32_t crc;
  char     ver[32];
  uint32_t tag_crc;
} app_tag_t;

#define APP_TAG_MAGIC     0x5032344D            // "M42P"
#define APP_TAG_SIZE      0x1000
#define BOOT_IMG_NONE     0
#define BOOT_IMG_TAG      3


static void cmdBootInfo(cmd_t *p_cmd);
static void cmdBootVersion(cmd_t *p_cmd);
static void cmdBootFirmCrc(cmd_t *p_cmd);
static void cmdBootFirmUpdate(cmd_t *p_cmd);
static void cmdBootReset(cmd_t *p_cmd);




bool cmdBootProcess(cmd_t *p_cmd)
{
  bool ret = true;


  if (p_cmd->packet.err_code != OK)
  {
    cmdSendResp(p_cmd, p_cmd->packet.cmd, p_cmd->packet.err_code, NULL, 0);
    return ret;
  }

  switch (p_cmd->packet.cmd)
  {
    case BOOT_CMD_INFO:      cmdBootInfo(p_cmd);       break;
    case BOOT_CMD_VERSION:   cmdBootVersion(p_cmd);    break;
    case BOOT_CMD_FW_CRC:    cmdBootFirmCrc(p_cmd);    break;
    case BOOT_CMD_FW_UPDATE: cmdBootFirmUpdate(p_cmd); break;
    case BOOT_CMD_RESET:     cmdBootReset(p_cmd);      break;

    default:
      cmdSendResp(p_cmd, p_cmd->packet.cmd, ERR_CMD_NO_CMD, NULL, 0);
      ret = false;
      break;
  }

  return ret;
}

void cmdBootInfo(cmd_t *p_cmd)
{
  boot_info_t info;


  memset(&info, 0, sizeof(info));
  info.magic         = MAGIC_NUMBER;
  info.mode          = _DEF_DEV_MODE;
  info.boot_addr     = XIP_BASE + MONO42_FLASH_BOOT_OFS;
  info.boot_size     = MONO42_FLASH_APP_OFS - MONO42_FLASH_BOOT_OFS;
  info.firm_addr     = XIP_BASE + MONO42_FLASH_APP_OFS;
  info.firm_vec_addr = XIP_BASE + MONO42_FLASH_APP_OFS + APP_TAG_SIZE;
  info.firm_size     = MONO42_FLASH_SLOT_OFS - MONO42_FLASH_APP_OFS;
  info.tag_size      = APP_TAG_SIZE;
  info.max_fw_size   = MONO42_FLASH_SLOT_OFS - MONO42_FLASH_APP_OFS - APP_TAG_SIZE;
  info.family_id     = _DEF_UF2_FAMILY_ID;
  info.cmd_ver       = BOOT_CMD_VER;
  info.data_addr     = XIP_BASE + MONO42_FLASH_ASSET_OFS;
  info.data_size     = MONO42_FLASH_ASSET_SIZE;
  snprintf(info.name,    sizeof(info.name),    "%s", _DEF_BOARD_NAME);
  snprintf(info.version, sizeof(info.version), "%s", _DEF_FIRMWATRE_VERSION);

  cmdSendResp(p_cmd, p_cmd->packet.cmd, OK, (uint8_t *)&info, sizeof(info));
}

// 지금 도는 앱이라 이미지 CRC 는 다시 보지 않는다 (부트로더가 부팅 때 봤다). TAG 가 있는지만
void cmdBootVersion(cmd_t *p_cmd)
{
  boot_version_t   ver;
  const app_tag_t *p_tag = (const app_tag_t *)(XIP_BASE + MONO42_FLASH_APP_OFS);


  memset(&ver, 0, sizeof(ver));
  ver.img_type = p_tag->magic == APP_TAG_MAGIC ? BOOT_IMG_TAG : BOOT_IMG_NONE;
  if (ver.img_type == BOOT_IMG_TAG)
  {
    ver.fw_size = p_tag->size;
    ver.fw_crc  = p_tag->crc;
  }
  snprintf(ver.name,    sizeof(ver.name),    "%s", _DEF_BOARD_NAME);
  snprintf(ver.version, sizeof(ver.version), "%s", _DEF_FIRMWATRE_VERSION);

  cmdSendResp(p_cmd, p_cmd->packet.cmd, OK, (uint8_t *)&ver, sizeof(ver));
}

// zlib CRC32 (부트로더 bootCrc32 · download.py 와 같다)
static uint32_t crc32Calc(const uint8_t *p_data, uint32_t length)
{
  static uint32_t table[256];
  uint32_t        crc = 0xFFFFFFFFu;

  if (table[1] == 0)
  {
    for (uint32_t i = 0; i < 256; i++)
    {
      uint32_t c = i;
      for (int k = 0; k < 8; k++)
        c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
      table[i] = c;
    }
  }
  for (uint32_t i = 0; i < length; i++)
    crc = table[(crc ^ p_data[i]) & 0xFF] ^ (crc >> 8);
  return ~crc;
}

void cmdBootFirmCrc(cmd_t *p_cmd)
{
  uint32_t offset;
  uint32_t length;
  uint32_t base;
  uint32_t size;
  uint32_t crc;


  if (p_cmd->packet.length < 9)
  {
    cmdSendResp(p_cmd, p_cmd->packet.cmd, ERR_BOOT_WRONG_CMD, NULL, 0);
    return;
  }
  memcpy(&offset, &p_cmd->packet.data[0], 4);
  memcpy(&length, &p_cmd->packet.data[4], 4);

  switch (p_cmd->packet.data[8])
  {
    case BOOT_TARGET_FW:
      base = MONO42_FLASH_APP_OFS;
      size = MONO42_FLASH_SLOT_OFS - MONO42_FLASH_APP_OFS;
      break;
    case BOOT_TARGET_BOOT:                          // studio 가 든 부트로더가 릴리스 것과 같은지 본다 (읽기만)
      base = MONO42_FLASH_BOOT_OFS;
      size = MONO42_FLASH_APP_OFS - MONO42_FLASH_BOOT_OFS;
      break;
    case BOOT_TARGET_ASSET:
      base = MONO42_FLASH_ASSET_OFS;
      size = MONO42_FLASH_ASSET_SIZE;
      break;
    default:
      cmdSendResp(p_cmd, p_cmd->packet.cmd, ERR_BOOT_WRONG_CMD, NULL, 0);
      return;
  }
  if (length == 0 || offset >= size || length > size - offset)
  {
    cmdSendResp(p_cmd, p_cmd->packet.cmd, ERR_BOOT_WRONG_RANGE, NULL, 0);
    return;
  }

  crc = crc32Calc((const uint8_t *)(XIP_BASE + base + offset), length);
  cmdSendResp(p_cmd, p_cmd->packet.cmd, OK, (uint8_t *)&crc, 4);
}

void cmdBootFirmUpdate(cmd_t *p_cmd)
{
  cmdSendResp(p_cmd, p_cmd->packet.cmd, OK, NULL, 0);
  logPrintf("[  ] cmd : fw update -> bootloader\n");
  delay(100);                 // 응답 · 로그가 PC 로 나갈 시간
  resetToBoot();
}

void cmdBootReset(cmd_t *p_cmd)
{
  cmdSendResp(p_cmd, p_cmd->packet.cmd, OK, NULL, 0);
  delay(100);
  resetToReset();
}

#endif
