#ifndef ECHO_IMU_INTERNAL_H
#define ECHO_IMU_INTERNAL_H

#include "echo_imu.h"

/* Shared between echo_imu.c and echo_imu_cal.c. Not part of the public API. */

void echo_imu_internal_set_error(EchoImu *imu, int error, const char *fmt, ...);

void echo_imu_internal_raw_to_accel(const EchoImu *imu,
                                    const EchoImuRawSample *raw,
                                    double out_mps2[3]);
void echo_imu_internal_raw_to_gyro(const EchoImu *imu,
                                   const EchoImuRawSample *raw,
                                   double out_rps[3]);
void echo_imu_internal_apply_calibration(const EchoImu *imu,
                                         double accel_mps2[3],
                                         double gyro_rps[3]);

int echo_imu_internal_validate_calibration(const EchoImuCalibration *cal);
uint64_t echo_imu_internal_realtime_ns(void);

#endif
