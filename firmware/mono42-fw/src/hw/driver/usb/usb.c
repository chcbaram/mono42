#include "usb.h"


#ifdef _USE_HW_USB
#include "cli.h"
#include "reset.h"
#include "cdc.h"
#include "pico/unique_id.h"


/*
 * USB 장치 — 컴포짓 CDC × 2 (디스크립터는 usb_descriptors.c)
 *
 * ★ RTOS 가 없어서 tud_task() 를 cliLoopIdle() 이 부른다. 그런데 cdcWrite() 는 FIFO 가
 *   꽉 차면 delay(1) 로 기다리고, delay() 는 다시 cliLoopIdle() → usbUpdate() 를 부른다.
 *   tud_task() 안의 콜백에서 그 길을 타면 tud_task() 가 겹쳐 돈다 (TinyUSB 는 재진입 불가).
 *   → usbUpdate() 는 이미 돌고 있으면 그냥 돌아온다.
 *
 * ★ 1200 bps 터치도 같은 이유로 콜백 안에서 바로 리셋하지 않는다. 표시만 하고,
 *   tud_task() 가 끝난 뒤 (제어 전송 응답이 나간 뒤) 여기서 BOOTSEL 로 간다.
 */

#if CLI_USE(HW_USB)
static void cliCmd(cli_args_t *args);
#endif

static bool          is_init       = false;
static volatile bool is_in_task    = false;
static volatile bool req_uf2       = false;
static uint32_t      req_uf2_time  = 0;




bool usbInit(void)
{
  tud_init(BOARD_TUD_RHPORT);
  is_init = true;

#if CLI_USE(HW_USB)
  cliAdd("usb", cliCmd);
#endif
  return true;
}

void usbUpdate(void)
{
  if (is_init != true) return;
  if (is_in_task) return;      // 재진입 막기 (위 ★)

  is_in_task = true;
  tud_task();
  is_in_task = false;

  // 1200 bps 터치 → 응답이 나갈 시간을 조금 두고 BOOTSEL
  if (req_uf2 && millis() - req_uf2_time >= 20)
  {
#ifdef _USE_HW_RESET
    resetToUf2();
#endif
  }
}

bool usbIsConnect(void)
{
  return tud_mounted() && !tud_suspended();
}

void usbRequestUf2(void)
{
  req_uf2_time = millis();
  req_uf2      = true;
}

size_t usbGetSerial(uint16_t desc_str1[], size_t max_chars)
{
  char   str[2 * PICO_UNIQUE_BOARD_ID_SIZE_BYTES + 1];
  size_t len;

  pico_get_unique_board_id_string(str, sizeof(str));
  len = strlen(str);
  if (len > max_chars) len = max_chars;
  for (size_t i = 0; i < len; i++)
  {
    desc_str1[i] = str[i];
  }
  return len;
}


#if CLI_USE(HW_USB)
void cliCmd(cli_args_t *args)
{
  bool ret = false;


  if (args->argc == 1 && args->isStr(0, "info"))
  {
    char serial[2 * PICO_UNIQUE_BOARD_ID_SIZE_BYTES + 1];

    pico_get_unique_board_id_string(serial, sizeof(serial));
    cliPrintf("VID:PID    : %04X:%04X\n", USB_VID, USB_PID);
    cliPrintf("serial     : %s\n", serial);
    cliPrintf("mounted    : %d\n", tud_mounted());
    cliPrintf("suspended  : %d\n", tud_suspended());
    for (int i = 0; i < CFG_TUD_CDC; i++)
    {
      cliPrintf("cdc %d      : %s, %d bps\n", i,
                tud_cdc_n_connected(i) ? "open " : "close", (int)cdcGetBaud(i));
    }
    ret = true;
  }

  if (ret == false)
  {
    cliPrintf("usb info\n");
  }
}
#endif

#endif
