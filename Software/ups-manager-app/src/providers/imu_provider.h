#ifndef ECHO_PROVIDERS_IMU_PROVIDER_H
#define ECHO_PROVIDERS_IMU_PROVIDER_H

#include <stdint.h>

#include "core/data.h"

/* UI-facing MPU6500 snapshot.  Units follow the driver contract:
 *   acceleration m/s^2, angular rate rad/s, temperature C, angles rad.
 * yaw_relative_rad is gyro-integrated relative heading, never an absolute
 * compass heading. */
typedef struct {
    EchoDataMeta meta;
    int      device_ready;
    uint8_t  who_am_i;
    uint16_t sample_rate_hz;
    uint16_t accel_range_g;
    uint16_t gyro_range_dps;
    uint8_t  dlpf_cfg;
    int      cal_gyro;
    int      cal_accel;
    int      pose_valid;

    double   accel_mps2[3];
    double   gyro_rps[3];
    double   temperature_c;
    double   roll_rad;
    double   pitch_rad;
    double   yaw_relative_rad;
    double   quaternion[4];

    uint64_t sample_ns;
    uint64_t age_ms;               /* computed when the snapshot is taken */
    uint64_t reads_ok;
    uint64_t reads_failed;
    uint32_t consecutive_failures;
    uint32_t dropped_samples;
    uint32_t reconnects;
    char     last_error[96];
} EchoImuSnapshot;

int echo_imu_provider_start(void);
void echo_imu_provider_stop(void);
int echo_imu_provider_snapshot(EchoImuSnapshot *out);
EchoDataMeta echo_imu_provider_meta(void);

#ifdef ECHO_IMU_PROVIDER_TEST
#include "echo_imu.h"
/* Host-test seam: substitute the driver transport and shorten timings. */
typedef struct {
    int  (*open)(void);
    int  (*read)(EchoImuSample *out);
    int  (*status)(EchoImuStatus *out);
    void (*close)(void);
} EchoImuProviderTestHal;
void echo_imu_provider_test_configure(const EchoImuProviderTestHal *hal,
                                      unsigned retry_ms, unsigned period_ms);
#endif

#endif
