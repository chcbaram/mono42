#ifndef STORAGE_H_
#define STORAGE_H_

#ifdef __cplusplus
extern "C" {
#endif

#include "ap_def.h"


// SD 카드의 파일 저장소 (32). 카드를 꽂고 빼는 것은 storage 스레드가 알아서 붙이고 뗀다.
// 큰 파일을 읽을 때는 ff.h 의 f_open() … 을 바로 쓴다.
#define STORAGE_PATH_MAX    128

bool storageIsReady(void);                                                              // FAT 이 붙어 있다
bool storageLoad(const char *p_path, void *p_data, uint32_t max_len, uint32_t *p_len);  // 파일이 max_len 보다 크면 실패
bool storageSave(const char *p_path, const void *p_data, uint32_t length);              // 쓰다 전원이 꺼져도 앞의 것이 남는다


#ifdef __cplusplus
}
#endif

#endif
