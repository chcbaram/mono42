#include "button.h"


#ifdef _USE_HW_BUTTON
#include "cli.h"
#include "swtimer.h"
#include "hardware/gpio.h"
#include "hardware/sync.h"


#define NAME_DEF(x)  x, #x

// 채터링 제거 시간. 이 시간동안 같은 값이 유지되어야 상태를 확정한다.
//
#define BUTTON_DEBOUNCE_TIME      10
#define BUTTON_UPDATE_TIME        1

#define BUTTON_BIT(ch)            (1U<<(ch))


typedef struct
{
  uint                 pin;
  uint8_t              on_state;

  ButtonPinName_t      pin_name;
  const char          *p_name;
} button_pin_t;

// 드라이버가 발행하는 상태.
//   sticky 이벤트 플래그는 두지 않는다. 엣지는 소비자가 카운터 delta 로
//   만들기 때문에, 언제 읽어도 "내가 마지막으로 본 이후" 만 남는다.
//
typedef struct
{
  uint32_t data;                            // 눌림 비트맵
  uint16_t press_cnt[BUTTON_MAX_CH];        // 누적 눌림 횟수
  uint16_t release_cnt[BUTTON_MAX_CH];      // 누적 뗌 횟수
  uint16_t repeat_cnt[BUTTON_MAX_CH];       // 누적 리피트 횟수
  uint32_t press_time[BUTTON_MAX_CH];
  uint32_t release_time[BUTTON_MAX_CH];
} button_pub_t;

// 버튼 스레드만 접근하는 내부 상태
//
typedef struct
{
  bool     pressed;
  uint32_t press_start_time;
  uint32_t release_start_time;

  uint32_t repeat_stage;                    // 0:최초, 1:첫 리피트 후, 2~:반복
  uint32_t repeat_pre_time;
  uint32_t repeat_time_detect;
  uint32_t repeat_time_delay;
  uint32_t repeat_time;

  bool     pin_pre;
  uint32_t debounce_pre_time;
} button_t;


#if CLI_USE(HW_BUTTON)
static void cliCmd(cli_args_t *args);
#endif
static void buttonTick(void *arg);
static void buttonUpdate(void);
static void buttonPublish(void);
static void buttonCopy(button_pub_t *p_dst);
static bool buttonGetPin(uint8_t ch);


// MONO42 : 버튼 8개 (docs/01-board.md).
//   +3V3 → 10 kΩ 외부 풀업 → GPIO, 스위치가 GND 로 당긴다 → 평소 High, 누르면 Low.
//   외부 풀업이 있으므로 내부 풀은 끈다. RC 가 없어 디바운스는 소프트웨어 (10 ms).
//   ★ 순서 = studio 버튼 순서 (up down left right a b start select). 나중에 m42_btn_set(mask) 비트와 같다.
//
static const button_pin_t button_pin[BUTTON_MAX_CH] =
{
  {MONO42_BTN_UP_PIN,    0, NAME_DEF(BTN_UP)    },
  {MONO42_BTN_DOWN_PIN,  0, NAME_DEF(BTN_DOWN)  },
  {MONO42_BTN_LEFT_PIN,  0, NAME_DEF(BTN_LEFT)  },
  {MONO42_BTN_RIGHT_PIN, 0, NAME_DEF(BTN_RIGHT) },
  {MONO42_BTN_A_PIN,     0, NAME_DEF(BTN_A)     },
  {MONO42_BTN_B_PIN,     0, NAME_DEF(BTN_B)     },
  {MONO42_BTN_START_PIN, 0, NAME_DEF(BTN_START) },
  {MONO42_BTN_SEL_PIN,   0, NAME_DEF(BTN_SELECT)},
};

static button_t     button_tbl[BUTTON_MAX_CH];    // 1 ms 틱 (인터럽트) 전용
static button_pub_t button_pub;                   // 1 ms 틱 전용 (발행 원본)
static button_pub_t button_shared;                // 공유본. 임계구간에서만 복사한다.
static spin_lock_t *button_lock;                  // 공유본 보호 (두 코어 · 인터럽트)
static bool is_init = false;




bool buttonInit(void)
{
  bool ret = true;
  swtimer_handle_t h_timer;


  // 비트맵으로 채널을 다루므로 32채널까지만 지원한다.
  //
  assert(BUTTON_MAX_CH <= 32);

  button_lock = spin_lock_init(spin_lock_claim_unused(true));

  for (int i=0; i<BUTTON_MAX_CH; i++)
  {
    gpio_init(button_pin[i].pin);
    gpio_set_dir(button_pin[i].pin, GPIO_IN);
    gpio_disable_pulls(button_pin[i].pin);

    assert(i == (int)button_pin[i].pin_name);
  }

  memset(&button_pub, 0, sizeof(button_pub));

  for (int i=0; i<BUTTON_MAX_CH; i++)
  {
    button_t *p_btn = &button_tbl[i];

    p_btn->pressed            = false;
    p_btn->press_start_time   = millis();
    p_btn->release_start_time = millis();

    p_btn->repeat_stage       = 0;
    p_btn->repeat_pre_time    = millis();
    p_btn->repeat_time_detect = 60;
    p_btn->repeat_time_delay  = 250;
    p_btn->repeat_time        = 200;

    p_btn->pin_pre            = buttonGetPin(i);
    p_btn->debounce_pre_time  = millis();
  }
  buttonPublish();

  // RTOS 가 없으므로 스캔은 swtimer 1 ms 틱 (bsp 의 repeating timer, 인터럽트 문맥) 에서 한다.
  // swtimerInit() 뒤에 불러야 한다 (hw.c).
  h_timer = swtimerGetHandle();
  if (h_timer >= 0)
  {
    swtimerSet(h_timer, BUTTON_UPDATE_TIME, LOOP_TIME, buttonTick, NULL);
    swtimerStart(h_timer);
  }
  else
  {
    ret = false;
  }

  is_init = ret;
  logPrintf("[%s] buttonInit()\n", ret ? "OK":"E_");

#if CLI_USE(HW_BUTTON)
  cliAdd("button", cliCmd);
#endif

  return ret;
}

void buttonTick(void *arg)
{
  (void)arg;

  buttonUpdate();
  buttonPublish();
}

void buttonUpdate(void)
{
  uint32_t cur_time = millis();
  uint32_t repeat_time;


  for (int i=0; i<BUTTON_MAX_CH; i++)
  {
    button_t *p_btn = &button_tbl[i];
    bool pin;

    pin = buttonGetPin(i);

    // 채터링 제거. 같은 값이 BUTTON_DEBOUNCE_TIME 이상 유지되어야 확정한다.
    //
    if (pin != p_btn->pin_pre)
    {
      p_btn->pin_pre = pin;
      p_btn->debounce_pre_time = cur_time;
    }
    if (cur_time - p_btn->debounce_pre_time >= BUTTON_DEBOUNCE_TIME)
    {
      if (pin == true && p_btn->pressed != true)
      {
        p_btn->pressed          = true;
        p_btn->press_start_time = cur_time;
        p_btn->repeat_stage     = 0;
        p_btn->repeat_pre_time  = cur_time;

        button_pub.data |= BUTTON_BIT(i);
        button_pub.press_cnt[i]++;
      }
      if (pin != true && p_btn->pressed == true)
      {
        p_btn->pressed            = false;
        p_btn->release_start_time = cur_time;
        p_btn->repeat_stage       = 0;

        button_pub.data &= ~BUTTON_BIT(i);
        button_pub.release_cnt[i]++;
      }
    }

    if (p_btn->pressed == true)
    {
      button_pub.press_time[i] = cur_time - p_btn->press_start_time;

      // 오토 리피트
      //
      if (p_btn->repeat_stage == 0)
        repeat_time = p_btn->repeat_time_detect;
      else if (p_btn->repeat_stage == 1)
        repeat_time = p_btn->repeat_time_delay;
      else
        repeat_time = p_btn->repeat_time;

      if (repeat_time > 0 && (cur_time - p_btn->repeat_pre_time) >= repeat_time)
      {
        p_btn->repeat_pre_time = cur_time;
        p_btn->repeat_stage++;
        button_pub.repeat_cnt[i]++;
      }
    }
    else
    {
      button_pub.release_time[i] = cur_time - p_btn->release_start_time;
    }
  }
}

// 공유본 갱신/복사.
//   writer 는 1 ms 틱 인터럽트 (코어 0), reader 는 어느 코어의 태스크든 될 수 있다 (26 SMP).
//   인터럽트만 막으면 다른 코어는 막지 못하므로 하드웨어 spin lock 을 쓴다
//   (spin_lock_blocking 은 이 코어의 인터럽트도 같이 막는다). memcpy 구간만 쥔다.
//
void buttonPublish(void)
{
  uint32_t irq = spin_lock_blocking(button_lock);
  memcpy(&button_shared, &button_pub, sizeof(button_pub_t));
  spin_unlock(button_lock, irq);
}

void buttonCopy(button_pub_t *p_dst)
{
  uint32_t irq = spin_lock_blocking(button_lock);
  memcpy(p_dst, &button_shared, sizeof(button_pub_t));
  spin_unlock(button_lock, irq);
}

bool buttonGetPin(uint8_t ch)
{
  bool ret = false;

  if (ch >= BUTTON_MAX_CH)
  {
    return false;
  }

  if (gpio_get(button_pin[ch].pin) == button_pin[ch].on_state)
  {
    ret = true;
  }

  return ret;
}

//-- 단일 값 조회. 정렬된 32bit(16bit) 접근이라 원자적이므로 락이 필요없다.
//
bool buttonGetPressed(uint8_t ch)
{
  if (ch >= BUTTON_MAX_CH)
  {
    return false;
  }

  return (button_shared.data & BUTTON_BIT(ch)) ? true : false;
}

uint32_t buttonGetData(void)
{
  return button_shared.data;
}

uint8_t buttonGetPressedCount(void)
{
  uint32_t data = button_shared.data;
  uint8_t ret = 0;


  for (int i=0; i<BUTTON_MAX_CH; i++)
  {
    if (data & BUTTON_BIT(i))
    {
      ret++;
    }
  }

  return ret;
}

uint32_t buttonGetPressedTime(uint8_t ch)
{
  if (ch >= BUTTON_MAX_CH)
  {
    return 0;
  }

  return button_shared.press_time[ch];
}

uint32_t buttonGetReleasedTime(uint8_t ch)
{
  if (ch >= BUTTON_MAX_CH)
  {
    return 0;
  }

  return button_shared.release_time[ch];
}

uint32_t buttonGetPressCount(uint8_t ch)
{
  if (ch >= BUTTON_MAX_CH)
  {
    return 0;
  }

  return button_shared.press_cnt[ch];
}

uint32_t buttonGetRepeatCount(uint8_t ch)
{
  if (ch >= BUTTON_MAX_CH)
  {
    return 0;
  }

  return button_shared.repeat_cnt[ch];
}

void buttonSetRepeatTime(uint8_t ch, uint32_t detect_ms, uint32_t repeat_delay_ms, uint32_t repeat_ms)
{
  if (ch >= BUTTON_MAX_CH)
  {
    return;
  }

  button_tbl[ch].repeat_time_detect = detect_ms;
  button_tbl[ch].repeat_time_delay  = repeat_delay_ms;
  button_tbl[ch].repeat_time        = repeat_ms;
}

const char *buttonGetName(uint8_t ch)
{
  ch = constrain(ch, 0, BUTTON_MAX_CH-1);

  return button_pin[ch].p_name;
}

//-- 스냅샷 API
//
bool buttonInputInit(button_input_t *p_in)
{
  button_pub_t pub;


  if (p_in == NULL)
  {
    return false;
  }

  memset(p_in, 0, sizeof(button_input_t));

  // 생성 시점의 카운터를 기준으로 잡는다. 그래야 첫 update() 에서
  // 이전에 눌렸던 것들이 엣지로 쏟아지지 않는다.
  //
  buttonCopy(&pub);

  p_in->data = pub.data;
  for (int i=0; i<BUTTON_MAX_CH; i++)
  {
    p_in->press_cnt[i]    = pub.press_cnt[i];
    p_in->release_cnt[i]  = pub.release_cnt[i];
    p_in->repeat_cnt[i]   = pub.repeat_cnt[i];
    p_in->press_time[i]   = pub.press_time[i];
    p_in->release_time[i] = pub.release_time[i];
  }
  p_in->hold_done = p_in->data;               // 이미 눌려있는 버튼은 hold 대상에서 제외

  p_in->is_init = true;

  return true;
}

bool buttonInputUpdate(button_input_t *p_in)
{
  button_pub_t pub;


  if (p_in == NULL || p_in->is_init != true)
  {
    return false;
  }

  buttonCopy(&pub);

  p_in->data     = pub.data;
  p_in->pressed  = 0;
  p_in->released = 0;

  for (int i=0; i<BUTTON_MAX_CH; i++)
  {
    uint16_t cnt;

    // 카운터 delta 로 엣지를 만든다. 갱신 주기가 길어서 그 사이 눌렀다 뗐어도
    // 놓치지 않으며, 오래된 이벤트가 남지도 않는다. (16bit 랩어라운드 안전)
    //
    cnt = pub.press_cnt[i] - p_in->press_cnt[i];
    if (cnt > 0)
    {
      p_in->pressed |= BUTTON_BIT(i);
      p_in->press_cnt[i] = pub.press_cnt[i];
      p_in->hold_done &= ~BUTTON_BIT(i);
    }

    cnt = pub.release_cnt[i] - p_in->release_cnt[i];
    if (cnt > 0)
    {
      p_in->released |= BUTTON_BIT(i);
      p_in->release_cnt[i] = pub.release_cnt[i];
      p_in->hold_done &= ~BUTTON_BIT(i);
    }

    p_in->repeat[i] = pub.repeat_cnt[i] - p_in->repeat_cnt[i];
    p_in->repeat_cnt[i] = pub.repeat_cnt[i];

    p_in->press_time[i]   = pub.press_time[i];
    p_in->release_time[i] = pub.release_time[i];
  }

  return true;
}

bool buttonInputGetPressed(button_input_t *p_in, uint8_t ch)
{
  if (p_in == NULL || ch >= BUTTON_MAX_CH)
  {
    return false;
  }

  return (p_in->pressed & BUTTON_BIT(ch)) ? true : false;
}

bool buttonInputGetReleased(button_input_t *p_in, uint8_t ch)
{
  if (p_in == NULL || ch >= BUTTON_MAX_CH)
  {
    return false;
  }

  return (p_in->released & BUTTON_BIT(ch)) ? true : false;
}

bool buttonInputGetHold(button_input_t *p_in, uint8_t ch, uint32_t hold_ms)
{
  if (p_in == NULL || ch >= BUTTON_MAX_CH)
  {
    return false;
  }

  // 판정 시간이 바뀌면 다시 판정한다.
  //
  if (p_in->hold_ms[ch] != hold_ms)
  {
    p_in->hold_ms[ch] = hold_ms;
    p_in->hold_done &= ~BUTTON_BIT(ch);
  }

  if ((p_in->data & BUTTON_BIT(ch)) == 0)     return false;
  if (p_in->hold_done & BUTTON_BIT(ch))       return false;
  if (p_in->press_time[ch] < hold_ms)         return false;

  p_in->hold_done |= BUTTON_BIT(ch);

  return true;
}

uint32_t buttonInputGetRepeat(button_input_t *p_in, uint8_t ch)
{
  if (p_in == NULL || ch >= BUTTON_MAX_CH)
  {
    return 0;
  }

  return p_in->repeat[ch];
}

bool buttonInputGetLevel(button_input_t *p_in, uint8_t ch)
{
  if (p_in == NULL || ch >= BUTTON_MAX_CH)
  {
    return false;
  }

  return (p_in->data & BUTTON_BIT(ch)) ? true : false;
}

uint32_t buttonInputGetPressedTime(button_input_t *p_in, uint8_t ch)
{
  if (p_in == NULL || ch >= BUTTON_MAX_CH)
  {
    return 0;
  }

  return p_in->press_time[ch];
}

uint32_t buttonInputGetReleasedTime(button_input_t *p_in, uint8_t ch)
{
  if (p_in == NULL || ch >= BUTTON_MAX_CH)
  {
    return 0;
  }

  return p_in->release_time[ch];
}




#if CLI_USE(HW_BUTTON)
void cliCmd(cli_args_t *args)
{
  bool ret = false;


  if (args->argc == 1 && args->isStr(0, "info"))
  {
    cliPrintf("is_init : %s\n", is_init ? "True":"False");
    for (int i=0; i<BUTTON_MAX_CH; i++)
    {
      cliPrintf("%d %-12s GPIO%02d raw %d : %d, press %d\n",
                i,
                buttonGetName(i),
                button_pin[i].pin,
                gpio_get(button_pin[i].pin),
                buttonGetPressed(i),
                buttonGetPressCount(i));
    }
    ret = true;
  }

  if (args->argc == 1 && args->isStr(0, "show"))
  {
    while(cliKeepLoop())
    {
      for (int i=0; i<BUTTON_MAX_CH; i++)
      {
        cliPrintf("%d %-12s %d, %5d ms\n", i, buttonGetName(i), buttonGetPressed(i), buttonGetPressedTime(i));
      }
      delay(50);
      cliMoveUp(BUTTON_MAX_CH);
    }
    cliMoveDown(BUTTON_MAX_CH);
    ret = true;
  }

  // 스냅샷 사용 예. CLI 가 자기 버퍼를 쓰므로 앱의 이벤트를 뺏지 않는다.
  //
  if (args->argc == 1 && args->isStr(0, "event"))
  {
    button_input_t btn_in;

    buttonInputInit(&btn_in);

    while(cliKeepLoop())
    {
      buttonInputUpdate(&btn_in);

      for (int i=0; i<BUTTON_MAX_CH; i++)
      {
        uint32_t repeat_cnt;

        if (buttonInputGetPressed(&btn_in, i) == true)
        {
          cliPrintf("%d %-12s pressed\n", i, buttonGetName(i));
        }
        if (buttonInputGetHold(&btn_in, i, 1000) == true)
        {
          cliPrintf("%d %-12s hold 1000ms\n", i, buttonGetName(i));
        }
        if (buttonInputGetReleased(&btn_in, i) == true)
        {
          cliPrintf("%d %-12s released, %d ms (%s)\n",
                    i,
                    buttonGetName(i),
                    buttonInputGetPressedTime(&btn_in, i),
                    buttonInputGetPressedTime(&btn_in, i) < 1000 ? "short":"long");
        }
        repeat_cnt = buttonInputGetRepeat(&btn_in, i);
        if (repeat_cnt > 0)
        {
          cliPrintf("%d %-12s repeat %d\n", i, buttonGetName(i), repeat_cnt);
        }
      }
      delay(10);
    }
    ret = true;
  }

  if (ret == false)
  {
    cliPrintf("button info\n");
    cliPrintf("button show\n");
    cliPrintf("button event\n");
  }
}
#endif


#endif
