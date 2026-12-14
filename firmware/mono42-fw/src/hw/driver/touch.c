/*
 * touch.c — 터치 (34, 당겨서)
 *
 * 헤더는 공용 touch.h (60 개 프로젝트 판) 그대로. 구조는 esp32-down 의 touch.c (IC 드라이버 하나를 감싼다).
 * IC 는 FT3269 (touch/ft3269.c).
 *
 * 좌표: FT3269 는 패널 방향 (가로 300 x 세로 400) 으로 준다. 화면 방향 (가로 400 x 세로 300) 으로 돌린다.
 *   LCD 와 같은 회전 (31, 화면 (x, y) → 패널 (y, 399 − x)) 의 거꾸로: 화면 x = 399 − 패널 y, 화면 y = 패널 x.
 *   HW_TOUCH_ROT 로 바꿀 수 있다 (실기에서 모서리를 눌러 맞춘다, 34-touch.md).
 */
#include "touch.h"


#ifdef _USE_HW_TOUCH
#include "touch/ft3269.h"
#include "cli.h"

#if CLI_USE(HW_TOUCH)
static void cliCmd(cli_args_t *args);
#endif

static bool     is_init   = false;
static bool     is_enable = false;
static uint8_t  rot       = HW_TOUCH_ROT;
static uint32_t read_cnt  = 0;
static uint32_t err_cnt   = 0;

static void touchRotate(uint16_t px, uint16_t py, int16_t *p_x, int16_t *p_y);




bool touchInit(void)
{
  is_init   = ft3269Init();
  is_enable = is_init;

  logPrintf("[%s] touchInit()\n", is_init ? "OK" : "E_");

#if CLI_USE(HW_TOUCH)
  cliAdd("touch", cliCmd);
#endif
  return is_init;
}

bool touchClear(void)
{
  touch_info_t info;

  return touchGetInfo(&info);
}

bool touchGetInfo(touch_info_t *p_info)
{
  ft3269_info_t ts;

  p_info->count = 0;
  if (!is_init || !is_enable)
    return false;

  read_cnt++;
  if (!ft3269GetInfo(&ts))
  {
    err_cnt++;
    return false;
  }

  for (uint32_t i = 0; i < ts.count && i < TOUCH_MAX_CH; i++)
  {
    p_info->point[i].event = ts.point[i].event;
    p_info->point[i].id    = ts.point[i].id;
    p_info->point[i].w     = 0;
    touchRotate(ts.point[i].x, ts.point[i].y, &p_info->point[i].x, &p_info->point[i].y);
    p_info->count++;
  }
  return true;
}

bool touchSetEnable(bool enable)
{
  is_enable = enable;
  return true;
}

bool touchGetEnable(void)
{
  return is_enable;
}

// 패널 좌표 (px 0..299, py 0..399) → 화면 좌표 (x 0..399, y 0..299)
void touchRotate(uint16_t px, uint16_t py, int16_t *p_x, int16_t *p_y)
{
  const int W = FT3269_WIDTH, H = FT3269_HEIGHT;
  int x, y;

  switch (rot)
  {
    default:
    case 0: x = H - 1 - py; y = px;         break;     // LCD 회전 2 의 거꾸로
    case 1: x = py;         y = px;         break;
    case 2: x = py;         y = W - 1 - px; break;
    case 3: x = H - 1 - py; y = W - 1 - px; break;
  }
  *p_x = constrain(x, 0, H - 1);
  *p_y = constrain(y, 0, W - 1);
}




#if CLI_USE(HW_TOUCH)
void cliCmd(cli_args_t *args)
{
  bool ret = false;

  if (args->argc == 1 && args->isStr(0, "info"))
  {
    cliPrintf("init     : %s, enable %s\n", is_init ? "OK" : "Fail", is_enable ? "on" : "off");
    cliPrintf("ic       : FT3269, chip id 0x%02X\n", ft3269GetChipId());
    cliPrintf("max      : %d points\n", TOUCH_MAX_CH);
    cliPrintf("rot      : %d\n", rot);
    cliPrintf("read     : %d, err %d, skip %d (INT high)\n", (int)read_cnt, (int)err_cnt, (int)ft3269GetSkipCount());
    ret = true;
  }

  // 화면 좌표와 패널 원래 좌표를 같이 찍는다 — 방향 맞추기용
  if (args->argc == 1 && args->isStr(0, "show"))
  {
    touch_info_t  info;
    ft3269_info_t raw;
    uint8_t       pre_cnt = 0xFF;

    while (cliKeepLoop())
    {
      ft3269GetInfo(&raw);
      touchGetInfo(&info);
      if (info.count > 0 || pre_cnt != 0)
      {
        cliPrintf("cnt %d", info.count);
        for (int i = 0; i < info.count; i++)
        {
          cliPrintf("  [id %d evt %d] screen %3d,%3d  panel %3d,%3d", info.point[i].id, info.point[i].event,
                    info.point[i].x, info.point[i].y, raw.point[i].x, raw.point[i].y);
        }
        cliPrintf("\n");
      }
      pre_cnt = info.count;
      delay(20);
    }
    ret = true;
  }

  if (args->argc == 2 && args->isStr(0, "rot"))
  {
    rot = args->getData(1) & 3;
    cliPrintf("rot %d\n", rot);
    ret = true;
  }

  if (args->argc == 1 && args->isStr(0, "regs"))
  {
    uint8_t buf[16];
    for (uint32_t reg = 0x00; reg < 0x10; reg += 16)
    {
      if (ft3269ReadReg(reg, buf, 16))
      {
        cliPrintf("0x%02X :", (int)reg);
        for (int i = 0; i < 16; i++)
          cliPrintf(" %02X", buf[i]);
        cliPrintf("\n");
      }
    }
    if (ft3269ReadReg(0xA0, buf, 16))
    {
      cliPrintf("0xA0 :");
      for (int i = 0; i < 16; i++)
        cliPrintf(" %02X", buf[i]);
      cliPrintf("\n");
    }
    ret = true;
  }

  if (!ret)
  {
    cliPrintf("touch info\n");
    cliPrintf("touch show\n");
    cliPrintf("touch rot 0~3\n");
    cliPrintf("touch regs\n");
  }
}
#endif

#endif
