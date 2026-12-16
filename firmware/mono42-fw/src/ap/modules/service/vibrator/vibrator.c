#include "module.h"
#include "service/vibrator/vibrator.h"


#ifdef _USE_HW_PWM


/*
 * vibrator — 진동 모터를 무늬대로 켜고 끄는 스레드 (34)
 *
 * hw 의 pwm.c 는 세기만 낸다. 얼마 동안 · 어떤 무늬로 켤지는 여기서 한다.
 *
 *   부르는 쪽 → 메시지 큐 → 이 스레드 → pwmWrite(PWM_VIB)
 *
 * 스레드는 큐를 기다리면서 시간도 같이 잰다: 지금 칸의 길이만큼 기다리다 시간이 다 되면 다음 칸,
 * 그 전에 새 요청이 오면 그것으로 바꾼다. 할 일이 없으면 큐에서 잠들어 CPU 를 쓰지 않는다.
 * 화면 그리기가 길어져도 진동 길이가 늘어나지 않게 우선순위를 main 보다 높게 둔다.
 *
 * 출발 도움: 이 모터는 세기 64 에서 돌 때도 안 돌 때도 있고 96 부터 늘 돈다 (실기, 배터리 4.15 V).
 * 그래서 약한 세기로 멈춘 모터를 켤 때는 처음 VIBRATOR_KICK_MS 만 최대로 돌린 뒤 그 세기로 낮춘다.
 * 이미 돌고 있으면 하지 않는다. 켬 칸의 전체 길이는 그대로다.
 *
 * 런타임 (54) 은 프레임마다 m42_vibe() 값으로 vibratorOn(세기, 100) 을 부르면 된다
 * — 게임이 멈춰도 100 ms 뒤에는 꺼진다.
 */


#define VIBRATOR_QUEUE_LEN  4
#define VIBRATOR_KICK_MS    30
#define VIBRATOR_START_MIN  128       // 이보다 약하면 출발을 돕는다. 96 에 배터리가 줄었을 때의 여유를 더한 값

typedef struct
{
  uint32_t ms[VIBRATOR_STEP_MAX];     // 짝수 칸 = 켬, 홀수 칸 = 끔. osWaitForever = 끄라고 할 때까지
  uint8_t  count;
  uint8_t  strength;
} vibrator_req_t;


static bool vibratorModuleInit(void);
static void vibratorThread(void const *arg);
#if CLI_USE(HW_PWM)
static void cliVibrator(cli_args_t *args);
#endif

MODULE_DEF(vibrator)
{
  .name     = "vibrator",
  .priority = MODULE_PRI_NORMAL,
  .init     = vibratorModuleInit,
};

static osMessageQueueId_t h_queue = NULL;
static volatile bool      is_busy = false;




bool vibratorModuleInit(void)
{
  h_queue = osMessageQueueNew(VIBRATOR_QUEUE_LEN, sizeof(vibrator_req_t), NULL);
  if (h_queue == NULL)
    return false;

#if CLI_USE(HW_PWM)
  cliAdd("vibrator", cliVibrator);
#endif
  return threadCreate("vibrator", vibratorThread, NULL, _HW_DEF_THREAD_VIBRATOR_PRI, _HW_DEF_THREAD_VIBRATOR_STACK);
}

static bool vibratorSend(const vibrator_req_t *p_req)
{
  return h_queue != NULL && osMessageQueuePut(h_queue, p_req, 0, 0) == osOK;
}

bool vibratorOn(uint8_t strength, uint32_t time_ms)
{
  vibrator_req_t req = {.count = strength > 0 ? 1 : 0, .strength = strength};

  req.ms[0] = time_ms > 0 ? time_ms : osWaitForever;
  return vibratorSend(&req);
}

bool vibratorPlay(const uint16_t *p_ms, uint8_t count, uint8_t strength)
{
  vibrator_req_t req = {.strength = strength};

  if (p_ms == NULL || count > VIBRATOR_STEP_MAX)
    return false;

  req.count = strength > 0 ? count : 0;
  for (int i = 0; i < req.count; i++)
    req.ms[i] = p_ms[i];
  return vibratorSend(&req);
}

bool vibratorOff(void)
{
  return vibratorOn(0, 0);
}

bool vibratorIsBusy(void)
{
  return is_busy;
}

void vibratorThread(void const *arg)
{
  static vibrator_req_t req;
  uint32_t              step     = 0;
  uint32_t              wait     = osWaitForever;
  uint32_t              left     = 0;         // 출발 도움이 끝난 뒤 이 칸에 남은 시간
  uint32_t              kick_ms  = 0;         // 출발 도움을 시작한 시각
  bool                  is_kick  = false;

  (void)arg;

  while (1)
  {
    if (osMessageQueueGet(h_queue, &req, NULL, wait) == osOK)
    {
      step = 0;
    }
    else if (is_kick && left > 0)
    {
      // 출발했으니 원하는 세기로 낮춘다
      is_kick = false;
      pwmWrite(PWM_VIB, req.strength);
      wait = left;
      left = 0;
      continue;
    }
    else
    {
      step++;
    }
    left = 0;

    while (step < req.count && req.ms[step] == 0)       // 0 ms 칸은 건너뛴다
      step++;

    if (step >= req.count)
    {
      pwmWrite(PWM_VIB, 0);
      is_kick = false;
      is_busy = false;
      wait    = osWaitForever;
      continue;
    }

    is_busy = true;
    wait    = req.ms[step];

    if (step % 2 != 0)
    {
      pwmWrite(PWM_VIB, 0);
      is_kick = false;
      continue;
    }

    if (req.strength >= VIBRATOR_START_MIN)
    {
      is_kick = false;
    }
    else if (pwmRead(PWM_VIB) == 0)
    {
      is_kick = true;
      kick_ms = millis();
    }

    // 도움을 받는 중에 새 요청이 와도 (프레임마다 부를 때) 남은 만큼은 채운다
    uint32_t pass = millis() - kick_ms;
    if (is_kick && pass < VIBRATOR_KICK_MS)
    {
      uint32_t kick = VIBRATOR_KICK_MS - pass;

      pwmWrite(PWM_VIB, pwmGetMax(PWM_VIB));
      if (wait > kick)
      {
        left = wait == osWaitForever ? osWaitForever : wait - kick;
        wait = kick;
      }
    }
    else
    {
      is_kick = false;
      pwmWrite(PWM_VIB, req.strength);
    }
  }
}




#if CLI_USE(HW_PWM)
void cliVibrator(cli_args_t *args)
{
  bool ret = false;

  if (args->argc == 1 && args->isStr(0, "info"))
  {
    cliPrintf("busy : %d\n", is_busy);
    cliPrintf("pwm  : %d / %d\n", pwmRead(PWM_VIB), pwmGetMax(PWM_VIB));
    ret = true;
  }

  if (args->argc >= 1 && args->argc <= 3 && args->isStr(0, "on"))
  {
    uint8_t  strength = args->argc >= 2 ? (uint8_t)constrain(args->getData(1), 0, 255) : 255;
    uint32_t time_ms  = args->argc >= 3 ? (uint32_t)constrain(args->getData(2), 1, 5000) : 300;

    cliPrintf("vibrator on %d, %d ms : %s\n", strength, (int)time_ms, vibratorOn(strength, time_ms) ? "OK" : "Fail");
    ret = true;
  }

  // vibrator play 세기 켬 끔 켬 …
  if (args->argc >= 3 && args->isStr(0, "play"))
  {
    uint16_t ms[VIBRATOR_STEP_MAX];
    uint8_t  count    = (uint8_t)cmin(args->argc - 2, VIBRATOR_STEP_MAX);
    uint8_t  strength = (uint8_t)constrain(args->getData(1), 0, 255);

    for (int i = 0; i < count; i++)
      ms[i] = (uint16_t)constrain(args->getData(2 + i), 0, 5000);

    // 실제 켜고 끈 시간을 잰다 (스레드가 늦지 않는지)
    uint16_t pre   = pwmRead(PWM_VIB);
    uint32_t start = micros();
    uint32_t t0    = start;

    cliPrintf("vibrator play : %s\n", vibratorPlay(ms, count, strength) ? "OK" : "Fail");
    while (cliKeepLoop() && micros() - start < 10000000)
    {
      uint16_t cur = pwmRead(PWM_VIB);

      if (cur != pre)
      {
        uint32_t now = micros();

        cliPrintf("%3d -> %3d   after %d.%d ms\n", pre, cur, (int)((now - t0) / 1000), (int)((now - t0) / 100 % 10));
        t0  = now;
        pre = cur;
      }
      if (!is_busy && cur == 0 && micros() - start > 20000)
        break;
    }
    ret = true;
  }

  if (args->argc == 1 && args->isStr(0, "off"))
  {
    cliPrintf("vibrator off : %s\n", vibratorOff() ? "OK" : "Fail");
    ret = true;
  }

  // 약한 것부터 차례로 — 모터가 돌기 시작하는 세기를 찾는다
  if (args->argc == 1 && args->isStr(0, "sweep"))
  {
    for (int s = 32; s <= 256 && cliKeepLoop(); s += 32)
    {
      uint8_t strength = (uint8_t)cmin(s, 255);

      cliPrintf("%d\n", strength);
      vibratorOn(strength, 400);
      delay(1000);
    }
    vibratorOff();
    ret = true;
  }

  if (!ret)
  {
    cliPrintf("vibrator info\n");
    cliPrintf("vibrator on [0~255] [ms]             (default 255, 300 ms)\n");
    cliPrintf("vibrator play 0~255 on off on ...    (ms)\n");
    cliPrintf("vibrator off\n");
    cliPrintf("vibrator sweep\n");
  }
}
#endif

#endif
