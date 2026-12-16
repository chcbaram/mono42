#ifndef VIBRATOR_H_
#define VIBRATOR_H_

#ifdef __cplusplus
extern "C" {
#endif

#include "ap_def.h"


// 진동 (34). 요청만 넘기고 바로 돌아온다. 도는 중에 새 요청이 오면 앞의 것을 버리고 새로 시작한다.
// 세기 0 ~ 255 (0 = 끔), 무늬 모양은 런타임 m42_vibrate() 와 같다.
#define VIBRATOR_STEP_MAX   16

bool vibratorOn(uint8_t strength, uint32_t time_ms);                          // time_ms 동안. 0 이면 vibratorOff() 까지
bool vibratorPlay(const uint16_t *p_ms, uint8_t count, uint8_t strength);     // {켬, 끔, 켬, …} ms, 16 칸까지
bool vibratorOff(void);
bool vibratorIsBusy(void);                                                    // 무늬가 끝나지 않았다 (끔 칸도 포함)


#ifdef __cplusplus
}
#endif

#endif
