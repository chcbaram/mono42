#include "module.h"


#define MODULE_MAX    32


typedef struct
{
  int32_t         count;
  const module_t *p_module;
} module_info_t;


static bool moduleBegin(void);
static void cliCmd(cli_args_t *args);

static module_info_t info;
static bool          mod_result[MODULE_MAX];
static bool          mod_busy[MODULE_MAX];   // update() 실행 중 (재진입 막기)
static bool          is_init = false;        // 모든 init() 이 끝났다

extern uint32_t _smodule;
extern uint32_t _emodule;




bool moduleInit(void)
{
  bool ret;

  info.count    = ((int)&_emodule - (int)&_smodule) / sizeof(module_t);
  info.p_module = (const module_t *)&_smodule;

  ret = moduleBegin();
  is_init = true;

  // 결과를 먼저 찍고 모듈별 결과를 들여 쓴다 (다른 드라이버 init 로그와 같은 형식)
  logPrintf("[%s] moduleInit()\n", ret ? "OK" : "E_");
  logPrintf("     count : %d\n", (int)info.count);
  for (int i = 0; i < info.count; i++)
  {
    logPrintf("     %-16s %s\n", info.p_module[i].name, (i < MODULE_MAX && mod_result[i]) ? "OK" : "Fail");
  }

  cliAdd("module", cliCmd);

  return ret;
}

/*
 * 등록된 update() 를 차례로 부른다.
 *
 * ★ 재진입을 막는다. RTOS 없는 부트로더는 delay() · cliKeepLoop() 이 cliLoopIdle() → moduleUpdate() 를
 *   부른다. 그래서 update() 안에서 delay() 를 부르면 여기로 되돌아온다 —
 *
 *     moduleUpdate() → cli update → 명령 → delay() → cliLoopIdle() → moduleUpdate()
 *
 *   이미 돌고 있는 모듈은 건너뛰고 나머지 (usb · cmd · 화면) 만 돈다 (qmk-link 이슈 001 B-3 의 is_busy 를 모듈마다).
 *   init 이 끝나기 전에는 돌지 않는다 (init 안의 delay() 가 아직 안 연 모듈을 부르지 않게).
 *   같은 자원 (플래시 등) 을 두 모듈이 번갈아 쓰는 것은 막지 못한다.
 */
bool moduleUpdate(void)
{
  if (is_init != true)
    return false;

  for (int i = 0; i < info.count && i < MODULE_MAX; i++)
  {
    if (info.p_module[i].update == NULL || mod_busy[i] == true)
      continue;

    mod_busy[i] = true;
    info.p_module[i].update(info.p_module[i].arg);
    mod_busy[i] = false;
  }

  return true;
}

bool moduleBegin(void)
{
  bool ret = true;

  if (info.count > MODULE_MAX)
  {
    ret = false;      // 표가 넘친 모듈은 결과를 기록하지 못한다
  }

  for (int pri = MODULE_PRI_HIGH; pri < MODULE_PRI_MAX; pri++)
  {
    for (int i = 0; i < info.count; i++)
    {
      const module_t *p_mod = &info.p_module[i];

      //-- 우선순위가 범위 밖이면 영원히 안 불린다. 조용히 넘기지 않는다 (Fail 로 찍힌다)
      if (p_mod->priority < MODULE_PRI_HIGH || p_mod->priority >= MODULE_PRI_MAX)
      {
        ret = false;
        continue;
      }

      if (p_mod->priority == pri)
      {
        bool mod_ret = true;

        if (p_mod->init != NULL)
        {
          mod_ret = p_mod->init();
        }
        ret &= mod_ret;

#ifdef _USE_HW_EVENT
        //-- init() 이 성공한 모듈만 구독자로 올린다
        if (mod_ret == true && p_mod->event_cb != NULL)
        {
          eventSubFunc(p_mod->name, p_mod->event_cb);
        }
#endif
        if (i < MODULE_MAX) mod_result[i] = mod_ret;
      }
    }
  }

  return ret;
}


void cliCmd(cli_args_t *args)
{
  bool ret = false;

  if (args->argc == 1 && args->isStr(0, "info"))
  {
    cliPrintf("count : %d\n", (int)info.count);
    cliPrintf("%-4s %-16s %-4s %-6s %s\n", "idx", "name", "pri", "update", "init");

    for (int i = 0; i < info.count; i++)
    {
      cliPrintf("%-4d %-16s %-4d %-6s %s\n",
                i,
                info.p_module[i].name,
                (int)info.p_module[i].priority,
                info.p_module[i].update != NULL ? "yes" : "-",
                (i < MODULE_MAX && mod_result[i]) ? "OK" : "Fail");
    }
    ret = true;
  }

  if (ret == false)
  {
    cliPrintf("module info\n");
  }
}
