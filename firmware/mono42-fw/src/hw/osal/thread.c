#include "osal/thread.h"



#ifdef _USE_HW_THREAD
#ifdef _USE_HW_CLI
#include "cli.h"
#include "swtimer.h"
#endif


#define lock()      xSemaphoreTake(mutex_lock, portMAX_DELAY);
#define unLock()    xSemaphoreGive(mutex_lock);


typedef struct thread_t_
{
  char           name[32];
  void          (*main)(void const *arg);
  void          *arg;
  bool           is_begin;
  osPriority_t   priority;
  uint32_t       stack_bytes;
  osThreadAttr_t attr;
  osThreadId_t   thread_id;
} thread_t;

typedef struct
{
  int32_t count;
  thread_t thread[THREAD_MAX_CNT];
} thread_info_t;


#if CLI_USE(HW_THREAD)
static void cliCmd(cli_args_t *args);
#endif

static bool is_begin = false;

static SemaphoreHandle_t mutex_lock;
static thread_info_t info;




/*
 * 스레드 등록 · 생성 (NUCLEO-C5A3ZG 와 같다)
 *
 * mono42 (26): xiao 판에서 CPU 사용률 (xiao cpu_utils) 을 빼고 코어 지정 (affinity) 을 보인다.
 *
 * 모듈은 init 에서 threadCreate() 로 등록만 하고, apInit 이 moduleInit() 다음 threadBegin() 으로 한꺼번에 만든다 (stm32h7-gfx 와 같다).
 * CLI 명령 `thread info` · `thread task` 는 22 에서 CLI 가 생기면 붙는다.
 */
bool threadInit(void)
{
  memset(&info, 0, sizeof(thread_info_t));
  mutex_lock = xSemaphoreCreateMutex();
  if (mutex_lock == NULL)
  {
    rtosFatal("threadInit");
  }

  logPrintf("[OK] threadInit()\n");

#if CLI_USE(HW_THREAD)
  cliAdd("thread", cliCmd);
#endif
  return true;
}

bool threadCreate(const char *name, void (*func)(void const *arg), void *arg, osPriority_t priority, uint32_t stack_bytes)
{
  bool ret = false;
  uint32_t index;


  lock();
  if (info.count < THREAD_MAX_CNT)
  {
    index = info.count;

    strncpy(info.thread[index].name, name, sizeof(info.thread[index].name) - 1);
    info.thread[index].main        = func;
    info.thread[index].arg         = arg;
    info.thread[index].priority    = priority;
    info.thread[index].stack_bytes = stack_bytes;

    info.count = index + 1;
    ret = true;
  }
  unLock();

  if (ret == false)
  {
    rtosFatal("threadCreate");
  }
  return ret;
}

bool threadBegin(void)
{
  bool ret = true;


  lock();
  logPrintf("[  ] threadBegin()\n");
  logPrintf("       count : %d\n", (int)info.count);

  for (int i = 0; i < info.count; i++)
  {
    if (info.thread[i].main != NULL && info.thread[i].is_begin == false)
    {
      // CMSIS-RTOS v2 : stack_size 는 바이트 단위
      info.thread[i].attr = (osThreadAttr_t){0, };
      info.thread[i].attr.name       = info.thread[i].name;
      info.thread[i].attr.stack_size = info.thread[i].stack_bytes;
      info.thread[i].attr.priority   = info.thread[i].priority;
      info.thread[i].thread_id = osThreadNew((osThreadFunc_t)info.thread[i].main,
                                             info.thread[i].arg,
                                             &info.thread[i].attr);

      if (info.thread[i].thread_id != NULL)
      {
        info.thread[i].is_begin = true;
        logPrintf("       OK   - %s\n", info.thread[i].name);
      }
      else
      {
        logPrintf("       Fail - %s\n", info.thread[i].name);
        ret = false;
      }
    }
  }

  logPrintf("       Free Heap : %d bytes / %d bytes\n", (int)xPortGetFreeHeapSize(), configTOTAL_HEAP_SIZE);
  unLock();

  is_begin = true;

  if (ret == false)
  {
    rtosFatal("threadBegin");
  }
  return ret;
}


#if CLI_USE(HW_THREAD)
void cliCmd(cli_args_t *args)
{
  bool ret = false;


  if (args->argc == 1 && args->isStr(0, "info"))
  {
    thread_t *p_thread;
    TaskStatus_t task_status;

    cliPrintf("is_begin  : %s\n", is_begin ? "True":"False");
    cliPrintf("count     : %d\n", info.count);
    // 틱이 clk_sys 와 상관없이 1 ms 인지 — 부팅 뒤 경과를 millis() (타이머) 와 맞대 본다 (26)
    cliPrintf("tick      : %lu (%lu Hz), millis %lu, swtimer %lu\n",
              osKernelGetTickCount(), osKernelGetTickFreq(), millis(), swtimerGetCounter());
    p_thread = info.thread;
    for (int i=0; i<info.count; i++)
    {
      vTaskGetInfo((TaskHandle_t)p_thread[i].thread_id, &task_status, pdTRUE, eInvalid);

      cliPrintf("%-16s, stack : %4d free %04d, prio : %d, core mask : 0x%X\n",
                p_thread[i].name,
                p_thread[i].stack_bytes,
                (int)task_status.usStackHighWaterMark * 4,
                p_thread[i].priority,
                (int)vTaskCoreAffinityGet((TaskHandle_t)p_thread[i].thread_id)
                );
    }
    ret = true;
  }

  if (args->argc == 1 && args->isStr(0, "task"))
  {
    const size_t bytes_per_task = 40;
    char *list_buf;

    list_buf = (char *)pvPortMalloc(uxTaskGetNumberOfTasks() * bytes_per_task);

    vTaskList(list_buf);
    cliPrintf("Task Name\tState\tPrio\tStack\tNum#\n");
    cliWrite((uint8_t *)list_buf, strlen(list_buf));
    vPortFree(list_buf);

    cliPrintf("Free Heap : %d bytes\n", xPortGetFreeHeapSize());
    ret = true;
  }

  if (ret == false)
  {
    cliPrintf("thread info\n");
    cliPrintf("thread task\n");
  }
}
#endif

#endif
