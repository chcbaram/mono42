#include "module.h"


#ifdef _USE_HW_CMD
#include "common/cmd/driver/drv_uart.h"
#include "common/cmd/process/cmd_boot.h"
#include "common/cmd/process/cmd_dev.h"
#include "common/cmd/process/cmd_file.h"
#include "common/cmd/process/cmd_game.h"
#include "common/cmd/process/cmd_rf.h"
#include "service/rf/rf_link.h"
#include "boot_cmd.h"
#include "cdc.h"


#define CMD_RX_PER_LOOP_MAX 32
#define CMD_OWNER_MS        3000        // 주인이 이만큼 조용하면 다른 길로 온 PC 를 받는다 (PING 은 1 초마다)

/*
 * cmd — CDC 1 으로 온 cmd 패킷을 받아 처리하는 스레드 (앱, 43)
 *
 * xiao 앱 cmd_m.c 를 가져왔다. 0x01xx 장치 공통 명령 · 이벤트는 process/cmd_dev.c (60), 나머지는 cmd_boot.
 * ★ 길은 둘 (CDC 1 · BLE, 67) 이지만 PC 는 한 번에 하나만 받는다 — 전송 · 이벤트 상태가 한 벌이다.
 *   먼저 온 쪽이 주인이고 다른 쪽에는 ERR_DEV_CH_BUSY. 주인이 3 초 조용하거나 끊기면 풀린다. USB 는 늘 이긴다.
 *   이벤트는 주인에게만 보낸다. BLE 로는 펌웨어 · 공장 설정 · 모듈 굽기를 받지 않는다 (ERR_DEV_USB_ONLY).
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
  CMD_CH_BLE,               // 무선 모듈을 지나온 PC (67)
  CMD_CH_MAX
} cmd_ch_t;

static cmd_t        cmd_cdc;
static cmd_driver_t drv_cdc;
static cmd_t        cmd_ble PSRAM_BSS;      // 2.2 KB — 정적 SRAM 은 Lua 몫을 줄인다
static cmd_driver_t drv_ble PSRAM_BSS;

static cmd_t *const        p_cmds[CMD_CH_MAX]   = {&cmd_cdc, &cmd_ble};
static cmd_driver_t *const p_drvs[CMD_CH_MAX]   = {&drv_cdc, &drv_ble};
static const char *const   ch_names[CMD_CH_MAX] = {"usb", "ble"};

static uint8_t  owner      = CMD_CH_CDC;
static bool     is_owned   = false; // 부팅 뒤 아직 아무도 오지 않았다
static uint32_t owner_ms   = 0;     // 주인의 마지막 명령
static uint32_t busy_cnt   = 0;

static uint32_t rx_cnt     = 0;     // 받은 패킷
static uint32_t rx_err_cnt = 0;     // 체크섬 · 길이 오류
static uint16_t rx_last    = 0xFFFF;




bool cmdModuleInit(void)
{
  drvUartInit(&drv_cdc, HW_CMD_UART_CH, 115200);
  rfLinkDriver(&drv_ble);

  for (uint32_t i = 0; i < CMD_CH_MAX; i++)
  {
    cmdInit(p_cmds[i], p_drvs[i]);
    cmdOpen(p_cmds[i]);
  }

  if (threadCreate("cmd", cmdThread, NULL, _HW_DEF_THREAD_CMD_PRI, _HW_DEF_THREAD_CMD_STACK) != true)
    return false;

  cmdDevInit();
  cliAdd("cmd", cliCmd);
  return true;
}

static bool chIsUp(uint32_t ch)
{
  return ch == CMD_CH_BLE ? rfLinkIsOpen() : cdcIsConnect(HW_CDC_CH_DATA);
}

// ch 로 온 명령을 받을 것인가. 주인이 바뀌면 앞 PC 가 켜 둔 것 (전송 · 입력 · 미러) 을 끈다
static bool ownerCheck(uint32_t ch)
{
  if (ch != owner)
  {
    if (ch == CMD_CH_BLE && is_owned && millis() - owner_ms < CMD_OWNER_MS && chIsUp(owner))
      return false;

    cmdDevSetLink(false);
    cmdDevHostClear();
    cmdGameUpdate(p_cmds[owner]);                 // 끊긴 것으로 보고 정리한다
    cmdFileDrop();
    owner = (uint8_t)ch;
    cmdDevSetLink(chIsUp(owner));
    logPrintf("[  ] cmd : host on %s\n", ch_names[owner]);
  }
  is_owned = true;
  owner_ms = millis();
  return true;
}

static bool bleIsAllowed(uint16_t id)
{
  if (id <= 0x00FF)
    return id == BOOT_CMD_INFO || id == BOOT_CMD_VERSION || id == BOOT_CMD_FW_CRC;
  if (id >= 0x0400 && id <= 0x04FF)
    return id == RF_FW_CMD_INFO || id == RF_FW_CMD_STAT;        // 굽는 동안 그 BLE 가 멈춘다
  return id != DEV_CMD_HW_SET;
}

// cmd.c 는 바이트 사이가 100 ms 비면 받던 패킷을 버린다. 무선 · 플래시 지우기로는 그보다 오래 빌 수 있다 (35 12절)
static bool bleReceive(cmd_t *p_cmd)
{
  static uint32_t last_ms = 0;
  static uint32_t gen     = 0;

  if (gen != rfLinkGen())                         // 새로 붙었다 — 앞 연결에서 받다 만 패킷을 버린다
  {
    gen          = rfLinkGen();
    p_cmd->state = 0;
  }
  if (p_cmd->p_driver->available(p_cmd->p_driver->args) > 0)
  {
    if (millis() - last_ms < RF_RX_GAP_MS)
      p_cmd->pre_time = millis();
    last_ms = millis();
  }
  return cmdReceivePacket(p_cmd);
}

void cmdThread(void const *arg)
{
  (void)arg;

  logPrintf("[OK] Thread Started : CMD\n");

  while (1)
  {
    for (uint32_t i = 0; i < CMD_CH_MAX; i++)
    {
      cmd_t *p_cmd = p_cmds[i];

      for (uint32_t n = 0; n < CMD_RX_PER_LOOP_MAX; n++)
      {
        if ((i == CMD_CH_BLE ? bleReceive(p_cmd) : cmdReceivePacket(p_cmd)) != true)
          break;

        rx_cnt++;
        rx_last = p_cmd->packet.cmd;
        if (p_cmd->packet.err_code != OK)
          rx_err_cnt++;

        if (!ownerCheck(i))
        {
          busy_cnt++;
          cmdSendResp(p_cmd, p_cmd->packet.cmd, ERR_DEV_CH_BUSY, NULL, 0);
          continue;
        }
        if (i == CMD_CH_BLE && !bleIsAllowed(p_cmd->packet.cmd))
        {
          cmdSendResp(p_cmd, p_cmd->packet.cmd, ERR_DEV_USB_ONLY, NULL, 0);
          continue;
        }
        if (!cmdDevProcess(p_cmd) && !cmdFileProcess(p_cmd) && !cmdGameProcess(p_cmd) && !cmdRfProcess(p_cmd))
          cmdBootProcess(p_cmd);
        owner_ms = millis();                      // 오래 걸리는 명령 (PUT_END 의 플래시 확정) 을 조용한 것으로 세지 않게
      }
    }
    cmdDevSetLink(chIsUp(owner));
    cmdDevUpdate(p_cmds[owner]);                  // 이벤트 (GAME_START 가 로그보다 먼저, GAME_END 앞에서 로그를 비운다)
    cmdGameUpdate(p_cmds[owner]);                 // 로그 · 통계 이벤트
    cmdFileUpdate();
    cmdRfUpdate();                                // 모듈 굽기 (한 페이지씩)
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
    cliPrintf("host    : %s, %s, busy replies %d\n", is_owned ? ch_names[owner] : "-", chIsUp(owner) ? "up" : "down", (int)busy_cnt);
    ret = true;
  }

  if (ret == false)
  {
    cliPrintf("cmd info\n");
  }
}

#endif
