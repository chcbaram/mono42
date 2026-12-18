#include "module.h"


#ifdef _USE_HW_CMD
#include "common/cmd/driver/drv_uart.h"
#include "common/cmd/process/cmd_boot.h"


/*
 * cmd — CDC 1 으로 온 cmd 패킷을 받아 처리한다 (부트로더, 43)
 *
 * CDC 1 은 log 모듈의 LOG 패킷과 같이 쓴다. 받기는 여기서만, 보내기는 uartLock() 으로 나눈다.
 * 명령 처리는 process/cmd_boot.c 가 한다 (cmd → boot 한 방향).
 * usb(cdcInit) · log(logOpen) 뒤에 연다.
 */


static bool cmdModuleInit(void);
static void cmdModuleUpdate(void const *arg);
static void cliCmd(cli_args_t *args);

MODULE_DEF(cmd)
{
  .name     = "cmd",
  .priority = MODULE_PRI_LOWEST,
  .init     = cmdModuleInit,
  .update   = cmdModuleUpdate,
};


/*
 * cmd 채널 — 채널마다 cmd_t 와 cmd_driver_t 를 하나씩 둔다 (FRDM 과 같다).
 * 더할 때는 여기에 이름을 넣고 cmdModuleInit 에서 드라이버를 꽂는다. 채널마다 드라이버 종류가 다를 수 있다.
 * 드라이버를 꽂지 않은 채널은 열지 않고 [E_] 로 알린다 (폴트 대신).
 */
typedef enum
{
  CMD_CH_CDC = 0,           // CDC 1 (log 의 LOG 패킷과 같이 쓴다)
  CMD_CH_MAX
} cmd_ch_t;

static cmd_t        cmd[CMD_CH_MAX];
static cmd_driver_t cmd_driver[CMD_CH_MAX];

static uint32_t rx_cnt     = 0;     // 받은 패킷
static uint32_t rx_err_cnt = 0;     // 체크섬 · 길이 오류
static uint16_t rx_last    = 0xFFFF;




bool cmdModuleInit(void)
{
  drvUartInit(&cmd_driver[CMD_CH_CDC], HW_CMD_UART_CH, 115200);

  for (uint32_t i = 0; i < CMD_CH_MAX; i++)
  {
    if (cmd_driver[i].open == NULL)
    {
      logPrintf("[E_] cmdModuleInit()\n");
      logPrintf("     ch %d no driver\n", (int)i);
      continue;
    }
    cmdInit(&cmd[i], &cmd_driver[i]);
    cmdOpen(&cmd[i]);
  }

  cliAdd("cmd", cliCmd);
  return true;
}

void cmdModuleUpdate(void const *arg)
{
  (void)arg;

  for (uint32_t i = 0; i < CMD_CH_MAX; i++)
  {
    if (cmdReceivePacket(&cmd[i]) == true)
    {
      rx_cnt++;
      rx_last = cmd[i].packet.cmd;
      if (cmd[i].packet.err_code != OK)
        rx_err_cnt++;

      cmdBootProcess(&cmd[i]);
    }
  }
}


void cliCmd(cli_args_t *args)
{
  bool ret = false;


  if (args->argc == 1 && args->isStr(0, "info"))
  {
    cliPrintf("ch      : uart %d (CDC 1)\n", HW_CMD_UART_CH);
    cliPrintf("max len : %d\n", CMD_MAX_DATA_LENGTH);
    cliPrintf("rx      : %d (err %d)\n", (int)rx_cnt, (int)rx_err_cnt);
    cliPrintf("last    : 0x%04X\n", rx_last);
    ret = true;
  }

  if (ret == false)
  {
    cliPrintf("cmd info\n");
  }
}

#endif
