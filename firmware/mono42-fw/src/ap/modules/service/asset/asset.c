#include "asset.h"
#include "module.h"
#include <string.h>
#include "hardware/regs/addressmap.h"


/*
 * asset — 플래시 자산 영역. 설명은 asset.h
 */


#define ASSET_MAGIC   0x4132344Du               // "M42A"
#define ASSET_BASE    ((const uint8_t *)(XIP_BASE + MONO42_FLASH_ASSET_OFS))

static bool assetModuleInit(void);
#if CLI_USE(HW_FLASH)
static void cliCmd(cli_args_t *args);
#endif

MODULE_DEF(asset)
{
  .name     = "asset",
  .priority = MODULE_PRI_HIGH,
  .init     = assetModuleInit,
};

static int8_t is_valid = -1;                    // -1 = 아직 안 봄




static bool headOk(void)
{
  const asset_head_t *h = (const asset_head_t *)ASSET_BASE;

  if (h->magic != ASSET_MAGIC || h->fmt != ASSET_FMT)
    return false;
  if (h->size < sizeof(asset_head_t) || h->size > MONO42_FLASH_ASSET_SIZE)
    return false;
  if (sizeof(asset_head_t) + h->count * sizeof(asset_entry_t) > h->size)
    return false;

  const asset_entry_t *e = (const asset_entry_t *)(ASSET_BASE + sizeof(asset_head_t));
  for (uint32_t i = 0; i < h->count; i++)
  {
    if (e[i].ofs > h->size || e[i].len > h->size - e[i].ofs || memchr(e[i].name, 0, ASSET_NAME_MAX) == NULL)
      return false;
  }
  return true;
}

bool assetIsValid(void)
{
  if (is_valid < 0)
    is_valid = headOk() ? 1 : 0;               // 여러 번 봐도 결과가 같아 잠금이 필요 없다
  return is_valid > 0;
}

const asset_head_t *assetGetHead(void)
{
  return assetIsValid() ? (const asset_head_t *)ASSET_BASE : NULL;
}

const uint8_t *assetFind(const char *name, uint32_t *p_len)
{
  if (!assetIsValid())
    return NULL;

  const asset_head_t  *h = (const asset_head_t *)ASSET_BASE;
  const asset_entry_t *e = (const asset_entry_t *)(ASSET_BASE + sizeof(asset_head_t));
  for (uint32_t i = 0; i < h->count; i++)
  {
    if (strcmp(e[i].name, name) == 0)
    {
      if (p_len != NULL)
        *p_len = e[i].len;
      return ASSET_BASE + e[i].ofs;
    }
  }
  return NULL;
}

static uint32_t crc32Update(uint32_t crc, const uint8_t *p, uint32_t len)
{
  static uint32_t table[256];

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
  for (uint32_t i = 0; i < len; i++)
    crc = table[(crc ^ p[i]) & 0xFF] ^ (crc >> 8);
  return crc;
}

bool assetCheck(uint32_t *p_crc)
{
  const asset_head_t *h = assetGetHead();

  if (h == NULL)
    return false;
  uint32_t crc = ~crc32Update(0xFFFFFFFFu, ASSET_BASE + sizeof(asset_head_t), h->size - sizeof(asset_head_t));
  if (p_crc != NULL)
    *p_crc = crc;
  return crc == h->crc;
}

bool assetModuleInit(void)
{
  logPrintf("[%s] asset %s\n", assetIsValid() ? "OK" : "E_", assetIsValid() ? assetGetHead()->tag : "none");
#if CLI_USE(HW_FLASH)
  cliAdd("asset", cliCmd);
#endif
  return true;
}

#if CLI_USE(HW_FLASH)
void cliCmd(cli_args_t *args)
{
  if (args->argc == 1 && args->isStr(0, "info"))
  {
    const asset_head_t *h = assetGetHead();

    cliPrintf("addr     : 0x%08X, area %d KB\n", (unsigned)(XIP_BASE + MONO42_FLASH_ASSET_OFS),
              MONO42_FLASH_ASSET_SIZE / 1024);
    if (h == NULL)
    {
      cliPrintf("asset    : none\n");
      return;
    }
    uint32_t t0 = millis(), crc = 0;
    bool     ok = assetCheck(&crc);
    cliPrintf("asset    : %s, ver %u, %d entries, %d B\n", h->tag, (unsigned)h->ver, (int)h->count, (int)h->size);
    cliPrintf("crc      : %08X %s (%d ms)\n", (unsigned)h->crc, ok ? "OK" : "FAIL", (int)(millis() - t0));
    const asset_entry_t *e = (const asset_entry_t *)(ASSET_BASE + sizeof(asset_head_t));
    for (uint32_t i = 0; i < h->count; i++)
      cliPrintf("  %-16s %8d B @ 0x%06X\n", e[i].name, (int)e[i].len, (unsigned)e[i].ofs);
    return;
  }
  cliPrintf("asset info\n");
}
#endif
