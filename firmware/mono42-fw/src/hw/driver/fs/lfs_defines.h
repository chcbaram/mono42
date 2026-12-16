#pragma once

/*
 * lib/littlefs 의 설정 (36). 원본은 고치지 않고 여기서만 바꾼다 (-DLFS_DEFINES=lfs_defines.h).
 */
#include "FreeRTOS.h"


#define LFS_MALLOC(size)    pvPortMalloc(size)      // 열린 파일 하나에 cache_size (256 B)
#define LFS_FREE(p)         vPortFree(p)

// stdio 를 쓰지 않는다. 오류는 반환값으로 본다
#define LFS_NO_DEBUG
#define LFS_NO_WARN
#define LFS_NO_ERROR
