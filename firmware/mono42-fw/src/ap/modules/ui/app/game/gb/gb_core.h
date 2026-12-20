#ifndef GB_CORE_H_
#define GB_CORE_H_

/*
 * 에뮬레이터 코어 공통 인터페이스
 *   코어 폴더(core/walnut)가 이 함수들을 구현한다.
 */
#include <stdint.h>
#include <stdbool.h>
#include "gb_config.h"


// 조이패드 비트 (1 = 눌림)
#define GB_JOY_A        (1 << 0)
#define GB_JOY_B        (1 << 1)
#define GB_JOY_SELECT   (1 << 2)
#define GB_JOY_START    (1 << 3)
#define GB_JOY_RIGHT    (1 << 4)
#define GB_JOY_LEFT     (1 << 5)
#define GB_JOY_UP       (1 << 6)
#define GB_JOY_DOWN     (1 << 7)


// 한 줄(160 픽셀) 출력 콜백. DMG: shade = pixels[x] & 3 (0 흰색 ~ 3 검정). [mono42] CGB: pixels[x] = 0 흰 ~ 4 검정 (5 단계)
typedef void (*gb_core_line_cb_t)(uint8_t line, const uint8_t *pixels);

typedef struct
{
  const uint8_t    *p_rom;            // ROM (mono42: PSRAM)
  void             *p_state;          // 코어 상태 자리 (gbCoreStateSize 이상, mono42: 빌린 SRAM)
  uint32_t          state_size;
  uint8_t          *p_cart_ram;
  uint32_t          cart_ram_size;
  gb_core_line_cb_t line_cb;
} gb_core_cfg_t;


const char *gbCoreName(void);
bool        gbCoreLoad(const gb_core_cfg_t *p_cfg);
void        gbCoreRunFrame(void);
void        gbCoreSetJoypad(uint8_t pressed);
void        gbCoreSetFrameSkip(bool enable);        // 2 프레임에 1 번만 렌더링
void        gbCoreSetDrawNext(bool draw);           // 다음 gbCoreRunFrame() 의 렌더링 여부 (프레임 단위 제어)
uint32_t    gbCoreGetIdleCycles(void);              // 대기 루프 건너뛰기로 넘긴 GB 사이클 누적
void        gbCoreSetOption(const char *p_opt);     // 코어별 실험 옵션 (예: walnut "single")
bool        gbCoreIsCgb(void);
bool        gbCoreIsDoubleSpeed(void);
uint32_t    gbCoreStateSize(void);                // 코어 상태 구조체 크기 (p_state 에 필요한 크기)
uint32_t    gbCoreSaveSize(void);                 // 카트 RAM 크기 (gbCoreLoad 뒤, 0 = 없음)
void        gbCoreTitle(char *p_out);             // 롬 머리 제목 (17 B 자리)
void        gbCoreSetCgbThr(const uint8_t thr[4]);   // CGB 밝기 경계 (내림차순, 0 ~ 255)
void        gbCoreGetCgbThr(uint8_t thr[4]);
void        gbCoreCgbPal(uint8_t luma[64], uint16_t rgb[64]);   // 지금 팔레트 (BG 32 · OBJ 32) 의 밝기 · RGB565
uint32_t    gbCoreAudioGetFrame(int16_t *p_buf);    // 1 프레임 분량 스테레오 샘플 생성, 반환 = 샘플 수 (L+R)
uint32_t    gbCoreAudioFrameSamples(void);          // gbCoreAudioGetFrame() 이 만드는 샘플 수
uint32_t    gbCoreSnapSize(void);                   // 상태 저장 크기 (카트 RAM 은 빼고)
uint32_t    gbCoreSnapTag(void);                    // 상태 배치 표식 — 다르면 옛 상태를 읽지 않는다
void        gbCoreSnapSave(uint8_t *p_out);         // gbCoreSnapSize() 바이트를 쓴다 (프레임 사이에서)
bool        gbCoreSnapLoad(const uint8_t *p_in, uint32_t len);

#endif
