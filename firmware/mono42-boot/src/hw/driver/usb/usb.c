#include "usb.h"


#ifdef _USE_HW_USB
#include "cli.h"
#include "reset.h"
#include "cdc.h"
#include "pico/unique_id.h"


/*
 * USB 장치 — 컴포짓 CDC × 2 (디스크립터는 usb_descriptors.c)
 *
 * tud_task() 는 usb 스레드 (ap.c) 만 돈다 (26). TinyUSB 의 OS 는 SDK 기본 OPT_OS_PICO 그대로 두고,
 * 이벤트가 큐에 들어갈 때 TinyUSB 가 부르는 tud_event_hook_cb() 에서 세마포어를 준다.
 * usb 스레드는 usbWaitEvent() 로 잠들어 있다가 깨어 tud_task() 를 돈다.
 *   (pico-sdk 의 stdio_usb 는 같은 일을 낮은 우선순위 소프트웨어 IRQ 로 한다. 여기서는 태스크라
 *    CDC 콜백 안에서 잠금 · delay 를 써도 된다. TinyUSB 의 FreeRTOS 예제 (OPT_OS_FREERTOS) 와 같은 모양)
 *
 * ★ 1200 bps 터치는 콜백 안에서 바로 리셋하지 않는다. 표시만 하고, tud_task() 가 끝난 뒤
 *   (제어 전송 응답이 나간 뒤) 20 ms 지나 여기서 BOOTSEL 로 간다. 그래서 usbWaitEvent() 는
 *   이벤트가 없어도 10 ms 마다 깬다.
 */

#if CLI_USE(HW_USB)
static void cliCmd(cli_args_t *args);
#endif

static bool          is_init       = false;
#ifdef _USE_HW_RTOS
static SemaphoreHandle_t sem_event = NULL;
#endif
static volatile bool req_uf2       = false;
static uint32_t      req_uf2_time  = 0;
static volatile uint32_t wake_event   = 0;   // 이벤트로 깬 횟수 (usb info)
static volatile uint32_t wake_timeout = 0;   // 10 ms 시간 초과로 깬 횟수




bool usbInit(void)
{
#ifdef _USE_HW_RTOS
  sem_event = xSemaphoreCreateBinary();
#endif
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

  tud_task();

  // 1200 bps 터치 → 응답이 나갈 시간을 조금 두고 BOOTSEL
  if (req_uf2 && millis() - req_uf2_time >= 20)
  {
#ifdef _USE_HW_RESET
    resetToUf2();
#endif
  }
}

bool usbWaitEvent(uint32_t timeout_ms)
{
#ifndef _USE_HW_RTOS
  (void)timeout_ms;
  wake_timeout++;
  return false;                                  // 부트로더: 루프가 usbUpdate() 를 계속 부른다
#else
  if (sem_event == NULL)
  {
    delay(timeout_ms);
    return false;
  }
  if (xSemaphoreTake(sem_event, pdMS_TO_TICKS(timeout_ms)) == pdTRUE)
  {
    wake_event++;
    return true;
  }
  wake_timeout++;
  return false;
#endif
}

#ifdef _USE_HW_RTOS

// TinyUSB 가 이벤트를 큐에 넣을 때 부른다 (USB 인터럽트 안이거나 태스크 안)
void tud_event_hook_cb(uint8_t rhport, uint32_t eventid, bool in_isr)
{
  (void)rhport;
  (void)eventid;

  if (sem_event == NULL) return;

  if (in_isr)
  {
    BaseType_t woken = pdFALSE;

    xSemaphoreGiveFromISR(sem_event, &woken);
    portYIELD_FROM_ISR(woken);
  }
  else
  {
    xSemaphoreGive(sem_event);
  }
}

#endif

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

    // 쉬는 동안 usb 스레드가 얼마나 깨는지 — 1 초 동안 센다. 시간 초과 ≈ 100/s 가 정상 (26)
    uint32_t ev = wake_event, to = wake_timeout;
    delay(1000);
    cliPrintf("wake / 1s  : event %lu, timeout %lu\n", wake_event - ev, wake_timeout - to);
    ret = true;
  }

  if (ret == false)
  {
    cliPrintf("usb info\n");
  }
}
#endif

#endif
