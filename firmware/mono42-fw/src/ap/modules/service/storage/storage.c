#include "module.h"
#include "service/storage/storage.h"


#if defined(_USE_HW_SD) && defined(_USE_HW_FATFS)
#include "ff.h"
#include "mem.h"
#include <stdlib.h>
#include <string.h>


/*
 * storage — SD 카드를 붙이고 떼는 스레드, 전원이 꺼져도 안전한 저장 (32)
 *
 * 저장 순서 (FAT 의 f_rename 은 있는 파일을 덮지 못한다)
 *   1. <이름>.tmp 에 다 쓰고 닫는다
 *   2. <이름>     → <이름>.bak
 *   3. <이름>.tmp → <이름>
 *   4. <이름>.bak 를 지운다
 * 어디서 끊겨도 <이름> 이나 <이름>.bak 중 하나는 온전하다. <이름> 이 없고 .bak 이 있으면 2 와 3 사이에서
 * 끊긴 것이므로 .bak 을 되돌린다. .tmp 만 있으면 다 쓰였는지 알 수 없어 쓰지 않는다.
 */


#define STORAGE_TEST_DIR    "/m42_test"


static bool storageModuleInit(void);
static void storageThread(void const *arg);
#if CLI_USE(HW_SD)
static void cliStorage(cli_args_t *args);
#endif

MODULE_DEF(storage)
{
  .name     = "storage",
  .priority = MODULE_PRI_NORMAL,
  .init     = storageModuleInit,
};

static volatile bool is_ready = false;
static osMutexId_t   h_mutex  = NULL;                 // 아래 정적 버퍼와 저장 순서를 지킨다
static FIL           file;
static FILINFO       fno;
static char          tmp_path[STORAGE_PATH_MAX + 8];
static char          bak_path[STORAGE_PATH_MAX + 8];




bool storageModuleInit(void)
{
  const osMutexAttr_t attr = {.name = "storage", .attr_bits = osMutexPrioInherit};

  h_mutex = osMutexNew(&attr);
  if (h_mutex == NULL)
    return false;

#if CLI_USE(HW_SD)
  cliAdd("storage", cliStorage);
#endif
  return threadCreate("storage", storageThread, NULL, _HW_DEF_THREAD_STORAGE_PRI, _HW_DEF_THREAD_STORAGE_STACK);
}

void storageThread(void const *arg)
{
  (void)arg;

  while (1)
  {
    switch (sdUpdate())
    {
      case SDCARD_CONNECTED:
        is_ready = fatfsReInit();
        logPrintf("[%s] storage : card in, %s\n", is_ready ? "OK" : "E_", is_ready ? "mounted" : "no FAT32");
        break;

      case SDCARD_DISCONNECTED:
        is_ready = false;
        fatfsReInit();
        logPrintf("[  ] storage : card out\n");
        break;

      case SDCARD_ERROR:
        logPrintf("[E_] storage : card init fail\n");
        break;

      default:
        break;
    }
    delay(20);
  }
}

bool storageIsReady(void)
{
  return is_ready;
}

static bool storageIsExist(const char *p_path)
{
  return f_stat(p_path, &fno) == FR_OK;
}

// 이름을 만들고, 지난번 저장이 끊겼으면 되돌린다
static bool storagePrepare(const char *p_path)
{
  if (!is_ready || strlen(p_path) >= STORAGE_PATH_MAX)
    return false;

  snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", p_path);
  snprintf(bak_path, sizeof(bak_path), "%s.bak", p_path);

  if (f_stat(p_path, &fno) == FR_NO_FILE && storageIsExist(bak_path))
    return f_rename(bak_path, p_path) == FR_OK;
  return true;
}

bool storageLoad(const char *p_path, void *p_data, uint32_t max_len, uint32_t *p_len)
{
  bool ret = false;
  UINT len = 0;

  osMutexAcquire(h_mutex, osWaitForever);
  if (storagePrepare(p_path) && f_open(&file, p_path, FA_READ) == FR_OK)
  {
    uint32_t size = f_size(&file);

    ret = size <= max_len && f_read(&file, p_data, size, &len) == FR_OK && len == size;
    f_close(&file);
  }
  osMutexRelease(h_mutex);

  if (p_len != NULL)
    *p_len = ret ? len : 0;
  return ret;
}

bool storageSave(const char *p_path, const void *p_data, uint32_t length)
{
  bool ret = false;
  UINT len = 0;

  osMutexAcquire(h_mutex, osWaitForever);
  if (storagePrepare(p_path) && f_open(&file, tmp_path, FA_WRITE | FA_CREATE_ALWAYS) == FR_OK)
  {
    ret = f_write(&file, p_data, length, &len) == FR_OK && len == length;
    ret = f_close(&file) == FR_OK && ret;             // 닫을 때 크기와 FAT 가 적힌다

    if (ret && storageIsExist(p_path))
    {
      f_unlink(bak_path);                             // 4 에서 끊긴 찌꺼기
      ret = f_rename(p_path, bak_path) == FR_OK;
    }
    ret = ret && f_rename(tmp_path, p_path) == FR_OK;
    if (ret)
      f_unlink(bak_path);
    else
      f_unlink(tmp_path);
  }
  osMutexRelease(h_mutex);
  return ret;
}




#if CLI_USE(HW_SD)
static bool storageTestPut(const char *p_path, const char *p_str)
{
  static FIL test_file;
  UINT       len = 0;

  if (f_open(&test_file, p_path, FA_WRITE | FA_CREATE_ALWAYS) != FR_OK)
    return false;
  f_write(&test_file, p_str, strlen(p_str), &len);
  return f_close(&test_file) == FR_OK && len == strlen(p_str);
}

static bool storageTestIs(const char *p_path, const char *p_str)
{
  char     buf[32] = {0, };
  uint32_t len;

  return storageLoad(p_path, buf, sizeof(buf) - 1, &len) && strcmp(buf, p_str) == 0;
}

static void storageTestPrint(const char *p_name, bool is_ok)
{
  cliPrintf("%-28s : %s\n", p_name, is_ok ? "OK" : "FAIL");
}

static void storageTestClean(void)
{
  f_unlink(STORAGE_TEST_DIR "/save.m42");
  f_unlink(STORAGE_TEST_DIR "/save.m42.tmp");
  f_unlink(STORAGE_TEST_DIR "/save.m42.bak");
  f_unlink(STORAGE_TEST_DIR "/한글 긴 파일 이름 시험.txt");
  f_unlink(STORAGE_TEST_DIR "/bench.bin");
  f_unlink(STORAGE_TEST_DIR);                         // 비어 있을 때만 지워진다
}

static void storageTest(void)
{
  const char *p_path = STORAGE_TEST_DIR "/save.m42";
  const char *p_bak  = STORAGE_TEST_DIR "/save.m42.bak";
  const char *p_tmp  = STORAGE_TEST_DIR "/save.m42.tmp";
  const char *p_long = STORAGE_TEST_DIR "/한글 긴 파일 이름 시험.txt";

  storageTestClean();
  f_mkdir(STORAGE_TEST_DIR);

  storageTestPrint("save new", storageSave(p_path, "one", 3) && storageTestIs(p_path, "one"));
  storageTestPrint("save over", storageSave(p_path, "two!", 4) && storageTestIs(p_path, "two!"));
  storageTestPrint("no .tmp .bak left", f_stat(p_bak, NULL) == FR_NO_FILE && f_stat(p_tmp, NULL) == FR_NO_FILE);

  // 끊긴 상태를 만들어 되돌아오는지
  storageTestPrint("cut while writing .tmp", storageTestPut(p_tmp, "ga") && storageTestIs(p_path, "two!"));
  storageTestPrint("cut between renames", f_rename(p_path, p_bak) == FR_OK && storageTestIs(p_path, "two!"));
  storageTestPrint("cut before .bak delete", storageTestPut(p_bak, "old") && storageTestIs(p_path, "two!") &&
                                             storageSave(p_path, "three", 5) && storageTestIs(p_path, "three"));
  f_unlink(p_path);
  storageTestPrint("first save cut (.tmp only)", storageTestPut(p_tmp, "ga") && !storageTestIs(p_path, "ga"));

  storageTestPrint("long utf-8 name", storageSave(p_long, "ok", 2) && storageTestIs(p_long, "ok"));
  storageTestClean();
  storageTestPrint("test files removed", f_stat(STORAGE_TEST_DIR, NULL) == FR_NO_FILE);
}

#define BENCH_FILE_SIZE     (4 * 1024 * 1024)

static void storageBenchRun(const char *p_name, uint8_t *p_buf, uint32_t buf_len)
{
  static FIL bench_file;
  uint32_t   err_cnt = 0;
  uint32_t   wr_us   = 0;
  uint32_t   rd_us   = 0;
  uint32_t   max_us  = 0;
  bool       is_ok   = true;
  UINT       len;

  if (f_open(&bench_file, STORAGE_TEST_DIR "/bench.bin", FA_READ | FA_WRITE | FA_CREATE_ALWAYS) != FR_OK)
  {
    cliPrintf("open fail\n");
    return;
  }

  for (uint32_t pos = 0; is_ok && pos < BENCH_FILE_SIZE; pos += buf_len)
  {
    for (uint32_t i = 0; i < buf_len; i++)
      p_buf[i] = (uint8_t)((pos + i) * 31 + ((pos + i) >> 9));

    uint32_t pre_us = micros();
    is_ok = f_write(&bench_file, p_buf, buf_len, &len) == FR_OK && len == buf_len;
    uint32_t exe_us = micros() - pre_us;

    wr_us += exe_us;
    if (exe_us > max_us) max_us = exe_us;
  }
  is_ok = f_sync(&bench_file) == FR_OK && is_ok;
  is_ok = f_rewind(&bench_file) == FR_OK && is_ok;

  for (uint32_t pos = 0; is_ok && pos < BENCH_FILE_SIZE; pos += buf_len)
  {
    memset(p_buf, 0, buf_len);

    uint32_t pre_us = micros();
    is_ok = f_read(&bench_file, p_buf, buf_len, &len) == FR_OK && len == buf_len;
    rd_us += micros() - pre_us;

    for (uint32_t i = 0; i < buf_len; i++)
    {
      if (p_buf[i] != (uint8_t)((pos + i) * 31 + ((pos + i) >> 9)))
        err_cnt++;
    }
  }
  f_close(&bench_file);

  cliPrintf("%-14s %3d KB : write %5d KB/s (max %3d ms), read %5d KB/s, bad %u %s\n", p_name, (int)(buf_len / 1024),
            wr_us ? (int)((uint64_t)BENCH_FILE_SIZE * 1000000 / 1024 / wr_us) : 0, (int)(max_us / 1000),
            rd_us ? (int)((uint64_t)BENCH_FILE_SIZE * 1000000 / 1024 / rd_us) : 0, (unsigned)err_cnt, is_ok ? "" : "FAIL");
}

static void storageBench(void)
{
  uint32_t       *sram_buf = malloc(16 * 1024 + 4);   // SRAM 쪽은 잴 때만 잡는다 (55, SRAM 비우기)
  uint8_t        *p_psram  = memMalloc(64 * 1024);

  if (sram_buf == NULL)
  {
    cliPrintf("no sram for bench\n");
    memFree(p_psram);
    return;
  }
  storageTestClean();
  f_mkdir(STORAGE_TEST_DIR);

  storageBenchRun("SRAM", (uint8_t *)sram_buf, 4 * 1024);
  storageBenchRun("SRAM", (uint8_t *)sram_buf, 16 * 1024);
  storageBenchRun("SRAM unaligned", (uint8_t *)sram_buf + 1, 16 * 1024);
  if (p_psram != NULL)
  {
    storageBenchRun("PSRAM", p_psram, 16 * 1024);
    storageBenchRun("PSRAM", p_psram, 64 * 1024);
    memFree(p_psram);
  }
  free(sram_buf);
  storageTestClean();
}

// zlib crc32 (PC 쪽 zlib.crc32 와 같다). 시험 도구용이라 표 없이
static uint32_t recvCrc32(const uint8_t *p, uint32_t len)
{
  uint32_t crc = 0xFFFFFFFF;

  for (uint32_t i = 0; i < len; i++)
  {
    crc ^= p[i];
    for (int k = 0; k < 8; k++)
      crc = (crc >> 1) ^ (0xEDB88320 & (0 - (crc & 1)));
  }
  return ~crc;
}

// CLI 포트에서 한 바이트 (1 초 안에 오지 않으면 false)
static bool recvByte(uint8_t *p_b)
{
  uint32_t pre_ms = millis();

  while (cliAvailable() == 0)
  {
    if (millis() - pre_ms >= 1000)
      return false;
    delay(1);
  }
  *p_b = cliRead();
  return true;
}

// storage recv: CLI 포트로 바이트를 그대로 받아 파일로 (tools/sd_put.py, 53). 폴더는 만든다.
// CLI 한 줄은 짧아 (cli.h) 경로는 명령에 넣지 않고 "ready" 뒤에 "<경로>\n" + len 바이트로 받는다.
// 1 초 동안 안 오면 그만둔다. crc (내용만) 가 맞을 때만 storageSave (원자적)
static void storageRecv(uint32_t len, uint32_t crc)
{
  uint8_t *buf;
  uint32_t got = 0, pre_ms, t0 = millis();
  char     p_path[STORAGE_PATH_MAX];
  char     dir[STORAGE_PATH_MAX];
  uint32_t pl = 0;
  uint8_t  b;

  if (len > 4 * 1024 * 1024 || (buf = memMalloc(len ? len : 1)) == NULL)
  {
    cliPrintf("recv fail : bad args or no memory\n");
    return;
  }
  cliPrintf("ready\n");
  while (recvByte(&b) && b != '\n' && pl < sizeof(p_path) - 1)
    p_path[pl++] = (char)b;
  p_path[pl] = 0;
  if (b != '\n' || p_path[0] != '/')
  {
    cliPrintf("recv fail : path\n");
    memFree(buf);
    return;
  }
  pre_ms = millis();
  while (got < len && millis() - pre_ms < 1000)
  {
    if (cliAvailable() > 0)
    {
      buf[got++] = cliRead();
      pre_ms     = millis();
    }
    else
    {
      delay(1);
    }
  }
  if (got != len)
  {
    cliPrintf("recv fail : timeout %d / %d\n", (int)got, (int)len);
  }
  else if (recvCrc32(buf, len) != crc)
  {
    cliPrintf("recv fail : crc %08X != %08X\n", (unsigned)recvCrc32(buf, len), (unsigned)crc);
  }
  else
  {
    for (const char *p = strchr(p_path + 1, '/'); p != NULL; p = strchr(p + 1, '/'))
    {
      memcpy(dir, p_path, (size_t)(p - p_path));
      dir[p - p_path] = 0;
      f_mkdir(dir);                                    // 있으면 FR_EXIST
    }
    if (storageSave(p_path, buf, len))
      cliPrintf("recv OK : %s %d B, %d ms\n", p_path, (int)len, (int)(millis() - t0));
    else
      cliPrintf("recv fail : save %s\n", p_path);
  }
  memFree(buf);
}

void cliStorage(cli_args_t *args)
{
  bool ret = false;

  if (args->argc == 1 && args->isStr(0, "info"))
  {
    cliPrintf("card  : %s\n", sdGetStateMsg());
    cliPrintf("ready : %d\n", is_ready);
    ret = true;
  }

  if (args->argc == 1 && (args->isStr(0, "test") || args->isStr(0, "bench")))
  {
    if (!is_ready)
      cliPrintf("not ready\n");
    else if (args->isStr(0, "test"))
      storageTest();
    else
      storageBench();
    ret = true;
  }

  if (args->argc == 3 && args->isStr(0, "recv"))
  {
    if (!is_ready)
      cliPrintf("not ready\n");
    else
      storageRecv((uint32_t)strtoul(args->getStr(1), NULL, 0), (uint32_t)strtoul(args->getStr(2), NULL, 16));
    ret = true;
  }

  if (args->argc == 2 && args->isStr(0, "rm"))
  {
    FRESULT fr = f_unlink(args->getStr(1));
    cliPrintf("rm %s : %s (%d)\n", args->getStr(1), fr == FR_OK ? "OK" : "fail", (int)fr);
    ret = true;
  }

  if (!ret)
  {
    cliPrintf("storage info\n");
    cliPrintf("storage recv len crc32hex : then \"/path\\n\" + raw bytes on this port -> file (tools/sd_put.py)\n");
    cliPrintf("storage rm path           : file or empty dir\n");
    cliPrintf("storage test    (files in %s, removed at the end)\n", STORAGE_TEST_DIR);
    cliPrintf("storage bench   (4 MB file in %s, removed at the end)\n", STORAGE_TEST_DIR);
  }
}
#endif

#endif
