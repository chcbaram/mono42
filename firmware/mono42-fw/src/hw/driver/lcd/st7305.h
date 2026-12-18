#ifndef ST7305_H_
#define ST7305_H_

#ifdef __cplusplus
extern "C" {
#endif

#include "hw_def.h"


#ifdef _USE_HW_ST7305

// 4.2" 반사형 LCD (ST7305, 400x300 1비트) 저수준 드라이버 (31). 이 보드 전용 — 공용 헤더가 아니다.
// 부트로더 (46) 도 이 파일을 같이 쓴다.
//
//   fb 형식은 런타임 m42_fb() 와 같다: 400 x 300, 한 줄 50 바이트, MSB 가 왼쪽 화소, 비트 1 = 검정.
//   st7305Write() 는 fb 를 패널 형식으로 돌려 묶은 뒤 (SRAM 버퍼) DMA 로 보내기 시작하고 돌아온다.
//   돌아온 뒤에는 fb 를 바로 고쳐도 된다.
//
//   ★ 잠금이 없다. 화면은 스레드 하나만 쓴다.
//
#define ST7305_WIDTH          HW_ST7305_WIDTH
#define ST7305_HEIGHT         HW_ST7305_HEIGHT
#define ST7305_FB_STRIDE      (ST7305_WIDTH / 8)
#define ST7305_FB_SIZE        (ST7305_FB_STRIDE * ST7305_HEIGHT)    // 15000


bool     st7305Init(void);
bool     st7305IsInit(void);

bool     st7305Write(const uint8_t *p_fb);          // 앞 전송을 기다린 뒤 묶고 보내기 시작
bool     st7305IsBusy(void);
bool     st7305WaitDone(uint32_t timeout_ms);

void     st7305SetTeSync(bool enable);              // 보내기 전에 TE (V-blank) 를 기다린다
bool     st7305GetTeSync(void);
uint32_t st7305GetTeHz(void);
uint32_t st7305GetFps(void);                       // 지난 1 초 동안 보낸 프레임 수
bool     st7305Snapshot(uint8_t *p_out);            // 화면 그대로 → 400x300 1 비트 (한 줄 50 B, MSB 왼쪽, 1 = 검정, 15000 B) (62)
void     st7305SetInvert(bool enable);
void     st7305DisplayOn(bool enable);
uint32_t st7305SetSpeed(uint32_t hz);               // 돌려주는 값 = 실제 SCK
uint32_t st7305GetSpeed(void);

#endif

#ifdef __cplusplus
}
#endif

#endif
