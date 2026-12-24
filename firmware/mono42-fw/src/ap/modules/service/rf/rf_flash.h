#ifndef RF_FLASH_H_
#define RF_FLASH_H_

#ifdef __cplusplus
extern "C" {
#endif

#include "ap_def.h"


/*
 * rf_flash — 무선 모듈 이미지를 SWD 로 굽는다 (35-5, docs/35-ble.md 8절)
 *
 *   rfFlashBegin() → rfFlashStep() 을 끝날 때까지 → (알아서 닫는다)
 *
 * 한 번에 4 KB 한 페이지만 쓴다 (약 0.18 초) — 부르는 스레드가 사이사이 다른 일을 할 수 있다.
 * 다른 곳만 지우고 쓴 뒤 되읽어 비교한다. 이미지 밖 (끝 32 KB 의 패드 등록) 은 건드리지 않는다.
 * 이미지 버퍼는 끝날 때까지 부른 쪽이 갖고 있는다. CLI (rf swd …) 와 PC 명령 (cmd_rf) 가 같이 쓴다.
 */
#define RF_IMAGE_MAX      (992 * 1024)            // 모듈의 app_partition

#define ERR_RF_NO_MODULE  0x0070                  // SWD 에 답이 없다 (모듈이 없거나 다른 칩)
#define ERR_RF_LOCKED     0x0071                  // 보호 (APPROTECT) — 전체를 지워야 풀린다
#define ERR_RF_BAD_IMAGE  0x0072                  // nRF52840 이미지가 아니다
#define ERR_RF_BUSY       0x0073                  // 다른 쪽이 SWD 를 쓰는 중
#define ERR_RF_WRITE      0x0074                  // 지우기 · 쓰기 · 비교 실패
#define ERR_RF_BOOT       0x0075                  // 구웠지만 모듈이 답하지 않는다

typedef struct
{
  uint32_t total;                                 // 페이지 수
  uint32_t done;                                  // 본 페이지
  uint32_t written;                               // 그 가운데 쓴 것
} rf_flash_prog_t;

bool     rfSwdLock(void);                         // UART 를 놓게 하고 SWD 를 연다. 이미 쓰는 중이거나 답이 없으면 false
uint16_t rfSwdLockErr(void);                      // 위가 실패한 까닭
void     rfSwdUnlock(void);

bool     rfImageIsOk(const uint8_t *p_img, uint32_t length);
uint16_t rfFlashBegin(const uint8_t *p_img, uint32_t length, bool unlock);     // unlock: 보호가 걸렸으면 전체를 지워 푼다
bool     rfFlashStep(rf_flash_prog_t *p_prog, uint16_t *p_err);                // true = 끝났다 (*p_err 이 결과)


#ifdef __cplusplus
}
#endif

#endif
