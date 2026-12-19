/*
 * flash.c — 내장 QSPI NOR (W25Q128, 16 MB) 접근 (24)
 *
 * qmk-link 의 flash.c 를 가져왔다 (같은 RP2350, 같은 pico_flash).
 *
 * 주소는 전부 **플래시 오프셋**이다 (0 = 플래시 맨 앞). XIP 주소 (0x10000000~) 가 아니다.
 *   SDK 의 flash_range_erase/program 이 오프셋을 받는다. xiao 는 절대 주소였다 — 베껴 올 때 조심.
 *
 * ★ 지우기 · 쓰기 동안 XIP 가 멈춘다. 그 사이 플래시에서 코드를 읽으면 죽는다.
 *   flash_safe_execute() 를 거친다 (CLAUDE.md 규칙). 이 코어의 인터럽트를 막고, FreeRTOS SMP (26) 에서는
 *   SDK 가 다른 코어를 RAM 에 세워 둔다 (PICO_FLASH_SAFE_EXECUTE_USE_FREERTOS_SMP, 따로 init 불필요).
 *   그 시간 동안 USB · 1 ms 틱 · 다른 태스크가 모두 멈춘다 (docs/24-flash.md 에 잰 값).
 *
 * ★ p_data 가 플래시에 있으면 안 된다. 쓰는 동안 원본도 못 읽는다 → flashWrite() 가 막는다.
 *
 * ★ 쓸 수 있는 곳은 flash_tbl 뿐이다. 요청 구간이 표 안에 **완전히** 들어가야 통과한다.
 *   읽기는 어디든 된다 (XIP 로 그냥 읽는다).
 *
 * 캐시 무효화는 따로 하지 않는다. SDK 가 끝에서 BOOTROM 의 flash_flush_cache 를 부른다.
 */

#include "flash.h"


#ifdef _USE_HW_FLASH

#include "cli.h"
#include "swtimer.h"
#include "hardware/sync.h"
#include "hardware/flash.h"
#include "pico/flash.h"
#include "hardware/structs/qmi.h"
#ifdef _USE_HW_RTOS
#include "FreeRTOS.h"
#include "task.h"
#include <stdlib.h>
#endif


#define FLASH_LOCKOUT_TIMEOUT_MS    1000
#define FLASH_HEAP_LOW              (6 * 1024)   // RTOS 힙이 이만큼 아래면 idle 에 양보 (flashExecute)
#define FLASH_YIELD_MAX             20           // 양보 최대 틱

#define FLASH_TBL_MAX               4


typedef struct
{
  uint32_t    addr;
  uint32_t    length;
  const char *p_name;
} flash_tbl_t;

typedef struct
{
  uint32_t       addr;
  uint32_t       length;
  const uint8_t *p_data;
} flash_req_t;


static const flash_tbl_t flash_tbl[FLASH_TBL_MAX] =
{
  { HW_FLASH_USER_BEGIN, HW_FLASH_USER_SIZE, "user" },     // 설정 저장 등 (맨 끝 512 KB - 4 KB)
  { HW_FLASH_GAME_BEGIN, HW_FLASH_GAME_SIZE, "game" },     // 플래시 설치 게임 (64)
  { HW_FLASH_SLOT_BEGIN, HW_FLASH_SLOT_SIZE, "slot" },     // 업데이트 슬롯 (지금은 flash test 섹터만, 66)
  { MONO42_FLASH_FACTORY_OFS, MONO42_FLASH_FACTORY_SIZE, "factory" },   // 공장 설정 (66) — factory.c 만 쓴다
};

extern char __flash_binary_start;
extern char __flash_binary_end;


#if CLI_USE(HW_FLASH)
static void cliCmd(cli_args_t *args);
#endif
static bool flashInRange(uint32_t addr, uint32_t length);
static bool flashProgram(uint32_t addr, const uint8_t *p_data, uint32_t length);
static int  flashExecute(void (*func)(void *), void *param);
static void flashDoErase(void *param);
static void flashDoWrite(void *param);


static bool              is_init  = false;
static volatile uint32_t err_step = 0;        // 1=range 2=erase 3=program
static volatile int32_t  err_stat = 0;        // flash_safe_execute() 의 반환값

static uint8_t           page_buf[HW_FLASH_PAGE_SIZE];   // 부분 페이지 조립용
#if CLI_USE(HW_FLASH)
static swtimer_handle_t  h_gap_timer = -1;               // flash test 의 인터럽트 간격 재기
#endif




bool flashInit(void)
{
  uint32_t image_end = (uint32_t)&__flash_binary_end - XIP_BASE;

  // 펌웨어가 커져 저장 영역에 닿으면 저장 영역을 쓰지 않는다 (자기를 지우게 된다)
  is_init = (image_end <= HW_FLASH_USER_BEGIN);

  logPrintf("[%s] flashInit()\n", is_init ? "OK" : "E_");
  if (is_init != true)
  {
    logPrintf("     image end 0x%06X overlaps user 0x%06X\n", (int)image_end, HW_FLASH_USER_BEGIN);
  }

#if CLI_USE(HW_FLASH)
  h_gap_timer = swtimerGetHandle();     // swtimerInit() 뒤에 불려야 한다 (hw.c)
  cliAdd("flash", cliCmd);
#endif
  return is_init;
}

bool flashInRange(uint32_t addr, uint32_t length)
{
  if (length == 0) return false;
  if (addr >= HW_FLASH_SIZE || length > HW_FLASH_SIZE - addr) return false;   // 넘침 겸 범위

  for (int i=0; i<FLASH_TBL_MAX; i++)
  {
    uint32_t begin = flash_tbl[i].addr;
    uint32_t end   = flash_tbl[i].addr + flash_tbl[i].length;

    if (addr >= begin && (addr + length) <= end)
    {
      return true;
    }
  }

  return false;
}

bool flashRead(uint32_t addr, uint8_t *p_data, uint32_t length)
{
  if (addr >= HW_FLASH_SIZE || length > HW_FLASH_SIZE - addr) return false;

  memcpy(p_data, (const void *)(XIP_BASE + addr), length);
  return true;
}

bool flashErase(uint32_t addr, uint32_t length)
{
  flash_req_t req;
  int         ret;

  if (is_init != true) return false;

  // 지우기는 섹터 (4 KB) 단위다. 경계를 벗어나면 옆을 지운다 — 여기서 막는다.
  if ((addr % HW_FLASH_SECTOR_SIZE) != 0 || (length % HW_FLASH_SECTOR_SIZE) != 0)
  {
    err_step = 1;
    return false;
  }
  if (flashInRange(addr, length) != true)
  {
    err_step = 1;
    return false;
  }

  req.addr   = addr;
  req.length = length;
  req.p_data = NULL;

  ret = flashExecute(flashDoErase, &req);
  if (ret != PICO_OK)
  {
    err_step = 2;
    err_stat = ret;
    return false;
  }
  return true;
}

// 페이지 정렬을 전제로 한 번에 쓴다. 정렬 처리는 flashWrite() 가 한다.
bool flashProgram(uint32_t addr, const uint8_t *p_data, uint32_t length)
{
  flash_req_t req;
  int         ret;

  req.addr   = addr;
  req.length = length;
  req.p_data = p_data;

  ret = flashExecute(flashDoWrite, &req);
  if (ret != PICO_OK)
  {
    err_step = 3;
    err_stat = ret;
    return false;
  }
  return true;
}

bool flashWrite(uint32_t addr, uint8_t *p_data, uint32_t length)
{
  uint32_t index = 0;
  uint32_t offset;
  uint32_t mid_len;

  if (is_init != true) return false;

  if (flashInRange(addr, length) != true)
  {
    err_step = 1;
    return false;
  }

  // 원본이 플래시에 있으면 쓰는 동안 못 읽는다
  if ((uint32_t)p_data >= XIP_BASE && (uint32_t)p_data < (XIP_BASE + HW_FLASH_SIZE))
  {
    err_step = 1;
    return false;
  }

  // 앞쪽 부분 페이지 — 기존 내용을 읽어 덮어쓸 곳만 바꾼다
  offset = addr % HW_FLASH_PAGE_SIZE;
  if (offset != 0)
  {
    uint32_t page_addr = addr - offset;
    uint32_t len       = HW_FLASH_PAGE_SIZE - offset;

    if (len > length) len = length;

    memcpy(page_buf, (const void *)(XIP_BASE + page_addr), HW_FLASH_PAGE_SIZE);
    memcpy(&page_buf[offset], p_data, len);

    if (flashProgram(page_addr, page_buf, HW_FLASH_PAGE_SIZE) != true) return false;
    index += len;
  }

  // 가운데 정렬 구간 — 한 번에 쓴다 (인터럽트 막힘도 한 번)
  mid_len = ((length - index) / HW_FLASH_PAGE_SIZE) * HW_FLASH_PAGE_SIZE;
  if (mid_len > 0)
  {
    if (flashProgram(addr + index, &p_data[index], mid_len) != true) return false;
    index += mid_len;
  }

  // 뒤쪽 부분 페이지
  if (index < length)
  {
    uint32_t page_addr = addr + index;
    uint32_t len       = length - index;

    memcpy(page_buf, (const void *)(XIP_BASE + page_addr), HW_FLASH_PAGE_SIZE);
    memcpy(page_buf, &p_data[index], len);

    if (flashProgram(page_addr, page_buf, HW_FLASH_PAGE_SIZE) != true) return false;
  }

  return true;
}




// ─ 아래 두 함수는 XIP 가 멈춘 상태에서 불린다 ─
//   flash_range_erase / program 은 RAM 에 올라가 있다. 여기서 플래시에 있는 함수
//   (logPrintf 등) 를 부르면 그 순간 죽는다.
//
//
// ★ SDK 의 지우기 · 쓰기는 끝에서 boot2 를 다시 돌려 XIP 를 켠다. 그때 QMI 타이밍 (분주 · RXDELAY)
//   이 부팅 값으로 돌아간다 → 오버클럭 (25) 에서 바꾼 값이 사라진다. 그래서 RAM 안에서 앞의 값을
//   저장했다가 되돌린다 (docs/25-clock.md).
//
static void __no_inline_not_in_flash_func(flashDoErase)(void *param)
{
  const flash_req_t *p_req  = (const flash_req_t *)param;
  uint32_t           timing = qmi_hw->m[0].timing;

  flash_range_erase(p_req->addr, p_req->length);
  qmi_hw->m[0].timing = timing;
}

static void __no_inline_not_in_flash_func(flashDoWrite)(void *param)
{
  const flash_req_t *p_req  = (const flash_req_t *)param;
  uint32_t           timing = qmi_hw->m[0].timing;

  flash_range_program(p_req->addr, p_req->p_data, p_req->length);
  qmi_hw->m[0].timing = timing;
}

// ★ SMP 에서 SDK 는 부를 때마다 다른 코어에 "flash lockout" 태스크 (스택 1 KB + TCB) 를 RTOS 힙에서 만들고,
//   그 태스크는 스스로 지워진다 (vTaskDelete(NULL)). 메모리는 idle 태스크가 돌 때에야 돌아온다.
//   쉬지 않고 여러 번 부르면 (플래시 게임 설치: 4 KB 쓰기 수십 ~ 수천 번) 힙 (44 KB, 남는 것 약 8 KB) 이
//   바닥나 MallocFailed 로 리셋된다 (64 에서 겪음). 힙이 낮아지면 1 틱씩 양보해 idle 이 거둬 가게 한다.
static int flashExecute(void (*func)(void *), void *param)
{
  int ret = flash_safe_execute(func, param, FLASH_LOCKOUT_TIMEOUT_MS);

#ifdef _USE_HW_RTOS
  if (xTaskGetSchedulerState() == taskSCHEDULER_RUNNING)
  {
    for (int i = 0; i < FLASH_YIELD_MAX && xPortGetFreeHeapSize() < FLASH_HEAP_LOW; i++)
      vTaskDelay(1);
  }
#endif
  return ret;
}




#if CLI_USE(HW_FLASH)

// JEDEC ID (0x9F) — 실제로 어떤 칩이 붙었는지. 명령을 보내는 동안도 XIP 가 멈춘다.
static void flashDoReadId(void *param)
{
  uint8_t *p_id     = (uint8_t *)param;
  uint8_t  txbuf[4] = {0x9F, 0, 0, 0};
  uint8_t  rxbuf[4] = {0, };

  flash_do_cmd(txbuf, rxbuf, 4);

  p_id[0] = rxbuf[1];   // 제조사
  p_id[1] = rxbuf[2];   // 메모리 종류
  p_id[2] = rxbuf[3];   // 용량
}

// 1 ms 틱 사이 가장 긴 간격 — 인터럽트가 막힌 시간을 직접 본다 (xiao 25 방식)
static volatile uint32_t gap_pre_us;
static volatile uint32_t gap_max_us;

static void flashGapTick(void *arg)
{
  uint32_t now = micros();
  uint32_t gap = now - gap_pre_us;

  (void)arg;
  if (gap > gap_max_us) gap_max_us = gap;
  gap_pre_us = now;
}

static uint32_t flashGapMeasure(bool start)
{
  uint32_t irq = save_and_disable_interrupts();
  uint32_t ret = gap_max_us;

  if (start)
  {
    gap_pre_us = micros();
    gap_max_us = 0;
  }
  restore_interrupts(irq);
  return ret;
}

void cliCmd(cli_args_t *args)
{
  bool ret = false;


  if (args->argc == 1 && args->isStr(0, "info"))
  {
    uint8_t id[3] = {0, };
    int     rc;

    rc = flashExecute(flashDoReadId, id);

    cliPrintf("is_init    : %d\n", is_init);
    cliPrintf("jedec id   : %02X %02X %02X (rc %d)\n", id[0], id[1], id[2], rc);
    cliPrintf("flash size : %d KB\n", HW_FLASH_SIZE/1024);
    cliPrintf("sector     : %d B, page %d B\n", HW_FLASH_SECTOR_SIZE, HW_FLASH_PAGE_SIZE);
    cliPrintf("image      : 0x%06X ~ 0x%06X  %d KB\n",
              (int)((uint32_t)&__flash_binary_start - XIP_BASE),
              (int)((uint32_t)&__flash_binary_end - XIP_BASE),
              (int)(((uint32_t)&__flash_binary_end - (uint32_t)&__flash_binary_start)/1024));
    cliPrintf("writable\n");
    for (int i=0; i<FLASH_TBL_MAX; i++)
    {
      cliPrintf("  %-6s   : 0x%06X ~ 0x%06X  %d KB\n",
                flash_tbl[i].p_name,
                (int)flash_tbl[i].addr,
                (int)(flash_tbl[i].addr + flash_tbl[i].length),
                (int)(flash_tbl[i].length/1024));
    }
    cliPrintf("err step   : %d, stat %d\n", (int)err_step, (int)err_stat);
    ret = true;
  }

  if (args->argc == 3 && args->isStr(0, "allow"))
  {
    uint32_t addr   = (uint32_t)args->getData(1);
    uint32_t length = (uint32_t)args->getData(2);

    cliPrintf("0x%06X %d : %s\n", (int)addr, (int)length, flashInRange(addr, length) ? "ALLOW" : "REFUSE");
    ret = true;
  }

  if (args->argc == 3 && args->isStr(0, "read"))
  {
    uint32_t addr   = (uint32_t)args->getData(1);
    uint32_t length = (uint32_t)args->getData(2);
    uint8_t  buf[16];

    for (uint32_t i=0; i<length; i+=16)
    {
      uint32_t len = (length - i) > 16 ? 16 : (length - i);

      if (flashRead(addr + i, buf, len) != true)
      {
        cliPrintf("flashRead() fail\n");
        break;
      }
      cliPrintf("0x%06X : ", (int)(addr + i));
      for (uint32_t j=0; j<len; j++) cliPrintf("%02X ", buf[j]);
      cliPrintf("\n");
    }
    ret = true;
  }

  if (args->argc == 3 && args->isStr(0, "erase"))
  {
    uint32_t addr   = (uint32_t)args->getData(1);
    uint32_t length = (uint32_t)args->getData(2);
    uint32_t exe_time;
    bool     is_ok;

    exe_time = micros();
    is_ok    = flashErase(addr, length);
    exe_time = micros() - exe_time;

    cliPrintf("erase 0x%06X %d : %s, %d us\n", (int)addr, (int)length, is_ok ? "OK" : "FAIL", (int)exe_time);
    ret = true;
  }

  if (args->argc == 3 && args->isStr(0, "write"))
  {
    uint32_t addr = (uint32_t)args->getData(1);
    uint32_t data = (uint32_t)args->getData(2);
    bool     is_ok;

    is_ok = flashWrite(addr, (uint8_t *)&data, 4);
    cliPrintf("write 0x%06X 0x%08X : %s\n", (int)addr, (int)data, is_ok ? "OK" : "FAIL");
    ret = true;
  }

  // 시험 섹터 (HW_FLASH_TEST_ADDR, 업데이트 슬롯 맨 끝 4 KB — 66) 를 지우고 쓰고 검증 · 다시 지운다.
  // 인터럽트가 막힌 시간은 1 ms 틱 사이 가장 긴 간격으로 본다.
  if (args->argc == 1 && args->isStr(0, "test"))
  {
    uint8_t         *buf;                      // 잴 때만 SRAM 에 (55) — 플래시를 쓰는 동안 XIP (PSRAM 포함) 가 멈추므로 PSRAM 은 안 된다
    uint32_t         addr = HW_FLASH_TEST_ADDR;
    uint32_t         t_erase, t_write, t_erase2;
    uint32_t         g_erase, g_write, g_erase2;
    bool             ok_erase, ok_write, ok_verify = true, ok_blank = true;

    if (h_gap_timer < 0)
    {
      cliPrintf("no swtimer handle\n");
      return;
    }
    if ((buf = malloc(HW_FLASH_SECTOR_SIZE)) == NULL)
    {
      cliPrintf("no sram\n");
      return;
    }
    for (int i=0; i<HW_FLASH_SECTOR_SIZE; i++) buf[i] = (uint8_t)(i ^ (i >> 8));
    swtimerSet(h_gap_timer, 1, LOOP_TIME, flashGapTick, NULL);
    swtimerStart(h_gap_timer);

    cliPrintf("addr 0x%06X (test sector)\n", (int)addr);

    flashGapMeasure(true);
    t_erase  = micros();
    ok_erase = flashErase(addr, HW_FLASH_SECTOR_SIZE);
    t_erase  = micros() - t_erase;
    delay(3);
    g_erase  = flashGapMeasure(true);

    t_write  = micros();
    ok_write = flashWrite(addr, buf, HW_FLASH_SECTOR_SIZE);
    t_write  = micros() - t_write;
    delay(3);
    g_write  = flashGapMeasure(true);

    for (int i=0; i<HW_FLASH_SECTOR_SIZE; i++)
    {
      if (((uint8_t *)(XIP_BASE + addr))[i] != buf[i]) { ok_verify = false; break; }
    }

    t_erase2 = micros();
    flashErase(addr, HW_FLASH_SECTOR_SIZE);
    t_erase2 = micros() - t_erase2;
    delay(3);
    g_erase2 = flashGapMeasure(false);

    for (int i=0; i<HW_FLASH_SECTOR_SIZE; i++)
    {
      if (((uint8_t *)(XIP_BASE + addr))[i] != 0xFF) { ok_blank = false; break; }
    }

    swtimerStop(h_gap_timer);
    free(buf);

    cliPrintf("erase 4KB : %6d us  %s, irq gap max %d us\n", (int)t_erase,  ok_erase ? "OK" : "FAIL", (int)g_erase);
    cliPrintf("write 4KB : %6d us  %s, irq gap max %d us\n", (int)t_write,  ok_write ? "OK" : "FAIL", (int)g_write);
    cliPrintf("verify    : %s\n", ok_verify ? "OK" : "FAIL");
    cliPrintf("erase 4KB : %6d us, irq gap max %d us\n", (int)t_erase2, (int)g_erase2);
    cliPrintf("blank     : %s\n", ok_blank ? "OK" : "FAIL");
    ret = true;
  }

  if (ret == false)
  {
    cliPrintf("flash info\n");
    cliPrintf("flash allow addr length\n");
    cliPrintf("flash read  addr length\n");
    cliPrintf("flash erase addr length\n");
    cliPrintf("flash write addr data32\n");
    cliPrintf("flash test\n");
  }
}
#endif

#endif
