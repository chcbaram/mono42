#include "log.h"


#ifdef _USE_HW_LOG
#include "uart.h"
#include "cli.h"
#include "qbuffer.h"
#include "cdc.h"


/*
 * 로그 (61-device-protocol.md 2절)
 *
 *   logPrintf() → ① boot 버퍼 (부팅 중 로그, CLI `log boot`)
 *                 ② list 링 버퍼 (최근 로그, CLI `log list`)
 *                 ③ 보낼 버퍼 (pend) → 로그 스레드를 깨운다 (logWait)
 *                    → logUpdate() 가 CDC 1 이 열려 있으면 LOG 패킷으로 보낸다
 *
 *   CDC 1 이 열리기 전의 로그도 pend 에 남아 있다가 열리면 나간다 (넘치면 오래된 것을 버리고 센다).
 *   CDC 0(CLI)에는 로그를 내보내지 않는다.
 *
 *   LOG 패킷: 02 FD | TYPE 0x03 | CMD 0x0000 | ERR 0x0000 | LEN u16 | 글자 | CHECKSUM
 */

#ifdef _USE_HW_RTOS
#define lock()      xSemaphoreTake(mutex_lock, portMAX_DELAY);
#define unLock()    xSemaphoreGive(mutex_lock);
#else
#define lock()                                   // 부트로더: 한 루프라 잠금이 필요 없다
#define unLock()
#endif

#define LOG_PKT_TYPE        0x03
#define LOG_PKT_DATA_MAX    256


typedef struct
{
  uint16_t line_index;
  uint16_t buf_length;
  uint16_t buf_length_max;
  uint16_t buf_index;
  uint8_t *buf;
} log_buf_t;


static log_buf_t log_buf_boot;
static log_buf_t log_buf_list;

static uint8_t buf_boot[LOG_BOOT_BUF_MAX];
static uint8_t buf_list[LOG_LIST_BUF_MAX];
static uint8_t buf_pend[LOG_PEND_BUF_MAX];
static qbuffer_t pend_q;
static uint32_t  pend_drop = 0;
static uint32_t  pkt_cnt   = 0;

static bool is_init     = false;
static bool is_boot_log = true;
static bool is_enable   = true;
static bool is_open     = false;

static uint8_t  log_ch   = LOG_CH;
static uint32_t log_baud = 115200;

static char print_buf[256];
static uint8_t pkt_buf[9 + LOG_PKT_DATA_MAX + 1];

#ifdef _USE_HW_RTOS
static SemaphoreHandle_t mutex_lock;
static SemaphoreHandle_t sem_wake;     // logPrintf → 로그 스레드 깨우기
#endif


#if CLI_USE(HW_LOG)
static void cliCmd(cli_args_t *args);
#endif
static bool logBufPrintf(log_buf_t *p_log, char *p_data, uint32_t length);
static void logPendWrite(uint8_t *p_data, uint32_t length);
static uint32_t logPacketMake(uint8_t *p_pkt, uint8_t *p_data, uint16_t length);




bool logInit(void)
{
#ifdef _USE_HW_RTOS
  mutex_lock = xSemaphoreCreateMutex();
  sem_wake   = xSemaphoreCreateBinary();
#endif

  log_buf_boot.line_index     = 0;
  log_buf_boot.buf_length     = 0;
  log_buf_boot.buf_length_max = LOG_BOOT_BUF_MAX;
  log_buf_boot.buf_index      = 0;
  log_buf_boot.buf            = buf_boot;

  log_buf_list.line_index     = 0;
  log_buf_list.buf_length     = 0;
  log_buf_list.buf_length_max = LOG_LIST_BUF_MAX;
  log_buf_list.buf_index      = 0;
  log_buf_list.buf            = buf_list;

  qbufferCreate(&pend_q, buf_pend, LOG_PEND_BUF_MAX);

  is_init = true;

#if CLI_USE(HW_LOG)
  cliAdd("log", cliCmd);
#endif
  return true;
}

void logEnable(void)
{
  is_enable = true;
}

void logDisable(void)
{
  is_enable = false;
}

void logBoot(uint8_t enable)
{
  is_boot_log = enable;
}

bool logOpen(uint8_t ch, uint32_t baud)
{
  log_ch   = ch;
  log_baud = baud;
  is_open  = uartOpen(ch, baud);

  return is_open;
}

bool logIsOpen(void)
{
  return is_open;
}

void logPrintf(const char *fmt, ...)
{
  va_list args;
  int len;

  if (is_init != true) return;

  lock();

  va_start(args, fmt);
  len = vsnprintf(print_buf, sizeof(print_buf), fmt, args);
  va_end(args);

  if (len > (int)sizeof(print_buf) - 1) len = sizeof(print_buf) - 1;
  if (len > 0)
  {
    if (is_boot_log)
    {
      logBufPrintf(&log_buf_boot, print_buf, len);
    }
    logBufPrintf(&log_buf_list, print_buf, len);

    if (is_enable)
    {
      logPendWrite((uint8_t *)print_buf, len);
    }
  }

  unLock();

#ifdef _USE_HW_RTOS
  if (len > 0 && is_enable)
  {
    xSemaphoreGive(sem_wake);
  }
#endif
}

bool logWait(uint32_t timeout_ms)
{
  if (is_init != true) return false;
#ifdef _USE_HW_RTOS
  return xSemaphoreTake(sem_wake, pdMS_TO_TICKS(timeout_ms)) == pdTRUE;
#else
  (void)timeout_ms;
  return true;
#endif
}

bool logUpdate(void)
{
  uint8_t  data[LOG_PKT_DATA_MAX];
  uint32_t length;


  if (is_init != true) return false;
  if (is_open != true) return false;
  // CDC 1 로 받는 것은 cmd 모듈이 읽는다 (43). 여기서 비우지 않는다

  while (1)
  {
    if (cdcIsConnect(HW_CDC_CH_DATA) != true) break;   // 닫혀 있으면 pend 에 그대로 둔다

    lock();
    length = qbufferAvailable(&pend_q);
    if (length > sizeof(data)) length = sizeof(data);
    if (length > 0)
    {
      qbufferRead(&pend_q, data, length);
    }
    unLock();

    if (length == 0) break;

    uint32_t pkt_len = logPacketMake(pkt_buf, data, length);
    uartLock(log_ch);                // 같은 채널의 cmd 응답과 섞이지 않게 (43)
    uartWrite(log_ch, pkt_buf, pkt_len);
    uartUnLock(log_ch);
    pkt_cnt++;
  }

  return true;
}

bool logBufPrintf(log_buf_t *p_log, char *p_data, uint32_t length)
{
  uint32_t buf_last;
  uint8_t *p_buf;
  int buf_len;


  buf_last = p_log->buf_index + length + 8;
  if (buf_last > p_log->buf_length_max)
  {
    p_log->buf_index = 0;
    buf_last = p_log->buf_index + length + 8;

    if (buf_last > p_log->buf_length_max)
    {
      return false;
    }
  }

  p_buf = &p_log->buf[p_log->buf_index];

  buf_len = snprintf((char *)p_buf, length + 8, "%04X\t%s", p_log->line_index, p_data);
  p_log->line_index++;
  p_log->buf_index += buf_len;

  if (buf_len + p_log->buf_length <= p_log->buf_length_max)
  {
    p_log->buf_length += buf_len;
  }

  return true;
}

// pend 에 넣는다. 자리가 없으면 오래된 것부터 버린다
void logPendWrite(uint8_t *p_data, uint32_t length)
{
  uint32_t space = (pend_q.len - 1) - qbufferAvailable(&pend_q);

  if (length > pend_q.len - 1)
  {
    pend_drop += length - (pend_q.len - 1);
    p_data += length - (pend_q.len - 1);
    length  = pend_q.len - 1;
  }
  if (length > space)
  {
    uint8_t  dummy[32];
    uint32_t drop = length - space;

    pend_drop += drop;
    while (drop > 0)
    {
      uint32_t n = drop > sizeof(dummy) ? sizeof(dummy) : drop;
      qbufferRead(&pend_q, dummy, n);
      drop -= n;
    }
  }
  qbufferWrite(&pend_q, p_data, length);
}

uint32_t logPacketMake(uint8_t *p_pkt, uint8_t *p_data, uint16_t length)
{
  uint32_t idx = 0;
  uint8_t  sum = 0;

  p_pkt[idx++] = 0x02;
  p_pkt[idx++] = 0xFD;
  p_pkt[idx++] = LOG_PKT_TYPE;
  p_pkt[idx++] = 0x00;            // CMD
  p_pkt[idx++] = 0x00;
  p_pkt[idx++] = 0x00;            // ERR
  p_pkt[idx++] = 0x00;
  p_pkt[idx++] = (uint8_t)(length >> 0);
  p_pkt[idx++] = (uint8_t)(length >> 8);
  memcpy(&p_pkt[idx], p_data, length);
  idx += length;

  for (uint32_t i = 0; i < idx; i++)
  {
    sum += p_pkt[i];
  }
  p_pkt[idx++] = (uint8_t)(~sum + 1);   // 2 의 보수

  return idx;
}


#if CLI_USE(HW_LOG)
static void logPrintBuf(log_buf_t *p_log)
{
  uint32_t index = 0;

  while (cliKeepLoop())
  {
    uint32_t buf_len;

    buf_len = p_log->buf_length - index;
    if (buf_len == 0)
    {
      break;
    }
    if (buf_len > 64)
    {
      buf_len = 64;
    }

    lock();
    cliWrite((uint8_t *)&p_log->buf[index], buf_len);
    index += buf_len;
    unLock();
  }
}

void cliCmd(cli_args_t *args)
{
  bool ret = false;


  if (args->argc == 1 && args->isStr(0, "info"))
  {
    cliPrintf("boot.line_index %d\n", log_buf_boot.line_index);
    cliPrintf("boot.buf_length %d\n", log_buf_boot.buf_length);
    cliPrintf("list.line_index %d\n", log_buf_list.line_index);
    cliPrintf("list.buf_length %d\n", log_buf_list.buf_length);
    cliPrintf("pend.available  %d / %d\n", (int)qbufferAvailable(&pend_q), LOG_PEND_BUF_MAX);
    cliPrintf("pend.drop       %d\n", (int)pend_drop);
    cliPrintf("pkt.sent        %d  (CDC %d)\n", (int)pkt_cnt, HW_CDC_CH_DATA);
    ret = true;
  }

  if (args->argc == 1 && args->isStr(0, "boot"))
  {
    logPrintBuf(&log_buf_boot);
    ret = true;
  }

  if (args->argc == 1 && args->isStr(0, "list"))
  {
    logPrintBuf(&log_buf_list);
    ret = true;
  }

  if (ret == false)
  {
    cliPrintf("log info\n");
    cliPrintf("log boot\n");
    cliPrintf("log list\n");
  }
}
#endif

#endif
