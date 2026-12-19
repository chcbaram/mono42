/*
 * fs.c — 내장 플래시의 작은 파일 시스템 littlefs (36)
 *
 * 공용 fs.h (181 개 프로젝트 판) 그대로. 설정 저장 nvs.c 가 이 위에서 돈다. 게임 · 큰 파일은 SD (32).
 *
 * 자리는 플래시 맨 끝 user 영역의 앞 508 KB (HW_FS_FLASH_OFFSET, 53 에서 60 → 508 KB). 마지막 4 KB 는 `flash test` 몫이다.
 * 파일은 닫거나 sync 하는 순간에 한꺼번에 바뀐다. 그 전에 전원이 끊기면 앞의 내용이 남는다.
 *
 * ★ 지우기 4 KB 에 50 ms 동안 인터럽트가 막힌다 (24). 게임 · 소리가 도는 중에는 쓰지 않는다.
 *
 * ★ 붙이지 못하면 포맷한다 (처음 켰을 때). 그래서 이 영역의 위치 · 크기를 바꾸면 설정이 지워진다.
 *
 * CLI `fs test` 는 PSRAM 에 만든 가짜 플래시에서 전원 끊김을 흉내 낸다. 진짜 플래시는 쓰지 않는다.
 */
#include "fs.h"


#ifdef _USE_HW_FS
#include "cli.h"
#include "flash.h"
#include "mem.h"


#define FS_CACHE_SIZE       HW_FLASH_PAGE_SIZE
#define FS_BLOCK_SIZE       HW_FLASH_SECTOR_SIZE
#define FS_BLOCK_COUNT      (FS_MAX_SIZE / FS_BLOCK_SIZE)

_Static_assert(HW_FS_FLASH_OFFSET >= HW_FLASH_USER_BEGIN, "fs is outside of the user area");
_Static_assert(HW_FS_FLASH_OFFSET + HW_FS_MAX_SIZE <= MONO42_FLASH_FACTORY_OFS, "fs overlaps the factory sector");
_Static_assert(HW_FS_FLASH_OFFSET + HW_FS_MAX_SIZE == 0xFFF000, "fs size changed — settings would be wiped");


static int fsDeviceRead(const struct lfs_config *c, lfs_block_t block, lfs_off_t off, void *buffer, lfs_size_t size);
static int fsDeviceProg(const struct lfs_config *c, lfs_block_t block, lfs_off_t off, const void *buffer, lfs_size_t size);
static int fsDeviceErase(const struct lfs_config *c, lfs_block_t block);
static int fsDeviceSync(const struct lfs_config *c);
static int fsDeviceLock(const struct lfs_config *c);
static int fsDeviceUnlock(const struct lfs_config *c);
#if CLI_USE(HW_FS)
static void cliFs(cli_args_t *args);
#endif

static bool        is_init = false;
static osMutexId_t h_mutex = NULL;
static lfs_t       lfs;

static uint32_t read_buf[FS_CACHE_SIZE / 4];
static uint32_t prog_buf[FS_CACHE_SIZE / 4];
static uint32_t lookahead_buf[4];                     // 16 B = 128 블록. 지금은 127 블록 (508 KB, 53)

static const struct lfs_config cfg =
{
  .read   = fsDeviceRead,
  .prog   = fsDeviceProg,
  .erase  = fsDeviceErase,
  .sync   = fsDeviceSync,
  .lock   = fsDeviceLock,
  .unlock = fsDeviceUnlock,

  .read_size        = 4,                              // XIP 로 그냥 읽는다
  .prog_size        = HW_FLASH_PAGE_SIZE,
  .block_size       = FS_BLOCK_SIZE,
  .block_count      = FS_BLOCK_COUNT,
  .cache_size       = FS_CACHE_SIZE,
  .lookahead_size   = sizeof(lookahead_buf),
  .block_cycles     = 500,                            // 이만큼 지우면 자리를 옮긴다 (원본 권장 100 ~ 1000)
  .read_buffer      = read_buf,
  .prog_buffer      = prog_buf,
  .lookahead_buffer = lookahead_buf,
};




bool fsInit(void)
{
  const osMutexAttr_t attr      = {.name = "fs", .attr_bits = osMutexPrioInherit};
  bool                is_format = false;
  int                 err;

  h_mutex = osMutexNew(&attr);

  err = lfs_mount(&lfs, &cfg);
  if (err != LFS_ERR_OK)
  {
    is_format = true;
    err       = lfs_format(&lfs, &cfg);
    if (err == LFS_ERR_OK)
      err = lfs_mount(&lfs, &cfg);
  }
  is_init = (err == LFS_ERR_OK);

  logPrintf("[%s] fsInit()\n", is_init ? "OK" : "E_");
  logPrintf("     littlefs %d.%d, %d KB%s\n", LFS_VERSION_MAJOR, LFS_VERSION_MINOR, FS_MAX_SIZE / 1024,
            is_format ? ", formatted" : "");
  if (!is_init)
    logPrintf("     err %d\n", err);

#if CLI_USE(HW_FS)
  cliAdd("fs", cliFs);
#endif
  return is_init;
}

bool fsIsInit(void)
{
  return is_init;
}

bool fsIsExist(const char *name)
{
  struct lfs_info info;

  return is_init && lfs_stat(&lfs, name, &info) == LFS_ERR_OK;
}

bool fsIsDir(const char *dirname)
{
  struct lfs_info info;

  return is_init && lfs_stat(&lfs, dirname, &info) == LFS_ERR_OK && info.type == LFS_TYPE_DIR;
}

int32_t fsGetFree(void)
{
  lfs_ssize_t used = is_init ? lfs_fs_size(&lfs) : -1;

  return used >= 0 ? (int32_t)(FS_BLOCK_COUNT - used) * FS_BLOCK_SIZE : 0;
}

int32_t fsGetSize(void)
{
  return FS_BLOCK_COUNT * FS_BLOCK_SIZE;
}

bool fsMakeDir(const char *dirname)
{
  int err;

  if (!is_init)
    return false;
  err = lfs_mkdir(&lfs, dirname);
  return err == LFS_ERR_OK || err == LFS_ERR_EXIST;
}

bool fsFileOpen(fs_t *p_fs, const char *name)
{
  p_fs->is_open = is_init && lfs_file_open(&lfs, &p_fs->file, name, LFS_O_RDWR | LFS_O_CREAT) == LFS_ERR_OK;
  return p_fs->is_open;
}

bool fsFileClose(fs_t *p_fs)
{
  if (!p_fs->is_open)
    return false;

  p_fs->is_open = false;
  return lfs_file_close(&lfs, &p_fs->file) == LFS_ERR_OK;
}

bool fsFileRewind(fs_t *p_fs)
{
  return p_fs->is_open && lfs_file_rewind(&lfs, &p_fs->file) == LFS_ERR_OK;
}

bool fsFileDel(const char *filename)
{
  return is_init && lfs_remove(&lfs, filename) == LFS_ERR_OK;
}

// 아래 다섯은 실패하면 음수
int32_t fsFileRead(fs_t *p_fs, uint8_t *p_data, uint32_t length)
{
  return p_fs->is_open ? lfs_file_read(&lfs, &p_fs->file, p_data, length) : LFS_ERR_BADF;
}

int32_t fsFileWrite(fs_t *p_fs, uint8_t *p_data, uint32_t length)
{
  return p_fs->is_open ? lfs_file_write(&lfs, &p_fs->file, p_data, length) : LFS_ERR_BADF;
}

int32_t fsFileSize(fs_t *p_fs)
{
  return p_fs->is_open ? lfs_file_size(&lfs, &p_fs->file) : LFS_ERR_BADF;
}

int32_t fsFileSeek(fs_t *p_fs, uint32_t seek_pos)
{
  return p_fs->is_open ? lfs_file_seek(&lfs, &p_fs->file, seek_pos, LFS_SEEK_SET) : LFS_ERR_BADF;
}

int32_t fsFileSync(fs_t *p_fs)
{
  return p_fs->is_open ? lfs_file_sync(&lfs, &p_fs->file) : LFS_ERR_BADF;
}


//-- littlefs 가 부르는 함수
//
int fsDeviceRead(const struct lfs_config *c, lfs_block_t block, lfs_off_t off, void *buffer, lfs_size_t size)
{
  return flashRead(HW_FS_FLASH_OFFSET + block * c->block_size + off, buffer, size) ? LFS_ERR_OK : LFS_ERR_IO;
}

int fsDeviceProg(const struct lfs_config *c, lfs_block_t block, lfs_off_t off, const void *buffer, lfs_size_t size)
{
  return flashWrite(HW_FS_FLASH_OFFSET + block * c->block_size + off, (uint8_t *)buffer, size) ? LFS_ERR_OK : LFS_ERR_IO;
}

int fsDeviceErase(const struct lfs_config *c, lfs_block_t block)
{
  return flashErase(HW_FS_FLASH_OFFSET + block * c->block_size, c->block_size) ? LFS_ERR_OK : LFS_ERR_IO;
}

int fsDeviceSync(const struct lfs_config *c)
{
  (void)c;
  return LFS_ERR_OK;                                  // flashWrite() 는 다 쓴 뒤에 돌아온다
}

int fsDeviceLock(const struct lfs_config *c)
{
  (void)c;
  return osMutexAcquire(h_mutex, osWaitForever) == osOK ? LFS_ERR_OK : LFS_ERR_IO;
}

int fsDeviceUnlock(const struct lfs_config *c)
{
  (void)c;
  osMutexRelease(h_mutex);
  return LFS_ERR_OK;
}




#if CLI_USE(HW_FS)

//-- 전원 끊김 시험 — PSRAM 에 만든 가짜 플래시
//
// cut_left 번째 쓰기 · 지우기에서 "전원이 끊긴다": 그 동작은 절반만 되고 뒤의 것은 모두 사라진다.
// 다시 붙였을 때 파일이 앞의 것이나 새것 중 하나여야 한다.
typedef struct
{
  uint8_t *p_mem;
  int32_t  cut_left;                                  // 음수 = 끊지 않는다
  bool     is_cut;
  uint32_t op_cnt;
} fs_sim_t;

static fs_sim_t sim;

static uint32_t simGetLength(uint32_t size)
{
  sim.op_cnt++;
  if (sim.is_cut)
    return 0;
  if (sim.cut_left == 0)
  {
    sim.is_cut = true;
    return size / 2;
  }
  if (sim.cut_left > 0)
    sim.cut_left--;
  return size;
}

static int simRead(const struct lfs_config *c, lfs_block_t block, lfs_off_t off, void *buffer, lfs_size_t size)
{
  memcpy(buffer, &sim.p_mem[block * c->block_size + off], size);
  return LFS_ERR_OK;
}

static int simProg(const struct lfs_config *c, lfs_block_t block, lfs_off_t off, const void *buffer, lfs_size_t size)
{
  uint8_t *p_dst = &sim.p_mem[block * c->block_size + off];
  uint32_t len   = simGetLength(size);

  for (uint32_t i = 0; i < len; i++)
    p_dst[i] &= ((const uint8_t *)buffer)[i];         // NOR: 1 → 0 만 된다
  return LFS_ERR_OK;
}

static int simErase(const struct lfs_config *c, lfs_block_t block)
{
  memset(&sim.p_mem[block * c->block_size], 0xFF, simGetLength(c->block_size));
  return LFS_ERR_OK;
}

#define SIM_DATA_MAX  600                             // 파일이 메타데이터 안에 있을 때와 따로 블록을 쓸 때를 모두 지난다

static void simFill(uint8_t *p_buf, uint32_t seq, uint32_t *p_len)
{
  *p_len = (seq % 3 == 0) ? SIM_DATA_MAX : 8 + (seq % 24);
  for (uint32_t i = 0; i < *p_len; i++)
    p_buf[i] = (uint8_t)(seq * 7 + i);
}

static bool simSave(lfs_t *p_lfs, const uint8_t *p_buf, uint32_t len)
{
  lfs_file_t file;
  bool       ret;

  if (lfs_file_open(p_lfs, &file, "cfg", LFS_O_WRONLY | LFS_O_CREAT | LFS_O_TRUNC) != LFS_ERR_OK)
    return false;
  ret = lfs_file_write(p_lfs, &file, p_buf, len) == (lfs_ssize_t)len;
  return lfs_file_close(p_lfs, &file) == LFS_ERR_OK && ret;
}

static bool simIsSame(lfs_t *p_lfs, const uint8_t *p_buf, uint32_t len)
{
  static uint8_t rd_buf[SIM_DATA_MAX + 1];
  lfs_file_t     file;
  lfs_ssize_t    rd_len;

  if (lfs_file_open(p_lfs, &file, "cfg", LFS_O_RDONLY) != LFS_ERR_OK)
    return false;
  rd_len = lfs_file_read(p_lfs, &file, rd_buf, sizeof(rd_buf));
  lfs_file_close(p_lfs, &file);
  return rd_len == (lfs_ssize_t)len && memcmp(rd_buf, p_buf, len) == 0;
}

static void fsTest(void)
{
  static lfs_t      sim_lfs;
  static uint32_t   rd_cache[FS_CACHE_SIZE / 4];
  static uint32_t   pg_cache[FS_CACHE_SIZE / 4];
  static uint32_t   look_buf[2];
  static uint8_t    old_buf[SIM_DATA_MAX];
  static uint8_t    new_buf[SIM_DATA_MAX];
  struct lfs_config sim_cfg = cfg;
  uint32_t          old_len;
  uint32_t          new_len;
  uint32_t          cut_cnt  = 0;
  uint32_t          keep_cnt = 0;
  uint32_t          bad_cnt  = 0;

  sim_cfg.read             = simRead;
  sim_cfg.prog             = simProg;
  sim_cfg.erase            = simErase;
  sim_cfg.read_buffer      = rd_cache;
  sim_cfg.prog_buffer      = pg_cache;
  sim_cfg.lookahead_buffer = look_buf;

  sim.p_mem = memMalloc(FS_MAX_SIZE);
  if (sim.p_mem == NULL)
  {
    cliPrintf("memMalloc() fail\n");
    return;
  }
  sim.cut_left = -1;
  sim.is_cut   = false;
  memset(sim.p_mem, 0xFF, FS_MAX_SIZE);

  simFill(old_buf, 0, &old_len);
  if (lfs_format(&sim_lfs, &sim_cfg) != 0 || lfs_mount(&sim_lfs, &sim_cfg) != 0 || !simSave(&sim_lfs, old_buf, old_len))
  {
    cliPrintf("prepare fail\n");
    memFree(sim.p_mem);
    return;
  }

  // 저장마다 0, 1, 2 … 번째 동작에서 끊는다. 끊기지 않고 끝나면 다음 저장
  for (uint32_t seq = 1; seq <= 300 && bad_cnt == 0 && cliKeepLoop(); seq++)
  {
    simFill(new_buf, seq, &new_len);

    for (int32_t cut = 0; bad_cnt == 0; cut++)
    {
      bool is_done;
      bool is_new;

      sim.cut_left = cut;
      is_done      = simSave(&sim_lfs, new_buf, new_len);
      is_done      = is_done && !sim.is_cut;
      if (sim.is_cut)
        cut_cnt++;

      // 다시 켠다
      sim.cut_left = -1;
      sim.is_cut   = false;
      lfs_unmount(&sim_lfs);
      if (lfs_mount(&sim_lfs, &sim_cfg) != 0)
      {
        bad_cnt++;
        break;
      }

      is_new = simIsSame(&sim_lfs, new_buf, new_len);
      if (is_done)
      {
        bad_cnt += is_new ? 0 : 1;
        break;
      }
      if (!is_new)
      {
        if (simIsSame(&sim_lfs, old_buf, old_len))
          keep_cnt++;
        else
          bad_cnt++;
        continue;
      }
      // 끊겼지만 이미 새것으로 바뀌었다. 더 뒤에서 끊어 볼 것이 없다
      break;
    }
    memcpy(old_buf, new_buf, new_len);
    old_len = new_len;
  }
  lfs_unmount(&sim_lfs);
  memFree(sim.p_mem);

  cliPrintf("power cut : %u times (kept old %u, got new %u)\n", (unsigned)cut_cnt, (unsigned)keep_cnt,
            (unsigned)(cut_cnt - keep_cnt - bad_cnt));
  cliPrintf("broken    : %u  %s\n", (unsigned)bad_cnt, bad_cnt == 0 ? "OK" : "FAIL");
}

void cliFs(cli_args_t *args)
{
  bool ret = false;

  if (args->argc == 1 && args->isStr(0, "info"))
  {
    cliPrintf("init    : %d\n", is_init);
    cliPrintf("version : littlefs %d.%d\n", LFS_VERSION_MAJOR, LFS_VERSION_MINOR);
    cliPrintf("area    : 0x%06X ~ 0x%06X\n", HW_FS_FLASH_OFFSET, HW_FS_FLASH_OFFSET + HW_FS_MAX_SIZE);
    cliPrintf("size    : %d KB, free %d KB\n", (int)(fsGetSize() / 1024), (int)(fsGetFree() / 1024));
    ret = true;
  }

  if (args->argc >= 1 && args->argc <= 2 && args->isStr(0, "list") && is_init)
  {
    struct lfs_info info;
    lfs_dir_t       dir;

    if (lfs_dir_open(&lfs, &dir, args->argc == 2 ? args->getStr(1) : "/") == LFS_ERR_OK)
    {
      while (lfs_dir_read(&lfs, &dir, &info) > 0)
      {
        if (info.type == LFS_TYPE_REG)
          cliPrintf("%6u  %s\n", (unsigned)info.size, info.name);
        else if (info.name[0] != '.')
          cliPrintf("        %s/\n", info.name);             // 폴더 (내장 게임 저장 save/, 53)
      }
      lfs_dir_close(&lfs, &dir);
    }
    ret = true;
  }

  if (args->argc == 2 && args->isStr(0, "format") && args->isStr(1, "yes"))
  {
    int err;

    is_init = false;
    lfs_unmount(&lfs);
    err = lfs_format(&lfs, &cfg);
    if (err == LFS_ERR_OK)
      err = lfs_mount(&lfs, &cfg);
    is_init = (err == LFS_ERR_OK);
    cliPrintf("format : %s\n", is_init ? "OK" : "FAIL");
    ret = true;
  }

  if (args->argc == 1 && args->isStr(0, "test"))
  {
    fsTest();
    ret = true;
  }

  if (!ret)
  {
    cliPrintf("fs info\n");
    cliPrintf("fs list [dir]\n");
    cliPrintf("fs test         (power cut simulation in PSRAM)\n");
    cliPrintf("fs format yes   (erase all settings)\n");
  }
}
#endif

#endif
