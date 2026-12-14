#ifndef MODULE_H_
#define MODULE_H_

#ifdef __cplusplus
extern "C" {
#endif

#include "ap_def.h"


/*
 * 모듈 — 기능 묶음 하나 (FRDM-IMXRT1186 의 module 과 같은 방식)
 *
 *   ap/modules/<묶음>/<이름>.c 에 MODULE_DEF 로 자기를 등록한다 (.module 섹션).
 *   이름 (12-project-skeleton.md 2절, 2026-12-12):
 *     파일 : 폴더 이름 = 파일 이름 (boot/boot.c, common/dev/dev.c).
 *            hw · common 에 같은 이름의 파일이 있으면 _m (common/log/log_m.c, board/led/led_m.c, 2026-12-13).
 *            스레드인지 update 인지는 파일 이름에 넣지 않는다
 *     함수 : .init = xxxModuleInit, .update = xxxModuleUpdate, 스레드 본체 = xxxThread
 *   init()   : 우선순위 순서로 한 번. 스레드가 필요하면 여기서 threadCreate() 로 등록한다.
 *   update() : 스레드가 따로 필요 없는 가벼운 일. apMain 의 moduleUpdate() 가 계속 부른다.
 *
 *   스레드를 쓰는 묶음은 그 스레드가 하는 일을 한 폴더에 모은다
 *   (예: common/cli = cli 스레드, common/usb = usb 스레드, cmd = cmd 스레드 + process/ · driver/).
 */
typedef enum
{
  MODULE_PRI_HIGH = 1,
  MODULE_PRI_1,
  MODULE_PRI_2,
  MODULE_PRI_3,
  MODULE_PRI_4,
  MODULE_PRI_NORMAL,
  MODULE_PRI_LOWEST,
  MODULE_PRI_MAX,
} ModulePriority_t;


typedef struct
{
  const char       name[32];
  ModulePriority_t priority;

  //-- 한 번만 부른다. moduleInit() 이 우선순위 순으로.
  bool           (*init)(void);

  //-- 주기적으로 부른다. moduleUpdate() 가 등록 순으로.
  //   스레드를 따로 만들 만큼 무겁지 않은 일을 여기 둔다.
  void           (*update)(void const *arg);
  void            *arg;

#ifdef _USE_HW_EVENT
  //-- 이벤트 구독자. init() 이 성공하면 moduleInit() 이 자동으로 등록한다.
  //   모듈이 직접 eventSub() 를 부를 필요가 없다.
  event_func_t     event_cb;
#endif

} module_t;


/*
 * 모듈 자기 등록.
 *
 * 디스크립터를 .module 섹션에 심으면 moduleInit() 이 링커가 만든 _smodule ~ _emodule
 * 범위를 훑어 우선순위 순으로 init() 을 부른다. 파일을 추가하는 것만으로 등록되므로
 * 목록을 따로 관리할 필요가 없다.
 *
 * const + used 라 링커가 지우지 않고 .module 섹션에 모인다 (bsp/ldscript 의 .module).
 * 섹션은 내부 플래시(.rodata 뒤)에 있다. 읽기만 하므로 RAM 으로 복사할 것이 없다.
 */
#define MODULE_DEF(x_name) \
  static const __attribute__((section(".module"), used)) module_t module_##x_name =


bool moduleInit(void);
bool moduleUpdate(void);


#ifdef __cplusplus
}
#endif

#endif
