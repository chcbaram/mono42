#ifndef BOOT_H_
#define BOOT_H_

#include "ap_def.h"


/*
 * boot — 부트로더 본체 (41~)
 *
 * 41: 화면 (버전 · USB · 버튼 · 플래시 배치) 과 CLI `boot info`. 늘 부트로더에 머문다.
 * 42: 앱 TAG 검사 → 점프. 43: CDC 1 다운로드.
 */


#endif
