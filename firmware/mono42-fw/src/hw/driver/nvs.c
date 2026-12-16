/*
 * nvs.c — 이름으로 찾는 설정 저장소 (36)
 *
 * 공용 nvs.h (nu54v-dk 판) 그대로. 이름 하나가 littlefs (fs.c) 의 파일 하나다.
 *
 *   파일 = 머리 8 B (길이 + CRC32) + 값
 *
 * 머리를 두는 이유
 *   - fs.h 에는 파일을 자르는 함수가 없다. 전보다 짧은 값을 쓰면 뒤에 옛 값이 남으므로 길이를 적는다.
 *   - 값이 상했으면 쓰지 않는다 (littlefs 는 파일 내용의 CRC 를 갖지 않는다).
 *
 * nvsGet() 은 저장된 길이가 length 와 같을 때만 성공한다. 설정 구조체의 크기를 바꾸면 false 가 되어
 * 부른 쪽이 기본값으로 시작한다.
 *
 * ★ nvsSet() 은 길면 인터럽트를 50 ms 넘게 막는다 (24). 설정 화면 · 종료 때만 부른다.
 *   값이 그대로면 플래시에 쓰지 않는다.
 */
#include "nvs.h"


#ifdef _USE_HW_NVS
#include "cli.h"
#include "fs.h"


#define NVS_NAME_MAX    32
#define NVS_DATA_MAX    1024


typedef struct
{
  uint32_t length;
  uint32_t crc;
} nvs_head_t;


#if CLI_USE(HW_NVS)
static void cliNvs(cli_args_t *args);
#endif

static bool        is_init = false;
static osMutexId_t h_mutex = NULL;
static fs_t        file;                              // h_mutex 가 지킨다
static uint32_t    data_buf[NVS_DATA_MAX / 4];




bool nvsInit(void)
{
  const osMutexAttr_t attr = {.name = "nvs", .attr_bits = osMutexPrioInherit};

  h_mutex = osMutexNew(&attr);
  is_init = h_mutex != NULL && fsIsInit();

  logPrintf("[%s] nvsInit()\n", is_init ? "OK" : "E_");

#if CLI_USE(HW_NVS)
  cliAdd("nvs", cliNvs);
#endif
  return is_init;
}

bool nvsIsInit(void)
{
  return is_init;
}

static bool nvsIsValid(const char *p_name)
{
  return is_init && p_name != NULL && p_name[0] != 0 && p_name[0] != '.' && strlen(p_name) <= NVS_NAME_MAX && strchr(p_name, '/') == NULL;
}

// data_buf 로 읽는다. 없거나 상했으면 false
static bool nvsRead(const char *p_name, uint32_t *p_length)
{
  nvs_head_t head = {0, };
  bool       ret  = false;

  *p_length = 0;
  if (!fsIsExist(p_name) || !fsFileOpen(&file, p_name))       // fsFileOpen() 은 없으면 만든다
    return false;

  if (fsFileRead(&file, (uint8_t *)&head, sizeof(head)) == sizeof(head) && head.length <= NVS_DATA_MAX)
  {
    ret = fsFileRead(&file, (uint8_t *)data_buf, head.length) == (int32_t)head.length &&
          lfs_crc(0xFFFFFFFF, data_buf, head.length) == head.crc;
  }
  fsFileClose(&file);
  if (ret)
    *p_length = head.length;
  return ret;
}

// 처음 저장하다 전원이 끊기면 빈 파일이 남을 수 있다 → 파일이 있는지가 아니라 값이 온전한지 본다
bool nvsIsExist(const char *p_name)
{
  bool     ret;
  uint32_t len;

  if (!nvsIsValid(p_name))
    return false;

  osMutexAcquire(h_mutex, osWaitForever);
  ret = nvsRead(p_name, &len);
  osMutexRelease(h_mutex);
  return ret;
}

bool nvsSet(const char *p_name, void *p_data, uint32_t length)
{
  bool       ret = false;
  uint32_t   old_len;
  nvs_head_t head;

  if (!nvsIsValid(p_name) || p_data == NULL || length == 0 || length > NVS_DATA_MAX)
    return false;

  osMutexAcquire(h_mutex, osWaitForever);
  if (nvsRead(p_name, &old_len) && old_len == length && memcmp(data_buf, p_data, length) == 0)
  {
    ret = true;
  }
  else if (fsFileOpen(&file, p_name))
  {
    head.length = length;
    head.crc    = lfs_crc(0xFFFFFFFF, p_data, length);

    ret = fsFileWrite(&file, (uint8_t *)&head, sizeof(head)) == sizeof(head) &&
          fsFileWrite(&file, p_data, length) == (int32_t)length;
    ret = fsFileClose(&file) && ret;                  // 여기서 한꺼번에 바뀐다
  }
  osMutexRelease(h_mutex);
  return ret;
}

bool nvsGet(const char *p_name, void *p_data, uint32_t length)
{
  bool     ret;
  uint32_t len;

  if (!nvsIsValid(p_name) || p_data == NULL)
    return false;

  osMutexAcquire(h_mutex, osWaitForever);
  ret = nvsRead(p_name, &len) && len == length;
  if (ret)
    memcpy(p_data, data_buf, length);
  osMutexRelease(h_mutex);
  return ret;
}

bool nvsDel(const char *p_name)
{
  bool ret;

  if (!nvsIsValid(p_name))
    return false;

  osMutexAcquire(h_mutex, osWaitForever);
  ret = fsFileDel(p_name);
  osMutexRelease(h_mutex);
  return ret;
}




#if CLI_USE(HW_NVS)
static void nvsTestPrint(const char *p_name, bool is_ok)
{
  cliPrintf("%-22s : %s\n", p_name, is_ok ? "OK" : "FAIL");
}

static void nvsTest(void)
{
  const char *p_name   = "_test";
  uint8_t     buf[64]  = {0, };
  uint32_t    max_us   = 0;
  uint32_t    sum_us   = 0;
  uint32_t    same_us;
  bool        is_ok    = true;

  nvsDel(p_name);
  nvsTestPrint("get missing = false", !nvsGet(p_name, buf, 4));
  nvsTestPrint("set / get", nvsSet(p_name, "longvalue", 9) && nvsGet(p_name, buf, 9) && memcmp(buf, "longvalue", 9) == 0);
  nvsTestPrint("shorter value", nvsSet(p_name, "abc", 3) && nvsGet(p_name, buf, 3) && memcmp(buf, "abc", 3) == 0);
  nvsTestPrint("other length = false", !nvsGet(p_name, buf, 9));

  for (uint32_t i = 0; i < 50; i++)
  {
    uint32_t pre_us = micros();
    uint32_t value  = 0;
    uint32_t exe_us;

    is_ok  = nvsSet(p_name, &i, sizeof(i)) && is_ok;
    exe_us = micros() - pre_us;
    is_ok  = nvsGet(p_name, &value, sizeof(value)) && value == i && is_ok;

    sum_us += exe_us;
    if (exe_us > max_us) max_us = exe_us;
  }
  nvsTestPrint("set x 50", is_ok);

  uint32_t value  = 49;
  uint32_t pre_us = micros();
  nvsSet(p_name, &value, sizeof(value));
  same_us = micros() - pre_us;

  nvsTestPrint("del", nvsDel(p_name) && !nvsIsExist(p_name));
  cliPrintf("set time : avg %d us, max %d us, same value %d us\n", (int)(sum_us / 50), (int)max_us, (int)same_us);
}

void cliNvs(cli_args_t *args)
{
  bool ret = false;

  if (args->argc == 1 && args->isStr(0, "info"))
  {
    cliPrintf("init : %d\n", is_init);
    cliPrintf("name : %d max, data %d B max\n", NVS_NAME_MAX, NVS_DATA_MAX);
    cliPrintf("free : %d KB (list: fs list)\n", (int)(fsGetFree() / 1024));
    ret = true;
  }

  if (args->argc == 3 && args->isStr(0, "set"))
  {
    char *p_str = args->getStr(2);

    cliPrintf("set %s : %s\n", args->getStr(1), nvsSet(args->getStr(1), p_str, strlen(p_str)) ? "OK" : "FAIL");
    ret = true;
  }

  if (args->argc == 2 && args->isStr(0, "get"))
  {
    static uint8_t p_buf[NVS_DATA_MAX];
    const char    *p_name = args->getStr(1);
    uint32_t       len    = 0;
    bool           is_ok;

    if (nvsIsValid(p_name))
    {
      // 출력은 잠금을 푼 뒤에 — USB 가 막히면 다른 스레드까지 멈춘다
      osMutexAcquire(h_mutex, osWaitForever);
      is_ok = nvsRead(p_name, &len);
      if (is_ok)
        memcpy(p_buf, data_buf, len);
      osMutexRelease(h_mutex);

      if (is_ok)
      {
        cliPrintf("%s : %d B\n", p_name, (int)len);
        for (uint32_t i = 0; i < len; i++)
          cliPrintf("%02X%s", p_buf[i], (i % 16 == 15 || i + 1 == len) ? "\n" : " ");
        for (uint32_t i = 0; i < len; i++)
          cliPrintf("%c", p_buf[i] >= 0x20 && p_buf[i] < 0x7F ? p_buf[i] : '.');
        cliPrintf("\n");
      }
      else
      {
        cliPrintf("%s : none\n", p_name);
      }
    }
    ret = true;
  }

  if (args->argc == 2 && args->isStr(0, "del"))
  {
    cliPrintf("del %s : %s\n", args->getStr(1), nvsDel(args->getStr(1)) ? "OK" : "FAIL");
    ret = true;
  }

  if (args->argc == 1 && args->isStr(0, "test"))
  {
    nvsTest();
    ret = true;
  }

  if (!ret)
  {
    cliPrintf("nvs info\n");
    cliPrintf("nvs set name str\n");
    cliPrintf("nvs get name\n");
    cliPrintf("nvs del name\n");
    cliPrintf("nvs test        (writes '_test', removed at the end)\n");
  }
}
#endif

#endif
