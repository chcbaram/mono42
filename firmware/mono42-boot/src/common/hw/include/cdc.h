#ifndef CDC_H_
#define CDC_H_

#ifdef __cplusplus
extern "C" {
#endif

#include "hw_def.h"

#ifdef _USE_HW_CDC

#define CDC_MAX_CH    HW_CDC_MAX_CH


/*
 * USB 컴포짓 CDC 채널 (TinyUSB itf 번호와 같다)
 *   0 = CLI, 1 = DATA (로그 · 패킷)
 * 각 채널은 uart 가상 채널로도 꽂힌다 (cdcInit 이 uartSetDriver 를 부른다).
 */
bool     cdcInit(void);
bool     cdcIsInit(void);
bool     cdcIsConnect(uint8_t ch);       // 호스트가 포트를 열었나 (DTR)
uint32_t cdcAvailable(uint8_t ch);
uint8_t  cdcRead(uint8_t ch);
uint32_t cdcReadBuf(uint8_t ch, uint8_t *p_data, uint32_t length);
uint32_t cdcWrite(uint8_t ch, uint8_t *p_data, uint32_t length);
uint32_t cdcGetBaud(uint8_t ch);
uint32_t cdcTxFree(uint8_t ch);
uint32_t cdcGetOpenCount(uint8_t ch);     // DTR 이 켜진 횟수 (다시 열림 감지)

#endif

#ifdef __cplusplus
}
#endif

#endif
