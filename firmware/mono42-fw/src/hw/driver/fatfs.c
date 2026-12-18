/*
 * fatfs.c — FatFs 를 SD 에 붙인다 (32)
 *
 * 공용 fatfs.h (11_game 판) 그대로. FatFs 가 부르는 것 (디스크 · 잠금 · 메모리 · 시각) 과 마운트가 여기 있다.
 * 파일은 ff.h 의 f_open() … 을 바로 쓴다. 경로는 "/games/..." 처럼 드라이브 번호 없이.
 *
 * ★ 잠금은 한 번만 만들고 지우지 않는다. 원본 예제처럼 f_mount() 때마다 지우면, 카드를 뺀 순간
 *   파일을 쓰던 스레드가 지워진 뮤텍스를 쥐고 있게 된다. 재귀 뮤텍스라 fatfsReInit() 이 쥔 채로
 *   f_mount() (안에서 또 잠근다) 를 부를 수 있다 → 진행 중인 파일 작업이 끝난 뒤에만 바뀐다.
 *   카드를 바꾼 뒤 예전에 열어 둔 파일은 FatFs 가 FR_INVALID_OBJECT 로 거른다.
 */
#include "fatfs.h"
#include "mem.h"


#ifdef _USE_HW_FATFS
#include "cli.h"
#include "sd.h"
#include "rtc.h"
#include "ff.h"
#include "diskio.h"


#if CLI_USE(HW_FATFS)
static void cliFatfs(cli_args_t *args);
#endif

static FATFS       fat_fs;
static bool        is_init              = false;
static osMutexId_t h_mutex[FF_VOLUMES + 1];




bool fatfsInit(void)
{
#if CLI_USE(HW_FATFS)
  cliAdd("fatfs", cliFatfs);
#endif
  return ff_mutex_create(0);                          // 마운트는 카드가 준비되면 fatfsReInit()
}

// 카드가 있으면 다시 붙이고, 없으면 뗀다
bool fatfsReInit(void)
{
  if (!ff_mutex_take(0))
    return false;

  f_mount(NULL, "", 0);
  is_init = sdIsInit() && f_mount(&fat_fs, "", 1) == FR_OK;

  ff_mutex_give(0);
  return is_init;
}


//-- FatFs 가 부르는 함수
//
DSTATUS disk_status(BYTE pdrv)
{
  (void)pdrv;
  return sdIsInit() ? 0 : STA_NOINIT;
}

DSTATUS disk_initialize(BYTE pdrv)
{
  return disk_status(pdrv);                           // 카드를 켜는 것은 sdUpdate()
}

DRESULT disk_read(BYTE pdrv, BYTE *buff, LBA_t sector, UINT count)
{
  (void)pdrv;
  if (!sdIsInit())
    return RES_NOTRDY;
  return sdReadBlocks(sector, buff, count, 1000) ? RES_OK : RES_ERROR;
}

DRESULT disk_write(BYTE pdrv, const BYTE *buff, LBA_t sector, UINT count)
{
  (void)pdrv;
  if (!sdIsInit())
    return RES_NOTRDY;
  return sdWriteBlocks(sector, (uint8_t *)buff, count, 1000) ? RES_OK : RES_ERROR;
}

DRESULT disk_ioctl(BYTE pdrv, BYTE cmd, void *buff)
{
  (void)pdrv;
  (void)buff;
  if (!sdIsInit())
    return RES_NOTRDY;
  return cmd == CTRL_SYNC ? RES_OK : RES_PARERR;      // sdWriteBlocks() 는 카드가 다 쓴 뒤에 돌아온다
}

DWORD get_fattime(void)
{
  rtc_info_t info;

  if (!rtcIsTimeSet() || !rtcGetInfo(&info))
    return (DWORD)(2026 - 1980) << 25 | 1 << 21 | 1 << 16;

  return (DWORD)(info.date.year + 2000 - 1980) << 25 | (DWORD)info.date.month << 21 | (DWORD)info.date.day << 16 |
         (DWORD)info.time.hours << 11 | (DWORD)info.time.minutes << 5 | (DWORD)info.time.seconds >> 1;
}

int ff_mutex_create(int vol)
{
  const osMutexAttr_t attr = {.name = "fatfs", .attr_bits = osMutexRecursive | osMutexPrioInherit};

  if (h_mutex[vol] == NULL)
    h_mutex[vol] = osMutexNew(&attr);
  return h_mutex[vol] != NULL;
}

void ff_mutex_delete(int vol)
{
  (void)vol;
}

int ff_mutex_take(int vol)
{
  return osMutexAcquire(h_mutex[vol], osWaitForever) == osOK;     // 큰 파일을 쓰는 동안은 1 초를 넘길 수 있다
}

void ff_mutex_give(int vol)
{
  osMutexRelease(h_mutex[vol]);
}

// LFN 작업 버퍼 · dir_clear (f_mkdir) 의 지우기 버퍼. RTOS 힙이 아니라 PSRAM 힙 (mem, TLSF) 에서 받는다 (53).
// dir_clear 는 클러스터 크기 (최대 32 KB) 부터 받아 보고 실패하면 반씩 줄인다 — 실패가 정상 흐름이다.
// RTOS 힙 (44 KB, 55 에서 줄임) 에서 받으면 실패마다 MallocFailed 훅이 보드를 리셋한다 (f_mkdir = 리셋).
// 쓰기는 PSRAM 에서 바로 보내도 되고 (sd.c), 읽기는 sd.c 가 SRAM 을 거친다.
void *ff_memalloc(UINT msize)
{
  return memMalloc(msize);
}

void ff_memfree(void *mblock)
{
  memFree(mblock);
}




#if CLI_USE(HW_FATFS)
void cliFatfs(cli_args_t *args)
{
  static FATFS  *p_fs;
  static DIR     dir;
  static FILINFO fno;                                 // 긴 이름 버퍼가 커서 스택에 두지 않는다
  bool           ret = false;
  FRESULT        res;

  if (args->argc == 1 && args->isStr(0, "info"))
  {
    DWORD    free_clust;
    uint32_t pre_time = millis();

    cliPrintf("mounted : %d\n", is_init);
    res = f_getfree("", &free_clust, &p_fs);
    if (res == FR_OK)
    {
      const char *type_str[] = {"?", "FAT12", "FAT16", "FAT32", "exFAT"};

      cliPrintf("type    : %s, cluster %d KB\n", type_str[p_fs->fs_type], p_fs->csize / 2);
      cliPrintf("total   : %u MB\n", (unsigned)((uint64_t)(p_fs->n_fatent - 2) * p_fs->csize / 2048));
      cliPrintf("free    : %u MB\n", (unsigned)((uint64_t)free_clust * p_fs->csize / 2048));
      cliPrintf("time    : %d ms\n", (int)(millis() - pre_time));
    }
    else
    {
      cliPrintf("err     : %d%s\n", res, res == FR_NO_FILESYSTEM ? " (not FAT, format it as FAT32)" : "");
    }
    ret = true;
  }

  if ((args->argc == 1 || args->argc == 2) && args->isStr(0, "dir"))
  {
    res = f_opendir(&dir, args->argc == 2 ? args->getStr(1) : "/");
    while (res == FR_OK && cliKeepLoop())
    {
      res = f_readdir(&dir, &fno);
      if (res != FR_OK || fno.fname[0] == 0)
        break;
      if (fno.fattrib & AM_DIR)
        cliPrintf("%10s  %s/\n", "", fno.fname);
      else
        cliPrintf("%10u  %s\n", (unsigned)fno.fsize, fno.fname);
    }
    if (res == FR_OK)
      f_closedir(&dir);
    else
      cliPrintf("err : %d\n", res);
    ret = true;
  }

  if (!ret)
  {
    cliPrintf("fatfs info\n");
    cliPrintf("fatfs dir [path]\n");
  }
}
#endif

#endif
