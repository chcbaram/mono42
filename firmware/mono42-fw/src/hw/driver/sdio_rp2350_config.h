#pragma once

/*
 * lib/sdio_rp2350 의 설정 (32). 원본은 고치지 않고 여기서만 바꾼다.
 *
 * 핀은 보드 헤더에서 온다. CLK 가 31 보다 커서 라이브러리가 PIO 의 GPIO 시작을 16 으로 잡는다
 * → 이 PIO 블록은 GPIO 16 ~ 47 만 쓸 수 있다 (블록마다 따로다).
 */
#include "pico.h"
#include "pico/time.h"


#define SDIO_PIO              pio1
#define SDIO_SM               0
#define SDIO_GPIO_FUNC        GPIO_FUNC_PIO1

// DMA 채널은 라이브러리가 번호로 잡는다. 다른 드라이버는 빈 채널을 앞에서부터 받으므로 맨 뒤 둘을 쓴다.
#define SDIO_DMACH_A          14
#define SDIO_DMACH_B          15
// ★ 라이브러리는 혼자 쓰는 (exclusive) 처리기를 건다. LCD 가 공유 처리기로 쓰는 DMA_IRQ_1 과 달라야 한다.
#define SDIO_DMAIRQ_IDX       2
#define SDIO_DMAIRQ           DMA_IRQ_2

#define SDIO_D0               MONO42_SD_D0_PIN
#define SDIO_D1               (MONO42_SD_D0_PIN + 1)
#define SDIO_D2               (MONO42_SD_D0_PIN + 2)
#define SDIO_D3               (MONO42_SD_D0_PIN + 3)
#define SDIO_CLK              MONO42_SD_CLK_PIN
#define SDIO_CMD              MONO42_SD_CMD_PIN

#define SDIO_TIME_US()        time_us_32()

// SDIO_ERRMSG 는 켜지 않는다. 인터럽트 안에서도 불리는데 logPrintf 는 거기서 쓸 수 없다.
