/*
 * Echo Nano MPU6500 userspace driver: I2C transport, configuration, sampling
 * and pose integration. Calibration/file handling lives in echo_imu_cal.c;
 * quaternion math lives in echo_imu_math.c.
 */
#define _GNU_SOURCE
#include "echo_imu.h"
#include "echo_imu_internal.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/i2c-dev.h>
#include <linux/i2c.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#define MPU_REG_SMPLRT_DIV    0x19
#define MPU_REG_CONFIG        0x1A
#define MPU_REG_GYRO_CONFIG   0x1B
#define MPU_REG_ACCEL_CONFIG  0x1C
#define MPU_REG_ACCEL_CFG2    0x1D
#define MPU_REG_INT_PIN_CFG   0x37
#define MPU_REG_INT_ENABLE    0x38
#define MPU_REG_ACCEL_XOUT_H  0x3B
#define MPU_REG_PWR_MGMT_1    0x6B
#define MPU_REG_PWR_MGMT_2    0x6C
#define MPU_REG_WHO_AM_I      0x75

#define DEG_TO_RAD 0.017453292519943295
#define MPU6500_TEMP_SENSITIVITY 333.87
#define MPU6500_TEMP_OFFSET 21.0

void echo_imu_internal_set_error(EchoImu *imu, int error, const char *fmt, ...)
{
    if (!imu)
        return;
    imu->last_errno = error;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(imu->last_error, sizeof(imu->last_error), fmt, ap);
    va_end(ap);
}

uint64_t echo_imu_internal_realtime_ns(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_REALTIME, &ts) < 0)
        return 0;
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static uint64_t monotonic_ns(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) < 0)
        return 0;
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static void delay_ms(unsigned ms)
{
    struct timespec req;
    req.tv_sec = (time_t)(ms / 1000u);
    req.tv_nsec = (long)(ms % 1000u) * 1000000L;
    while (nanosleep(&req, &req) < 0 && errno == EINTR) {
    }
}

static int i2c_read_regs(EchoImu *imu, uint8_t reg, uint8_t *data, uint16_t len)
{
    struct i2c_msg messages[2] = {
        { .addr = imu->config.address, .flags = 0, .len = 1, .buf = &reg },
        { .addr = imu->config.address, .flags = I2C_M_RD, .len = len,
          .buf = data }
    };
    struct i2c_rdwr_ioctl_data transfer = { .msgs = messages, .nmsgs = 2 };
    int ret = ioctl(imu->fd, I2C_RDWR, &transfer);
    if (ret < 0)
        return -1;
    if (ret != 2) {
        errno = EIO;
        return -1;
    }
    return 0;
}

static int i2c_write_reg(EchoImu *imu, uint8_t reg, uint8_t value)
{
    uint8_t bytes[2] = { reg, value };
    struct i2c_msg message = {
        .addr = imu->config.address, .flags = 0, .len = sizeof(bytes),
        .buf = bytes
    };
    struct i2c_rdwr_ioctl_data transfer = { .msgs = &message, .nmsgs = 1 };
    int ret = ioctl(imu->fd, I2C_RDWR, &transfer);
    if (ret < 0)
        return -1;
    if (ret != 1) {
        errno = EIO;
        return -1;
    }
    return 0;
}

static int i2c_read_reg(EchoImu *imu, uint8_t reg, uint8_t *value)
{
    return i2c_read_regs(imu, reg, value, 1);
}

static int write_checked(EchoImu *imu, uint8_t reg, uint8_t value,
                         const char *name)
{
    if (i2c_write_reg(imu, reg, value) < 0) {
        int saved = errno;
        echo_imu_internal_set_error(imu, saved,
                                    "write %s (0x%02X=0x%02X) failed: %s",
                                    name, reg, value, strerror(saved));
        errno = saved;
        return -1;
    }
    return 0;
}

static int verify_reg(EchoImu *imu, uint8_t reg, uint8_t mask,
                      uint8_t expected, const char *name)
{
    uint8_t value = 0;
    if (i2c_read_reg(imu, reg, &value) < 0) {
        int saved = errno;
        echo_imu_internal_set_error(imu, saved, "read %s (0x%02X) failed: %s",
                                    name, reg, strerror(saved));
        errno = saved;
        return -1;
    }
    if ((value & mask) != expected) {
        echo_imu_internal_set_error(
            imu, EPROTO,
            "%s readback 0x%02X, expected 0x%02X under mask 0x%02X",
            name, value, expected, mask);
        errno = EPROTO;
        return -1;
    }
    return 0;
}

static double accel_lsb_per_g(EchoImuAccelRange range)
{
    switch (range) {
    case ECHO_IMU_ACCEL_4G: return 8192.0;
    case ECHO_IMU_ACCEL_8G: return 4096.0;
    case ECHO_IMU_ACCEL_16G: return 2048.0;
    case ECHO_IMU_ACCEL_2G:
    default: return 16384.0;
    }
}

static double gyro_lsb_per_dps(EchoImuGyroRange range)
{
    switch (range) {
    case ECHO_IMU_GYRO_500DPS: return 65.5;
    case ECHO_IMU_GYRO_1000DPS: return 32.8;
    case ECHO_IMU_GYRO_2000DPS: return 16.4;
    case ECHO_IMU_GYRO_250DPS:
    default: return 131.0;
    }
}

static uint8_t accel_fs_sel(EchoImuAccelRange range)
{
    switch (range) {
    case ECHO_IMU_ACCEL_4G: return 1;
    case ECHO_IMU_ACCEL_8G: return 2;
    case ECHO_IMU_ACCEL_16G: return 3;
    case ECHO_IMU_ACCEL_2G:
    default: return 0;
    }
}

static uint8_t gyro_fs_sel(EchoImuGyroRange range)
{
    switch (range) {
    case ECHO_IMU_GYRO_500DPS: return 1;
    case ECHO_IMU_GYRO_1000DPS: return 2;
    case ECHO_IMU_GYRO_2000DPS: return 3;
    case ECHO_IMU_GYRO_250DPS:
    default: return 0;
    }
}

static int sample_rate_divider(uint16_t requested, uint16_t *actual)
{
    if (requested < 4 || requested > 1000)
        return -1;
    unsigned divider = (1000u + requested / 2u) / requested;
    if (divider == 0)
        divider = 1;
    divider -= 1;
    if (divider > 255)
        divider = 255;
    *actual = (uint16_t)(1000u / (divider + 1u));
    return (int)divider;
}

static int axis_map_valid(const int8_t map[3], const int8_t sign[3])
{
    int seen[3] = { 0, 0, 0 };
    for (int i = 0; i < 3; i++) {
        if (map[i] < 0 || map[i] > 2 || seen[map[i]])
            return 0;
        seen[map[i]] = 1;
        if (sign[i] != 1 && sign[i] != -1)
            return 0;
    }
    return 1;
}

int echo_imu_default_config(EchoImuConfig *config)
{
    if (!config) {
        errno = EINVAL;
        return -1;
    }
    memset(config, 0, sizeof(*config));
    config->i2c_device = ECHO_IMU_DEFAULT_I2C_DEVICE;
    config->address = ECHO_IMU_DEFAULT_ADDRESS;
    config->accel_range = ECHO_IMU_ACCEL_2G;
    config->gyro_range = ECHO_IMU_GYRO_250DPS;
    config->dlpf = ECHO_IMU_DLPF_CFG_3;
    config->sample_rate_hz = 100;
    config->enable_data_ready_int = 0;
    config->axis_map[0] = 0;
    config->axis_map[1] = 1;
    config->axis_map[2] = 2;
    config->axis_sign[0] = 1;
    config->axis_sign[1] = 1;
    config->axis_sign[2] = 1;
    config->madgwick_beta = 0.1;
    config->calibration_path = NULL;
    return 0;
}

static void reset_pose_state(EchoImu *imu)
{
    memset(&imu->pose, 0, sizeof(imu->pose));
    imu->pose.quaternion[0] = 1.0;
    imu->pose.valid = 0;
    imu->pose_initialized = 0;
    imu->last_dt_s = 0.0;
}

void echo_imu_reset_pose(EchoImu *imu)
{
    if (!imu)
        return;
    reset_pose_state(imu);
}

void echo_imu_reset_calibration(EchoImu *imu)
{
    if (!imu)
        return;
    memset(&imu->cal, 0, sizeof(imu->cal));
    imu->cal.version = 1;
    imu->cal.accel_scale[0] = 1.0;
    imu->cal.accel_scale[1] = 1.0;
    imu->cal.accel_scale[2] = 1.0;
    imu->cal.gravity_reference_mps2 = ECHO_IMU_GRAVITY_MPS2;
    reset_pose_state(imu);
}

int echo_imu_set_axis_map(EchoImu *imu, const int8_t map[3],
                          const int8_t sign[3])
{
    if (!imu || !map || !sign || !axis_map_valid(map, sign)) {
        errno = EINVAL;
        return -1;
    }
    int changed = memcmp(imu->config.axis_map, map, sizeof(imu->config.axis_map)) ||
                  memcmp(imu->config.axis_sign, sign, sizeof(imu->config.axis_sign));
    memcpy(imu->config.axis_map, map, sizeof(imu->config.axis_map));
    memcpy(imu->config.axis_sign, sign, sizeof(imu->config.axis_sign));
    if (changed) {
        /* Biases/scales are expressed in output axes, so a remap invalidates
         * them. The caller must recalibrate. */
        echo_imu_reset_calibration(imu);
    }
    return 0;
}

int echo_imu_init(EchoImu *imu, const EchoImuConfig *config)
{
    if (!imu) {
        errno = EINVAL;
        return -1;
    }

    memset(imu, 0, sizeof(*imu));
    imu->fd = -1;
    imu->state = ECHO_IMU_STATE_CLOSED;
    echo_imu_reset_calibration(imu);

    EchoImuConfig cfg;
    if (config)
        cfg = *config;
    else
        echo_imu_default_config(&cfg);

    if (!cfg.i2c_device)
        cfg.i2c_device = ECHO_IMU_DEFAULT_I2C_DEVICE;
    if (cfg.address == 0)
        cfg.address = ECHO_IMU_DEFAULT_ADDRESS;
    if (cfg.accel_range == 0)
        cfg.accel_range = ECHO_IMU_ACCEL_2G;
    if (cfg.gyro_range == 0)
        cfg.gyro_range = ECHO_IMU_GYRO_250DPS;
    if (cfg.sample_rate_hz == 0)
        cfg.sample_rate_hz = 100;
    if (cfg.madgwick_beta == 0.0)
        cfg.madgwick_beta = 0.1;
    if (cfg.axis_map[0] == 0 && cfg.axis_map[1] == 0 &&
        cfg.axis_map[2] == 0 &&
        cfg.axis_sign[0] == 0 && cfg.axis_sign[1] == 0 &&
        cfg.axis_sign[2] == 0) {
        cfg.axis_map[0] = 0;
        cfg.axis_map[1] = 1;
        cfg.axis_map[2] = 2;
        cfg.axis_sign[0] = cfg.axis_sign[1] = cfg.axis_sign[2] = 1;
    }
    if (cfg.axis_sign[0] == 0 && cfg.axis_sign[1] == 0 &&
        cfg.axis_sign[2] == 0)
        cfg.axis_sign[0] = cfg.axis_sign[1] = cfg.axis_sign[2] = 1;

    if (cfg.address > 0x7f ||
        (cfg.accel_range != ECHO_IMU_ACCEL_2G &&
         cfg.accel_range != ECHO_IMU_ACCEL_4G &&
         cfg.accel_range != ECHO_IMU_ACCEL_8G &&
         cfg.accel_range != ECHO_IMU_ACCEL_16G) ||
        (cfg.gyro_range != ECHO_IMU_GYRO_250DPS &&
         cfg.gyro_range != ECHO_IMU_GYRO_500DPS &&
         cfg.gyro_range != ECHO_IMU_GYRO_1000DPS &&
         cfg.gyro_range != ECHO_IMU_GYRO_2000DPS) ||
        cfg.dlpf < ECHO_IMU_DLPF_CFG_0 || cfg.dlpf > ECHO_IMU_DLPF_CFG_7 ||
        cfg.sample_rate_hz < 4 || cfg.sample_rate_hz > 1000 ||
        !axis_map_valid(cfg.axis_map, cfg.axis_sign) ||
        !isfinite(cfg.madgwick_beta) || cfg.madgwick_beta < 0.0 ||
        cfg.madgwick_beta > 5.0) {
        errno = EINVAL;
        echo_imu_internal_set_error(imu, EINVAL, "invalid IMU configuration");
        return -1;
    }

    uint16_t actual_rate = 0;
    int divider = sample_rate_divider(cfg.sample_rate_hz, &actual_rate);
    if (divider < 0) {
        errno = EINVAL;
        echo_imu_internal_set_error(imu, EINVAL, "invalid sample rate %u Hz",
                                    cfg.sample_rate_hz);
        return -1;
    }
    cfg.sample_rate_hz = actual_rate;
    imu->config = cfg;
    imu->accel_lsb_per_g = accel_lsb_per_g(cfg.accel_range);
    imu->gyro_lsb_per_dps = gyro_lsb_per_dps(cfg.gyro_range);

    imu->fd = open(cfg.i2c_device, O_RDWR | O_CLOEXEC);
    if (imu->fd < 0) {
        int saved = errno;
        echo_imu_internal_set_error(imu, saved, "open %s failed: %s",
                                    cfg.i2c_device, strerror(saved));
        imu->state = ECHO_IMU_STATE_ERROR;
        errno = saved;
        return -1;
    }

    unsigned long funcs = 0;
    if (ioctl(imu->fd, I2C_FUNCS, &funcs) < 0 || !(funcs & I2C_FUNC_I2C)) {
        int saved = errno ? errno : EOPNOTSUPP;
        echo_imu_internal_set_error(imu, saved,
                                    "%s does not support I2C_RDWR: %s",
                                    cfg.i2c_device, strerror(saved));
        goto fail;
    }

    uint8_t who = 0;
    if (i2c_read_reg(imu, MPU_REG_WHO_AM_I, &who) < 0) {
        int saved = errno;
        echo_imu_internal_set_error(imu, saved, "WHO_AM_I read failed: %s",
                                    strerror(saved));
        goto fail;
    }
    if (who != ECHO_IMU_WHO_AM_I_MPU6500) {
        echo_imu_internal_set_error(
            imu, ENODEV,
            "WHO_AM_I=0x%02X at %s address 0x%02X, expected 0x%02X",
            who, cfg.i2c_device, cfg.address, ECHO_IMU_WHO_AM_I_MPU6500);
        errno = ENODEV;
        goto fail;
    }
    imu->who_am_i = who;

    if (write_checked(imu, MPU_REG_PWR_MGMT_1, 0x80, "PWR_MGMT_1 reset") < 0)
        goto fail;
    delay_ms(100);
    if (write_checked(imu, MPU_REG_PWR_MGMT_1, 0x01, "PWR_MGMT_1 wake") < 0)
        goto fail;
    delay_ms(50);
    if (write_checked(imu, MPU_REG_PWR_MGMT_2, 0x00, "PWR_MGMT_2") < 0)
        goto fail;
    if (write_checked(imu, MPU_REG_CONFIG, (uint8_t)cfg.dlpf,
                      "CONFIG/DLPF") < 0)
        goto fail;
    if (write_checked(imu, MPU_REG_SMPLRT_DIV, (uint8_t)divider,
                      "SMPLRT_DIV") < 0)
        goto fail;
    if (write_checked(imu, MPU_REG_GYRO_CONFIG,
                      (uint8_t)(gyro_fs_sel(cfg.gyro_range) << 3),
                      "GYRO_CONFIG") < 0)
        goto fail;
    if (write_checked(imu, MPU_REG_ACCEL_CONFIG,
                      (uint8_t)(accel_fs_sel(cfg.accel_range) << 3),
                      "ACCEL_CONFIG") < 0)
        goto fail;
    if (write_checked(imu, MPU_REG_ACCEL_CFG2, (uint8_t)cfg.dlpf,
                      "ACCEL_CONFIG2") < 0)
        goto fail;

    if (cfg.enable_data_ready_int) {
        if (write_checked(imu, MPU_REG_INT_PIN_CFG, 0x00, "INT_PIN_CFG") < 0)
            goto fail;
        if (write_checked(imu, MPU_REG_INT_ENABLE, 0x01, "INT_ENABLE") < 0)
            goto fail;
    }
    delay_ms(50);

    if (verify_reg(imu, MPU_REG_SMPLRT_DIV, 0xFF, (uint8_t)divider,
                   "SMPLRT_DIV") < 0 ||
        verify_reg(imu, MPU_REG_CONFIG, 0x07, (uint8_t)cfg.dlpf,
                   "CONFIG") < 0 ||
        verify_reg(imu, MPU_REG_GYRO_CONFIG, 0x18,
                   (uint8_t)(gyro_fs_sel(cfg.gyro_range) << 3),
                   "GYRO_CONFIG") < 0 ||
        verify_reg(imu, MPU_REG_ACCEL_CONFIG, 0x18,
                   (uint8_t)(accel_fs_sel(cfg.accel_range) << 3),
                   "ACCEL_CONFIG") < 0 ||
        verify_reg(imu, MPU_REG_ACCEL_CFG2, 0x0F, (uint8_t)cfg.dlpf,
                   "ACCEL_CONFIG2") < 0 ||
        verify_reg(imu, MPU_REG_PWR_MGMT_2, 0x3F, 0x00, "PWR_MGMT_2") < 0 ||
        verify_reg(imu, MPU_REG_PWR_MGMT_1, 0x4F, 0x01, "PWR_MGMT_1") < 0 ||
        (cfg.enable_data_ready_int &&
         verify_reg(imu, MPU_REG_INT_ENABLE, 0x01, 0x01, "INT_ENABLE") < 0))
        goto fail;

    if (i2c_read_reg(imu, MPU_REG_WHO_AM_I, &who) < 0 ||
        who != ECHO_IMU_WHO_AM_I_MPU6500) {
        int saved = errno ? errno : ENODEV;
        echo_imu_internal_set_error(imu, saved,
                                    "WHO_AM_I changed after configuration");
        errno = saved;
        goto fail;
    }

    if (cfg.calibration_path && cfg.calibration_path[0]) {
        if (echo_imu_load_calibration(imu, cfg.calibration_path) < 0 &&
            errno != ENOENT) {
            /* Non-fatal: keep the load error for diagnostics, use defaults. */
            imu->state = ECHO_IMU_STATE_READY;
        }
    }

    imu->state = ECHO_IMU_STATE_READY;
    imu->reads_ok = 0;
    imu->reads_failed = 0;
    imu->consecutive_failures = 0;
    imu->dropped_samples = 0;
    imu->last_timestamp_ns = 0;
    reset_pose_state(imu);
    return 0;

fail:
    {
        int saved = errno ? errno : EIO;
        if (imu->fd >= 0)
            close(imu->fd);
        imu->fd = -1;
        imu->state = ECHO_IMU_STATE_ERROR;
        if (!imu->last_error[0])
            echo_imu_internal_set_error(imu, saved,
                                        "initialisation failed: %s",
                                        strerror(saved));
        errno = saved;
        return -1;
    }
}

void echo_imu_deinit(EchoImu *imu)
{
    if (!imu)
        return;
    if (imu->fd >= 0)
        close(imu->fd);
    imu->fd = -1;
    imu->state = ECHO_IMU_STATE_CLOSED;
    imu->pose_initialized = 0;
    imu->pose.valid = 0;
}

void echo_imu_internal_raw_to_accel(const EchoImu *imu,
                                    const EchoImuRawSample *raw,
                                    double out_mps2[3])
{
    for (int i = 0; i < 3; i++) {
        int src = imu->config.axis_map[i];
        out_mps2[i] = (double)imu->config.axis_sign[i] *
                      (double)raw->accel[src] *
                      ECHO_IMU_GRAVITY_MPS2 / imu->accel_lsb_per_g;
    }
}

void echo_imu_internal_raw_to_gyro(const EchoImu *imu,
                                   const EchoImuRawSample *raw,
                                   double out_rps[3])
{
    for (int i = 0; i < 3; i++) {
        int src = imu->config.axis_map[i];
        out_rps[i] = (double)imu->config.axis_sign[i] *
                     (double)raw->gyro[src] /
                     imu->gyro_lsb_per_dps * DEG_TO_RAD;
    }
}

void echo_imu_internal_apply_calibration(const EchoImu *imu,
                                         double accel_mps2[3],
                                         double gyro_rps[3])
{
    for (int i = 0; i < 3; i++) {
        double bias = imu->cal.accel_bias_mps2[i];
        double scale = imu->cal.accel_scale[i];
        if (!isfinite(bias))
            bias = 0.0;
        if (!isfinite(scale) || scale < 0.1 || scale > 10.0)
            scale = 1.0;
        if (imu->cal.accel_valid)
            accel_mps2[i] = (accel_mps2[i] - bias) * scale;
        else
            accel_mps2[i] -= bias;

        double gbias = imu->cal.gyro_bias_rps[i];
        if (!isfinite(gbias))
            gbias = 0.0;
        if (imu->cal.gyro_valid)
            gyro_rps[i] -= gbias;
    }
}

static int16_t be16(const uint8_t *p)
{
    return (int16_t)((uint16_t)p[0] << 8 | (uint16_t)p[1]);
}

int echo_imu_read_raw(EchoImu *imu, EchoImuRawSample *raw)
{
    if (!imu || !raw) {
        errno = EINVAL;
        return -1;
    }
    if (imu->fd < 0 || imu->state == ECHO_IMU_STATE_CLOSED) {
        errno = ENODEV;
        return -1;
    }

    uint8_t bytes[14];
    if (i2c_read_regs(imu, MPU_REG_ACCEL_XOUT_H, bytes, sizeof(bytes)) < 0) {
        int saved = errno;
        imu->reads_failed++;
        if (imu->consecutive_failures < UINT32_MAX)
            imu->consecutive_failures++;
        if (imu->consecutive_failures >= 3)
            imu->state = ECHO_IMU_STATE_ERROR;
        echo_imu_internal_set_error(
            imu, saved, "burst read at 0x%02X failed (%u consecutive): %s",
            MPU_REG_ACCEL_XOUT_H, imu->consecutive_failures, strerror(saved));
        errno = saved;
        return -1;
    }

    raw->accel[0] = be16(&bytes[0]);
    raw->accel[1] = be16(&bytes[2]);
    raw->accel[2] = be16(&bytes[4]);
    raw->temperature = be16(&bytes[6]);
    raw->gyro[0] = be16(&bytes[8]);
    raw->gyro[1] = be16(&bytes[10]);
    raw->gyro[2] = be16(&bytes[12]);
    raw->timestamp_ns = monotonic_ns();

    if (imu->last_timestamp_ns && raw->timestamp_ns > imu->last_timestamp_ns &&
        imu->config.sample_rate_hz) {
        double period_ns = 1e9 / (double)imu->config.sample_rate_hz;
        uint64_t delta = raw->timestamp_ns - imu->last_timestamp_ns;
        if ((double)delta > period_ns * 2.5) {
            uint64_t missed = (uint64_t)((double)delta / period_ns + 0.5);
            if (missed > 0)
                imu->dropped_samples += missed - 1;
        }
    }
    imu->last_timestamp_ns = raw->timestamp_ns;
    imu->reads_ok++;
    imu->consecutive_failures = 0;
    if (imu->state == ECHO_IMU_STATE_ERROR)
        imu->state = ECHO_IMU_STATE_READY;
    return 0;
}

int echo_imu_update_pose(EchoImu *imu, const EchoImuSample *sample,
                         EchoImuPose *pose)
{
    if (!imu || !sample || !pose || !sample->valid) {
        errno = EINVAL;
        return -1;
    }

    if (!imu->pose_initialized) {
        double ax = sample->accel_mps2[0];
        double ay = sample->accel_mps2[1];
        double az = sample->accel_mps2[2];
        double n = sqrt(ax * ax + ay * ay + az * az);
        if (!isfinite(n) || n < 0.5) {
            errno = ENODATA;
            return -1;
        }
        double roll = atan2(ay, az);
        double pitch = atan2(-ax, sqrt(ay * ay + az * az));
        echo_imu_euler_to_quaternion(roll, pitch, 0.0, imu->pose.quaternion);
        imu->pose.timestamp_ns = sample->timestamp_ns;
        imu->pose_initialized = 1;
    } else {
        double nominal = 1.0 / (double)imu->config.sample_rate_hz;
        double dt = nominal;
        uint64_t previous = imu->pose.timestamp_ns;
        if (previous && sample->timestamp_ns > previous)
            dt = (double)(sample->timestamp_ns - previous) / 1e9;
        if (!isfinite(dt) || dt <= 0.0 || dt > 0.5)
            dt = nominal;
        if (dt < 1e-5)
            dt = 1e-5;
        imu->last_dt_s = dt;
        echo_imu_madgwick_update(imu->pose.quaternion, sample->gyro_rps,
                                 sample->accel_mps2, dt,
                                 imu->config.madgwick_beta);
        imu->pose.timestamp_ns = sample->timestamp_ns;
    }

    echo_imu_quaternion_normalize(imu->pose.quaternion);
    echo_imu_quaternion_to_euler(imu->pose.quaternion, &imu->pose.roll_rad,
                                 &imu->pose.pitch_rad, &imu->pose.yaw_rad);
    imu->pose.valid = echo_imu_quaternion_finite(imu->pose.quaternion);
    *pose = imu->pose;
    if (!pose->valid) {
        errno = EDOM;
        return -1;
    }
    return 0;
}

int echo_imu_read(EchoImu *imu, EchoImuSample *sample)
{
    if (!imu || !sample) {
        errno = EINVAL;
        return -1;
    }

    EchoImuRawSample raw;
    if (echo_imu_read_raw(imu, &raw) < 0) {
        memset(sample, 0, sizeof(*sample));
        sample->valid = 0;
        return -1;
    }

    memset(sample, 0, sizeof(*sample));
    sample->raw = raw;
    sample->timestamp_ns = raw.timestamp_ns;
    echo_imu_internal_raw_to_accel(imu, &raw, sample->accel_mps2);
    echo_imu_internal_raw_to_gyro(imu, &raw, sample->gyro_rps);
    echo_imu_internal_apply_calibration(imu, sample->accel_mps2,
                                         sample->gyro_rps);
    sample->temperature_c =
        (double)raw.temperature / MPU6500_TEMP_SENSITIVITY +
        MPU6500_TEMP_OFFSET;

    double anorm = sqrt(sample->accel_mps2[0] * sample->accel_mps2[0] +
                        sample->accel_mps2[1] * sample->accel_mps2[1] +
                        sample->accel_mps2[2] * sample->accel_mps2[2]);
    double gnorm = sqrt(sample->gyro_rps[0] * sample->gyro_rps[0] +
                        sample->gyro_rps[1] * sample->gyro_rps[1] +
                        sample->gyro_rps[2] * sample->gyro_rps[2]);
    sample->valid =
        isfinite(anorm) && isfinite(gnorm) &&
        isfinite(sample->temperature_c) &&
        anorm >= 0.5 && anorm <= 4.0 * ECHO_IMU_GRAVITY_MPS2 &&
        gnorm <= 40.0 &&
        sample->temperature_c >= -40.0 && sample->temperature_c <= 125.0;

    if (sample->valid) {
        EchoImuPose pose;
        if (echo_imu_update_pose(imu, sample, &pose) == 0)
            sample->pose = pose;
        else {
            sample->pose = imu->pose;
            sample->pose.valid = 0;
        }
    } else {
        sample->pose = imu->pose;
        sample->pose.valid = 0;
        imu->last_dt_s = 0.0;
    }
    return 0;
}

int echo_imu_get_pose(const EchoImu *imu, EchoImuPose *pose)
{
    if (!imu || !pose) {
        errno = EINVAL;
        return -1;
    }
    *pose = imu->pose;
    if (!pose->valid) {
        errno = ENODATA;
        return -1;
    }
    return 0;
}

int echo_imu_get_status(const EchoImu *imu, EchoImuStatus *status)
{
    if (!imu || !status) {
        errno = EINVAL;
        return -1;
    }
    memset(status, 0, sizeof(*status));
    status->state = imu->state;
    status->who_am_i = imu->who_am_i;
    status->last_errno = imu->last_errno;
    status->sample_rate_hz = imu->config.sample_rate_hz;
    status->accel_range = imu->config.accel_range;
    status->gyro_range = imu->config.gyro_range;
    status->dlpf = imu->config.dlpf;
    status->reads_ok = imu->reads_ok;
    status->reads_failed = imu->reads_failed;
    status->consecutive_failures = imu->consecutive_failures;
    status->dropped_samples = imu->dropped_samples;
    status->last_sample_ns = imu->last_timestamp_ns;
    status->last_dt_s = imu->last_dt_s;
    status->calibration = imu->cal;
    status->pose_valid = imu->pose.valid ? 1 : 0;
    memcpy(status->last_error, imu->last_error, sizeof(status->last_error));
    return 0;
}

const char *echo_imu_state_name(EchoImuState state)
{
    switch (state) {
    case ECHO_IMU_STATE_CLOSED: return "closed";
    case ECHO_IMU_STATE_READY: return "ready";
    case ECHO_IMU_STATE_ERROR: return "error";
    default: return "unknown";
    }
}

const char *echo_imu_last_error(const EchoImu *imu)
{
    if (imu && imu->last_error[0])
        return imu->last_error;
    return "no error";
}
