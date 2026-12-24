#include "cmd_rf.h"
#include "cmd_dev.h"
#include "cmd_file.h"
#include "service/rf/rf.h"
#include "service/rf/rf_flash.h"


#ifdef _USE_HW_CMD

#define RF_FW_IDLE_MS     10000                   // 받다가 이만큼 조용하면 버린다
#define RF_FW_BOOT_MS     5000

typedef struct
{
  rf_fw_begin_t   head;
  rf_fw_stat_t    stat;
  rf_flash_prog_t prog;
  uint8_t        *buf;                            // PSRAM
  uint32_t        got;
  uint32_t        last_ms;
  uint32_t        t0;
} rf_fw_t;

static rf_fw_t fw PSRAM_BSS;                      // cmd 스레드만
static bool    is_init = false;




static void fwFree(rf_fw_phase_t phase, uint16_t err)
{
  memFree(fw.buf);
  fw.buf        = NULL;
  fw.stat.phase = phase;
  fw.stat.err   = err;
}

static uint32_t crc32(const uint8_t *p, uint32_t len)
{
  uint32_t crc = ~0U;

  while (len--)
  {
    crc ^= *p++;
    for (int k = 0; k < 8; k++)
      crc = (crc >> 1) ^ (0xEDB88320 & (0 - (crc & 1)));
  }
  return ~crc;
}

static bool isWriting(void)
{
  return fw.stat.phase == RF_FW_WRITE || fw.stat.phase == RF_FW_BOOT;
}

static uint16_t fwBegin(const cmd_packet_t *pkt)
{
  rf_fw_begin_t h;

  if (isWriting())
    return ERR_RF_BUSY;
  if (pkt->length < sizeof(h))
    return ERR_FILE_BAD_ARG;
  memcpy(&h, pkt->data, sizeof(h));
  if (h.chip != DEV_CHIP_NRF52840 || h.size == 0 || h.size > RF_IMAGE_MAX)
    return ERR_RF_BAD_IMAGE;

  fwFree(RF_FW_IDLE, OK);
  memset(&fw, 0, sizeof(fw));
  if ((fw.buf = memMalloc(h.size)) == NULL)
    return ERR_FILE_NO_MEM;
  fw.head       = h;
  fw.last_ms    = millis();
  fw.stat.phase = RF_FW_RECV;
  return OK;
}

static uint16_t fwData(const cmd_packet_t *pkt)
{
  uint32_t ofs, n;

  if (fw.stat.phase != RF_FW_RECV)
    return ERR_FILE_NO_SESSION;
  if (pkt->length <= 4)
    return ERR_FILE_BAD_ARG;
  memcpy(&ofs, pkt->data, 4);
  n = pkt->length - 4;
  if (ofs != fw.got || n > fw.head.size - fw.got)
    return ERR_FILE_BAD_ARG;
  memcpy(&fw.buf[ofs], &pkt->data[4], n);
  fw.got    += n;
  fw.last_ms = millis();
  return OK;
}

static uint16_t fwEnd(void)
{
  uint16_t err;

  if (fw.stat.phase != RF_FW_RECV)
    return ERR_FILE_NO_SESSION;
  if (fw.got != fw.head.size || crc32(fw.buf, fw.head.size) != fw.head.crc)
    err = ERR_FILE_CRC;
  else
    err = rfFlashBegin(fw.buf, fw.head.size, (fw.head.flags & RF_FW_FLAG_UNLOCK) != 0);
  if (err != OK)
  {
    fwFree(RF_FW_FAIL, err);
    return err;
  }
  fw.t0         = millis();
  fw.stat.phase = RF_FW_WRITE;
  logPrintf("[  ] rf : flash %d B\n", (int)fw.head.size);
  return OK;
}

bool cmdRfProcess(cmd_t *p_cmd)
{
  cmd_packet_t *pkt = &p_cmd->packet;
  uint16_t      err = OK;

  if (pkt->cmd < 0x0400 || pkt->cmd > 0x04FF)
    return false;
  if (!is_init)
  {
    memset(&fw, 0, sizeof(fw));
    is_init = true;
  }

  switch (pkt->cmd)
  {
    case RF_FW_CMD_INFO:
    {
      rf_mod_info_t m;
      rf_info_t     ri;

      memset(&m, 0, sizeof(m));
      m.state = rfGetInfo(&ri);
      if (m.state == 1)
      {
        m.proto = ri.proto;
        m.chip  = ri.chip;
        m.caps  = ri.caps;
        memcpy(m.mac, ri.mac, sizeof(m.mac));
        memcpy(m.version, ri.version, sizeof(m.version));
      }
      cmdSendResp(p_cmd, pkt->cmd, OK, (uint8_t *)&m, sizeof(m));
      return true;
    }

    case RF_FW_CMD_STAT:
      cmdSendResp(p_cmd, pkt->cmd, OK, (uint8_t *)&fw.stat, sizeof(fw.stat));
      return true;

    case RF_FW_CMD_BEGIN: err = fwBegin(pkt); break;
    case RF_FW_CMD_DATA:  err = fwData(pkt);  break;
    case RF_FW_CMD_END:   err = fwEnd();      break;

    case RF_FW_CMD_ABORT:
      if (isWriting())
        err = ERR_RF_BUSY;
      else
        fwFree(RF_FW_IDLE, OK);
      break;

    default:
      err = ERR_CMD_NO_CMD;
      break;
  }
  cmdSendResp(p_cmd, pkt->cmd, err, NULL, 0);
  return true;
}

void cmdRfUpdate(void)
{
  uint16_t err;

  if (!is_init)
    return;
  switch (fw.stat.phase)
  {
    case RF_FW_RECV:
      if (millis() - fw.last_ms > RF_FW_IDLE_MS)
        fwFree(RF_FW_IDLE, OK);
      break;

    case RF_FW_WRITE:
    {
      bool is_done = rfFlashStep(&fw.prog, &err);

      fw.stat.pages   = (uint16_t)fw.prog.total;
      fw.stat.written = (uint16_t)fw.prog.written;
      fw.stat.percent = (uint8_t)(fw.prog.done * 100 / fw.prog.total);
      fw.stat.ms      = millis() - fw.t0;
      if (is_done)
      {
        logPrintf("[%s] rf : flash %d of %d pages, %d ms\n", err == OK ? "OK" : "E_", (int)fw.prog.written, (int)fw.prog.total, (int)fw.stat.ms);
        fwFree(err == OK ? RF_FW_BOOT : RF_FW_FAIL, err);
        fw.last_ms = millis();
      }
      break;
    }

    case RF_FW_BOOT:
      if (rfIsReady())
        fw.stat.phase = RF_FW_DONE;
      else if (millis() - fw.last_ms > RF_FW_BOOT_MS)
        fwFree(RF_FW_FAIL, ERR_RF_BOOT);
      break;

    default:
      break;
  }
}

#endif
