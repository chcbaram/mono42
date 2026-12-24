#ifndef SWD_H_
#define SWD_H_

/*
 * swd — RP2350 이 SWD 호스트가 되어 무선 모듈 (nRF52840) 을 굽는다 (35, docs/35-ble.md 8절)
 *
 * 핀 MONO42_BLE_SWDIO · SWCLK 를 직접 흔든다 (SIO). 평소에는 high-Z — H2 헤더의 외부 프로브 · ESP32 판과 부딪히지 않게.
 *   swdOpen()  → DP 를 깨운다 → swdNrf*() → swdClose() (디버그 전원을 끄고 high-Z)
 * 한 스레드에서만 쓴다. 인터럽트에 밀려도 된다 (클럭이 우리 것이다).
 */
#include "hw_def.h"


#ifdef _USE_HW_SWD

#define SWD_NRF_PAGE      4096

typedef struct
{
  uint32_t dpidr;                         // nRF52840 = 0x2BA01477
  uint32_t ctrl_idr;                      // CTRL-AP = 0x02880000
  bool     is_locked;                     // APPROTECT — CTRL-AP 로 전체를 지워야 풀린다
  uint32_t part;                          // FICR INFO.PART  0x52840   (잠겨 있으면 0)
  uint32_t variant;                       // FICR INFO.VARIANT "AAF0" 꼴
  uint32_t flash_kb;
  uint32_t uicr_approtect;
  uint32_t uicr_pselreset;
  uint32_t vector[2];                     // 플래시 0 의 SP · PC. 비었으면 FFFFFFFF
} swd_nrf_info_t;

bool     swdOpen(void);
void     swdClose(void);
uint8_t  swdGetAck(void);                 // 마지막 ACK (1 OK · 2 WAIT · 4 FAULT · 7 답 없음)

bool     swdNrfInfo(swd_nrf_info_t *p);
bool     swdNrfUnlock(void);              // CTRL-AP ERASEALL — 플래시 · UICR 를 모두 지운다. 뒤에 UICR 로 보호를 꺼 둔다
bool     swdNrfHalt(void);
bool     swdNrfErasePage(uint32_t addr);
bool     swdNrfWrite(uint32_t addr, const uint8_t *p_data, uint32_t length);    // 4 B 단위 (모자란 끝은 FF)
bool     swdNrfRead(uint32_t addr, uint8_t *p_data, uint32_t length);           // 4 B 단위
bool     swdNrfRd32(uint32_t addr, uint32_t *p_data);      // 도는 채로 메모리 · 레지스터 한 워드 (진단)
bool     swdNrfRun(void);                 // 리셋해서 돌린다

#endif

#endif
