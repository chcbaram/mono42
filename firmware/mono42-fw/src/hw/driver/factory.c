#include "factory.h"
#include "flash.h"
#include "cli.h"
#include "log.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>


#ifdef _USE_HW_FACTORY

#define FACTORY_ADDR      MONO42_FLASH_FACTORY_OFS
#define FACTORY_SIZE      MONO42_FLASH_FACTORY_SIZE
#define FACTORY_CRC_LEN   (sizeof(factory_t) - 4)

_Static_assert(sizeof(factory_t) == 112, "factory_t size");
_Static_assert(FACTORY_ADDR % HW_FLASH_SECTOR_SIZE == 0, "factory sector align");


#if CLI_USE(HW_FACTORY)
static void cliFactory(cli_args_t *args);
#endif

static bool      is_valid = false;
static factory_t rec;                         // 112 B — 읽어 둔 것




static uint32_t crc32(uint32_t crc, const uint8_t *p, uint32_t len)
{
  crc = ~crc;
  while (len--)
  {
    crc ^= *p++;
    for (int k = 0; k < 8; k++)
      crc = (crc >> 1) ^ (0xEDB88320U & (0U - (crc & 1U)));
  }
  return ~crc;
}

static bool factoryLoad(void)
{
  factory_t r;

  flashRead(FACTORY_ADDR, (uint8_t *)&r, sizeof(r));
  is_valid = false;
  if (r.magic != FACTORY_MAGIC || r.size < FACTORY_CRC_LEN + 4 || r.size > sizeof(r) || r.model_id == 0)
    return false;
  // 앞으로 size 가 늘어나도 이 판은 아는 만큼만 읽는다. crc 는 size - 4 까지
  if (r.size == sizeof(r))
  {
    if (crc32(0, (const uint8_t *)&r, FACTORY_CRC_LEN) != r.crc)
      return false;
  }
  else
  {
    uint32_t crc;
    flashRead(FACTORY_ADDR + r.size - 4, (uint8_t *)&crc, 4);
    if (crc32(0, (const uint8_t *)(XIP_BASE + FACTORY_ADDR), r.size - 4) != crc)
      return false;
  }
  rec      = r;
  is_valid = true;
  return true;
}

bool factoryInit(void)
{
  factoryLoad();
  if (is_valid)
    logPrintf("[OK] factoryInit() model 0x%04X rev %d '%s'\n", rec.model_id, rec.hw_rev, rec.serial);
  else
    logPrintf("[OK] factoryInit() no record, default model 0x%04X rev %d\n", MONO42_MODEL_ID, MONO42_HW_REV);
#if CLI_USE(HW_FACTORY)
  cliAdd("factory", cliFactory);
#endif
  return true;
}

bool factoryIsValid(void)
{
  return is_valid;
}

const factory_t *factoryGet(void)
{
  return is_valid ? &rec : NULL;
}

uint16_t factoryGetModelId(void)
{
  return is_valid ? rec.model_id : MONO42_MODEL_ID;
}

uint8_t factoryGetHwRev(void)
{
  return is_valid ? rec.hw_rev : MONO42_HW_REV;
}

bool factoryWrite(uint16_t model_id, uint8_t hw_rev, const char *serial, uint32_t epoch)
{
  factory_t r;
  factory_t chk;

  if (model_id == 0)
    return false;
  memset(&r, 0, sizeof(r));
  r.magic      = FACTORY_MAGIC;
  r.ver        = FACTORY_VER;
  r.size       = sizeof(r);
  r.model_id   = model_id;
  r.hw_rev     = hw_rev;
  if (serial != NULL)
    strncpy(r.serial, serial, sizeof(r.serial) - 1);
  r.made_epoch = epoch;
  r.write_cnt  = is_valid ? rec.write_cnt + 1 : 1;
  r.crc        = crc32(0, (const uint8_t *)&r, FACTORY_CRC_LEN);

  if (!flashErase(FACTORY_ADDR, FACTORY_SIZE))
    return false;
  if (!flashWrite(FACTORY_ADDR, (uint8_t *)&r, sizeof(r)))
    return false;
  flashRead(FACTORY_ADDR, (uint8_t *)&chk, sizeof(chk));
  if (memcmp(&chk, &r, sizeof(r)) != 0)
    return false;
  return factoryLoad();
}

bool factoryClear(void)
{
  if (!flashErase(FACTORY_ADDR, FACTORY_SIZE))
    return false;
  factoryLoad();
  return !is_valid;
}


#if CLI_USE(HW_FACTORY)
void cliFactory(cli_args_t *args)
{
  if (args->argc == 1 && args->isStr(0, "info"))
  {
    cliPrintf("addr     : 0x%06X (%d KB)\n", FACTORY_ADDR, FACTORY_SIZE / 1024);
    if (is_valid)
    {
      cliPrintf("record   : ver %d, %d B, crc %08X, written %d times\n", rec.ver, rec.size, (unsigned)rec.crc,
                (int)rec.write_cnt);
      cliPrintf("model    : 0x%04X rev %d\n", rec.model_id, rec.hw_rev);
      cliPrintf("serial   : '%s'\n", rec.serial);
      cliPrintf("made     : %u (epoch)\n", (unsigned)rec.made_epoch);
    }
    else
    {
      cliPrintf("record   : none (magic %08X)\n", (unsigned)*(const uint32_t *)(XIP_BASE + FACTORY_ADDR));
      cliPrintf("model    : 0x%04X rev %d (board header default)\n", MONO42_MODEL_ID, MONO42_HW_REV);
    }
    return;
  }

  // factory set <model> <rev> [serial] — 확인을 위해 끝에 "yes"
  if ((args->argc == 4 || args->argc == 5) && args->isStr(0, "set") && args->isStr(args->argc - 1, "yes"))
  {
    uint16_t    model  = (uint16_t)args->getData(1);
    uint8_t     rev    = (uint8_t)args->getData(2);
    const char *serial = args->argc == 5 ? args->getStr(3) : "";
    bool        ok     = factoryWrite(model, rev, serial, 0);

    cliPrintf("factory set model 0x%04X rev %d '%s' : %s\n", model, rev, serial, ok ? "OK" : "FAIL");
    return;
  }

  if (args->argc == 2 && args->isStr(0, "clear") && args->isStr(1, "yes"))
  {
    cliPrintf("factory clear : %s\n", factoryClear() ? "OK" : "FAIL");
    return;
  }

  cliPrintf("factory info\n");
  cliPrintf("factory set <model> <rev> [serial] yes\n");
  cliPrintf("factory clear yes\n");
}
#endif

#endif
