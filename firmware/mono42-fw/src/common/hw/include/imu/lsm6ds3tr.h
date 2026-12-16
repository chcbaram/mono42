#ifndef LSM6DS3TR_H_
#define LSM6DS3TR_H_

#ifdef __cplusplus
extern "C" {
#endif

#include "hw_def.h"

#ifdef _USE_HW_LSM6DS3TR
#include "imu.h"


bool lsm6ds3trInit(void);
bool lsm6ds3trInitDriver(imu_driver_t *p_driver);


#endif

#ifdef __cplusplus
}
#endif

#endif
