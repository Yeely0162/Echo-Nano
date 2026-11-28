/*
 * Echo Nano MPU6500 userspace driver.
 *
 * Transport: Linux i2c-dev (/dev/i2c-N) with I2C_RDWR. The MPU6500 on the
 * Echo Nano UPS board is at 7-bit address 0x68 and reports WHO_AM_I=0x70.
 * This library has no dependency on LVGL, GTK or any daemon.
 *
 * Units exposed by this API:
 *   acceleration  m/s^2
 *   angular rate  rad/s  (the tool also prints deg/s)
 *   temperature   degrees Celsius
 *   angles        radians
 *
 * Coordinate frame: the sensor frame is the MPU6500 package frame after the
 * configured axis map. The default map is identity (x,y,z). The map is a
 * mounting correction, not part of the calibration file.
 */
#ifndef ECHO_IMU_H
#define ECHO_IMU_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ECHO_IMU_DEFAULT_I2C_DEVICE "/dev/i2c-0"
#define ECHO_IMU_DEFAULT_ADDRESS 0x68
#define ECHO_IMU_DEFAULT_CAL_PATH "/var/lib/echo-nano/imu_calibration.conf"
#define ECHO_IMU_WHO_AM_I_MPU6500 0x70
#define ECHO_IMU_GRAVITY_MPS2 9.80665

typedef enum {
    ECHO_IMU_ACCEL_2G = 2,
    ECHO_IMU_ACCEL_4G = 4,
    ECHO_IMU_ACCEL_8G = 8,
    ECHO_IMU_ACCEL_16G = 16
} EchoImuAccelRange;

typedef enum {
    ECHO_IMU_GYRO_250DPS = 250,
    ECHO_IMU_GYRO_500DPS = 500,
    ECHO_IMU_GYRO_1000DPS = 1000,
    ECHO_IMU_GYRO_2000DPS = 2000
} EchoImuGyroRange;

/* MPU6500 CONFIG/ACCEL_CONFIG2 DLPF_CFG values. */
typedef enum {
    ECHO_IMU_DLPF_CFG_0 = 0, /* gyro 250 Hz,   accel 218 Hz   */
    ECHO_IMU_DLPF_CFG_1 = 1, /* gyro 184 Hz,   accel 218 Hz   */
    ECHO_IMU_DLPF_CFG_2 = 2, /* gyro 92 Hz,    accel 99 Hz    */
    ECHO_IMU_DLPF_CFG_3 = 3, /* gyro 41 Hz,    accel 44.8 Hz  */
    ECHO_IMU_DLPF_CFG_4 = 4, /* gyro 20 Hz,    accel 21.2 Hz  */
    ECHO_IMU_DLPF_CFG_5 = 5, /* gyro 10 Hz,    accel 10.2 Hz  */
    ECHO_IMU_DLPF_CFG_6 = 6, /* gyro 5 Hz,     accel 5.1 Hz   */
    ECHO_IMU_DLPF_CFG_7 = 7  /* gyro 3600 Hz,  accel 420 Hz   */
} EchoImuDlpf;

typedef enum {
    ECHO_IMU_STATE_CLOSED = 0,
    ECHO_IMU_STATE_READY = 1,
    ECHO_IMU_STATE_ERROR = 2
} EchoImuState;

/* Calibration flags. ECHO_IMU_CAL_ACCEL_SIX implies ECHO_IMU_CAL_ACCEL and
 * requires an interactive progress callback. */
enum {
    ECHO_IMU_CAL_GYRO = 1u << 0,
    ECHO_IMU_CAL_ACCEL = 1u << 1,
    ECHO_IMU_CAL_ACCEL_SIX = 1u << 2,
    ECHO_IMU_CAL_ALL = ECHO_IMU_CAL_GYRO | ECHO_IMU_CAL_ACCEL
};

typedef struct {
    const char *i2c_device;       /* NULL -> ECHO_IMU_DEFAULT_I2C_DEVICE   */
    uint8_t address;              /* 0 -> ECHO_IMU_DEFAULT_ADDRESS         */
    EchoImuAccelRange accel_range;
    EchoImuGyroRange gyro_range;
    EchoImuDlpf dlpf;
    uint16_t sample_rate_hz;      /* 4..1000, rounded to the 1 kHz divider */
    int enable_data_ready_int;    /* optional INT pin, usually 0           */
    int8_t axis_map[3];           /* output axis i <- raw axis map[i]      */
    int8_t axis_sign[3];          /* +1 or -1                              */
    double madgwick_beta;         /* 0.0 disables accel correction         */
    const char *calibration_path; /* optional auto-load path, may be NULL  */
} EchoImuConfig;

typedef struct {
    /* Raw register values, signed two's complement, before axis mapping. */
    int16_t accel[3];
    int16_t gyro[3];
    int16_t temperature;
    uint64_t timestamp_ns;        /* CLOCK_MONOTONIC */
} EchoImuRawSample;

typedef struct {
    uint32_t version;
    uint8_t gyro_valid;
    uint8_t accel_valid;
    uint8_t accel_six_position;   /* 1: six-position, 0: static-level */
    uint8_t reserved;
    double gyro_bias_rps[3];
    double accel_bias_mps2[3];
    double accel_scale[3];
    double gravity_reference_mps2;
    uint32_t gyro_samples;
    uint32_t accel_samples;
    uint64_t saved_unix_ns;
} EchoImuCalibration;

typedef struct {
    double quaternion[4];         /* w, x, y, z */
    double roll_rad;
    double pitch_rad;
    double yaw_rad;
    uint64_t timestamp_ns;
    int valid;
} EchoImuPose;

typedef struct {
    EchoImuRawSample raw;
    uint64_t timestamp_ns;        /* same value as raw.timestamp_ns */
    double accel_mps2[3];         /* axis-mapped and calibrated */
    double gyro_rps[3];
    double temperature_c;
    EchoImuPose pose;
    int valid;                    /* sample values are physically usable */
} EchoImuSample;

typedef struct {
    EchoImuState state;
    uint8_t who_am_i;
    int last_errno;
    uint16_t sample_rate_hz;      /* actual rate after the divider */
    EchoImuAccelRange accel_range;
    EchoImuGyroRange gyro_range;
    EchoImuDlpf dlpf;
    uint64_t reads_ok;
    uint64_t reads_failed;
    uint32_t consecutive_failures;
    uint64_t dropped_samples;
    uint64_t last_sample_ns;
    double last_dt_s;
    EchoImuCalibration calibration;
    uint8_t pose_valid;
    char last_error[192];
} EchoImuStatus;

/* Return 0 to continue, non-zero to abort calibration. The callback may be
 * NULL for gyro/static-accel calibration. */
typedef int (*EchoImuCalibrationProgress)(const char *message, void *user);

typedef struct EchoImu {
    EchoImuConfig config;
    int fd;
    uint8_t who_am_i;
    EchoImuState state;
    int last_errno;
    char last_error[192];
    EchoImuCalibration cal;
    EchoImuPose pose;
    int pose_initialized;
    uint64_t last_timestamp_ns;
    uint64_t reads_ok;
    uint64_t reads_failed;
    uint32_t consecutive_failures;
    uint64_t dropped_samples;
    double last_dt_s;
    double accel_lsb_per_g;
    double gyro_lsb_per_dps;
} EchoImu;

int echo_imu_default_config(EchoImuConfig *config);
int echo_imu_init(EchoImu *imu, const EchoImuConfig *config);
void echo_imu_deinit(EchoImu *imu);

int echo_imu_read_raw(EchoImu *imu, EchoImuRawSample *raw);
int echo_imu_read(EchoImu *imu, EchoImuSample *sample);
int echo_imu_update_pose(EchoImu *imu, const EchoImuSample *sample,
                         EchoImuPose *pose);
int echo_imu_get_pose(const EchoImu *imu, EchoImuPose *pose);
int echo_imu_get_status(const EchoImu *imu, EchoImuStatus *status);

int echo_imu_calibrate(EchoImu *imu, unsigned flags, unsigned duration_ms,
                       EchoImuCalibrationProgress progress, void *user);
int echo_imu_save_calibration(const EchoImu *imu, const char *path);
int echo_imu_load_calibration(EchoImu *imu, const char *path);
void echo_imu_reset_calibration(EchoImu *imu);
void echo_imu_reset_pose(EchoImu *imu);
int echo_imu_set_axis_map(EchoImu *imu, const int8_t map[3],
                          const int8_t sign[3]);

const char *echo_imu_state_name(EchoImuState state);
const char *echo_imu_last_error(const EchoImu *imu);

/* Pure math helpers, exposed so the host unit test can exercise them without
 * opening I2C. */
void echo_imu_quaternion_normalize(double q[4]);
int echo_imu_quaternion_finite(const double q[4]);
void echo_imu_quaternion_to_euler(const double q[4], double *roll,
                                  double *pitch, double *yaw);
void echo_imu_euler_to_quaternion(double roll, double pitch, double yaw,
                                  double q[4]);
void echo_imu_madgwick_update(double q[4], const double gyro_rps[3],
                              const double accel_mps2[3], double dt,
                              double beta);

#ifdef __cplusplus
}
#endif
#endif
