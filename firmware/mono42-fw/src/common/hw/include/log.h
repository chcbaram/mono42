#ifndef LOG_H_
#define LOG_H_

#ifdef __cplusplus
extern "C" {
#endif

#include "hw_def.h"

#ifdef _USE_HW_LOG

#define LOG_CH            HW_LOG_CH
#define LOG_BOOT_BUF_MAX  HW_LOG_BOOT_BUF_MAX
#define LOG_LIST_BUF_MAX  HW_LOG_LIST_BUF_MAX
#define LOG_PEND_BUF_MAX  HW_LOG_PEND_BUF_MAX


bool logInit(void);
void logEnable(void);
void logDisable(void);
bool logOpen(uint8_t ch, uint32_t baud);
bool logIsOpen(void);
void logBoot(uint8_t enable);
void logPrintf(const char *fmt, ...);
bool logUpdate(void);           // 쌓인 로그를 LOG 패킷으로 보낸다 (로그 스레드가 부른다)
bool logWait(uint32_t timeout_ms);  // 새 로그가 들어올 때까지 기다린다

#endif

#ifdef __cplusplus
}
#endif

#endif
