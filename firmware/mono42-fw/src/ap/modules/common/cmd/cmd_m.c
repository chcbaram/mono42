#include "module.h"


#ifdef _USE_HW_CMD
#include "common/cmd/driver/drv_uart.h"
#include "common/cmd/process/cmd_boot.h"
#include "common/cmd/process/cmd_dev.h"
#include "common/cmd/process/cmd_file.h"
#include "common/cmd/process/cmd_game.h"
#include "common/cmd/process/cmd_rf.h"


#define CMD_RX_PER_LOOP_MAX 32

/*
 * cmd — CDC 1 으로 온 cmd 패킷을 받아 처리하는 스레드 (앱, 43)
 *
 * xiao 앱 cmd_m.c 를 가져왔다. 0x01xx 장치 공통 명령 · 이벤트는 process/cmd_dev.c (60), 나머지는 cmd_boot.
 * CDC 1 은 log 모듈의 LOG 패킷과 같이 쓴다. 받기는 여기서만, 보내기는 uartLock() 으로 나눈다.
 * 명령 처리는 process/cmd_boot.c 가 한다. usb(cdcInit) · log(logOpen) 뒤에 연다.
 * 부트로더의 cmd 모듈과 같고, update 대신 스레드로 돈다.
 */


static bool cmdModuleInit(void);
static void cmdThread(void const *arg);
static void cliCmd(cli_args_t *args);

MODULE_DEF(cmd)
{
  .name     = "cmd",
  .priority = MODULE_PRI_LOWEST,
  .init     = cmdModuleInit,
};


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

  if (threadCreate("cmd", cmdThread, NULL, _HW_DEF_THREAD_CMD_PRI, _HW_DEF_THREAD_CMD_STACK) != true)
    return false;

  cmdDevInit();
  cliAdd("cmd", cliCmd);
  return true;
}

void cmdThread(void const *arg)
{
  (void)arg;

  logPrintf("[OK] Thread Started : CMD\n");

  while (1)
  {
    for (uint32_t i = 0; i < CMD_CH_MAX; i++)
    {
      for (uint32_t n = 0; n < CMD_RX_PER_LOOP_MAX; n++)
      {
        if (cmdReceivePacket(&cmd[i]) != true)
          break;

        rx_cnt++;
        rx_last = cmd[i].packet.cmd;
        if (cmd[i].packet.err_code != OK)
          rx_err_cnt++;

        if (!cmdDevProcess(&cmd[i]) && !cmdFileProcess(&cmd[i]) && !cmdGameProcess(&cmd[i]) && !cmdRfProcess(&cmd[i]))
          cmdBootProcess(&cmd[i]);
      }
      cmdDevUpdate(&cmd[i]);                      // 이벤트 (GAME_START 가 로그보다 먼저, GAME_END 앞에서 로그를 비운다)
      cmdGameUpdate(&cmd[i]);                     // 로그 · 통계 이벤트
      cmdFileUpdate();
      cmdRfUpdate();                              // 모듈 굽기 (한 페이지씩)
    }
    delay(1); // CDC 받기는 폴링 (cmd 응답은 1 ms 늦어도 된다)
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
