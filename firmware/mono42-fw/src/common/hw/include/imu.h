#ifndef IMU_H_
#define IMU_H_

#ifdef __cplusplus
extern "C" {
#endif

#include "hw_def.h"

#ifdef _USE_HW_IMU


typedef struct
{
  uint32_t time_us; // 읽은 시각 (micros)
  uint32_t drdy_us; // 마지막 INT1 데이터 준비 시각 (micros, 인터럽트에서) — 표본이 만들어진 때에 가깝다
  int16_t  acc[3];  // x y z, × acc_scale = g
  int16_t  gyro[3]; // x y z, × gyro_scale = dps
  int16_t  temp;    // × temp_scale + temp_offset = °C
} imu_raw_t;

// FIFO 표본 하나 — 칩 FIFO 패턴 순서 그대로 (자이로 먼저)
typedef struct
{
  int16_t gyro[3];
  int16_t acc[3];
} imu_sample_t;

typedef struct
{
  uint16_t count;   // 읽은 표본 수
  uint16_t level;   // 읽기 전 FIFO 안 표본 수. count 보다 크면 아직 남았다
  bool     overrun; // 넘쳐 FIFO 를 비웠다 — 표본이 빠졌다
  int16_t  temp;    // 읽을 때의 온도 하나 (FIFO 에 넣지 않는다)
  uint32_t int_us;  // 마지막 INT1 시각 (micros) — FIFO 수위가 워터마크에 닿은 때
  uint32_t int_cnt; // INT1 수. 바뀌었으면 int_us 가 새 값이다
} imu_fifo_t;

typedef struct
{
  uint16_t odr_hz;
  uint16_t acc_fs;      // ± g
  uint16_t gyro_fs;     // ± dps
  float    acc_scale;   // g / LSB
  float    gyro_scale;  // dps / LSB
  float    temp_scale;  // °C / LSB
  float    temp_offset; // °C
} imu_config_t;

// IMU 칩 드라이버 — lcd_driver_t 와 같은 모양. 칩 파일의 xxxInitDriver() 가 채운다.
// 기본 ODR · 범위는 칩의 init 이 정하고, 받을 수 있는 값도 칩이 정한다
//
// clang-format off
typedef struct imu_driver_t_
{
  const char *p_name;

  bool  (*init)(void);
  bool  (*getId)(uint8_t *p_id);
  bool  (*setOdr)(uint16_t odr_hz);
  bool  (*setAccRange)(uint16_t fs_g);
  bool  (*setGyroRange)(uint16_t fs_dps);
  bool  (*getConfig)(imu_config_t *p_config); // 지금 설정 · 배율을 일반 단위(Hz · g · dps · °C)로
  bool  (*read)(int16_t *p_temp, int16_t *p_gyro, int16_t *p_acc);
  bool  (*setCallBack)(void (*p_func)(void)); // INT1 때 부른다 (인터럽트 문맥)
  bool  (*setFifo)(uint16_t watermark);      // 0: FIFO 끔, INT1 = 데이터 준비. N: 표본 N 개 쌓이면 INT1
  bool  (*readFifo)(imu_sample_t *p_buf, uint16_t max, uint16_t *p_count, uint16_t *p_level, bool *p_overrun);
  bool  (*readTemp)(int16_t *p_temp);
  bool  (*setEnable)(bool enable);            // false: 재운다. true: 앞의 ODR · 범위 · FIFO 설정으로 되돌린다
} imu_driver_t;
// clang-format on


bool     imuInit(void);
bool     imuIsInit(void);
bool     imuSetEnable(bool enable);            // false = 재우기 (INT1 멈춤, 읽기는 false). 처음은 켜짐
bool     imuRead(imu_raw_t *p_raw);
bool     imuSetOdr(uint16_t odr_hz); // 칩이 고를 수 있는 값 중 odr_hz 이상인 가장 가까운 값. 실제 값은 imuGetConfig
bool     imuSetAccRange(uint16_t fs_g);
bool     imuSetGyroRange(uint16_t fs_dps);
void     imuGetConfig(imu_config_t *p_config);
uint32_t imuGetIntCount(void);                 // INT1 데이터 준비 펄스 수
bool     imuSetCallBack(void (*p_func)(void)); // INT1 때 부른다 (인터럽트 문맥, 64)
bool     imuSetFifo(uint16_t watermark);       // 0 = 끔 (INT1 = 데이터 준비). N = 표본 N 개마다 INT1 (64-3)
uint16_t imuGetFifo(void);
bool     imuReadFifo(imu_sample_t *p_buf, uint16_t max, imu_fifo_t *p_fifo);


#endif

#ifdef __cplusplus
}
#endif

#endif
