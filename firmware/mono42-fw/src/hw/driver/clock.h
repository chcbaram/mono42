#ifndef CLOCK_H_
#define CLOCK_H_

#ifdef __cplusplus
extern "C" {
#endif

#include "hw_def.h"


#ifdef _USE_HW_CLOCK

// 시스템 클럭 (25). 이 보드 전용 — 공용 헤더가 아니다.
//
//   clockSetSys() 는 전압 (VREG) · 플래시 QSPI 분주 · clk_sys · clk_peri 를 차례에 맞춰 바꾼다.
//   clk_peri 는 clk_sys 를 따라가되 HW_CLOCK_PERI_MAX_HZ 를 넘지 않게 나눈다 → 바꾼 뒤에는
//   clk_peri 를 쓰는 드라이버 (SPI · UART · PIO 분주) 가 속도를 다시 잡아야 한다.
//   USB (PLL_USB 48 MHz) 와 타이머 (clk_ref 12 MHz) 는 바뀌지 않는다.
//
bool     clockInit(void);
bool     clockSetSys(uint32_t mhz);
uint32_t clockGetSysMhz(void);
float    clockGetTemp(void);                // 칩 온도 ℃ (ADC 온도 센서)

#endif

#ifdef __cplusplus
}
#endif

#endif
