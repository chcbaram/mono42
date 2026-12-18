#ifndef RESET_H_
#define RESET_H_

#ifdef __cplusplus
extern "C" {
#endif

#include "hw_def.h"

#ifdef _USE_HW_RESET

#define RESET_BIT_POWER       0     // 백업 도메인이 새로 켜졌다 (전원 인가)
#define RESET_BIT_PIN         1     // 외부 리셋 (리셋 버튼 등) — 워치독과는 구별하지 못한다
#define RESET_BIT_WDG         2     // RSR 이 남아 있을 때만 (TinyUF2 가 지운다)
#define RESET_BIT_SOFT        3     // 우리가 resetToReset() 으로
#define RESET_BIT_ETC         4
#define RESET_BIT_FAULT       5     // 폴트 · 치명 오류 뒤 우리가 리셋했다
#define RESET_BIT_JUMP        6     // 리셋이 아니라 부트로더에 머물다 점프해 왔다 (boot jump · FW_JUMP, 44)
#define RESET_BIT_MAX         7

#define MODE_BIT_BOOT         0
#define MODE_BIT_UPDATE       1
#define MODE_BIT_MAX          2


bool     resetInit(void);
void     resetLog(void);
void     resetToBoot(void);
void     resetToUpdate(void);
void     resetToReset(void);
void     resetToUf2(void);                    // TinyUF2 드라이브(XIAOC5BOOT)로 (44)
void     resetToResetBy(uint32_t reset_bit);  // 다음 부팅에 원인으로 남기고 리셋
void     resetMarkReason(uint32_t reset_bit); // 원인만 남긴다 (리셋은 부르는 쪽이)
uint32_t resetGetBits(void);
void     resetSetBits(uint32_t data);
void     resetSetBootMode(uint32_t data);
uint32_t resetGetBootMode(void);
uint32_t resetGetCount(void);   // 전원 인가 뒤 부팅 횟수
uint32_t resetGetBootTry(void); // 확인 전 앱으로 점프한 횟수 (47)
void     resetSetBootTry(uint32_t count);
uint32_t resetGetFaultCount(void); // 확인 뒤 폴트로 거푸 리셋된 횟수
void     resetIncFaultCount(void);
void     resetConfirmBoot(void); // 둘 다 0 으로 — 앱이 정상으로 떴다

#endif

#ifdef __cplusplus
}
#endif

#endif
