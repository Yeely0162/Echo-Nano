/*
 * MPU6500 calibration and calibration-file handling for the Echo Nano IMU
 * driver. Calibration math works in the configured output frame (after the
 * axis map), which is also the frame used by the public sample API.
 */
#define _GNU_SOURCE
#include "echo_imu.h"
#include "echo_imu_internal.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

#define FNV_OFFSET 14695981039346656037ULL
#define FNV_PRIME 1099511628211ULL

typedef struct {
    double sum[3];
    double sumsq[3];
    uint32_t n;
} Stats3;

static uint64_t monotonic_ns(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) < 0)
        return 0;
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static void sleep_until_ns(uint64_t deadline)
{
    struct timespec ts;
    ts.tv_sec = (time_t)(deadline / 1000000000ULL);
    ts.tv_nsec = (long)(deadline % 1000000000ULL);
    while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL) == EINTR) {
    }
}

static void stats_add(Stats3 *stats, const double v[3])
{
    if (!isfinite(v[0]) || !isfinite(v[1]) || !isfinite(v[2]))
        return;
    for (int i = 0; i < 3; i++) {
        stats->sum[i] += v[i];
        stats->sumsq[i] += v[i] * v[i];
    }
    stats->n++;
}

static void stats_finalize(const Stats3 *stats, double mean[3],
                           double stddev[3])
{
    if (stats->n == 0) {
        mean[0] = mean[1] = mean[2] = 0.0;
        stddev[0] = stddev[1] = stddev[2] = 0.0;
        return;
    }
    for (int i = 0; i < 3; i++) {
        mean[i] = stats->sum[i] / (double)stats->n;
        double var = stats->sumsq[i] / (double)stats->n - mean[i] * mean[i];
        if (var < 0.0)
            var = 0.0;
        stddev[i] = sqrt(var);
    }
}

static double norm3(const double v[3])
{
    return sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
}

static double max3(const double v[3])
{
    double m = v[0];
    if (v[1] > m) m = v[1];
    if (v[2] > m) m = v[2];
    return m;
}

static int report(EchoImuCalibrationProgress progress, void *user,
                  const char *fmt, ...)
{
    if (!progress)
        return 0;
    char message[192];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(message, sizeof(message), fmt, ap);
    va_end(ap);
    return progress(message, user);
}

static int collect_block(EchoImu *imu, unsigned duration_ms, const char *label,
                         Stats3 *acc, Stats3 *gyro,
                         EchoImuCalibrationProgress progress, void *user)
{
    unsigned rate = imu->config.sample_rate_hz ? imu->config.sample_rate_hz : 100;
    uint64_t period = 1000000000ULL / rate;
    uint64_t start = monotonic_ns();
    uint64_t end = start + (uint64_t)duration_ms * 1000000ULL;
    uint64_t next = start;
    uint64_t last_report = start;

    memset(acc, 0, sizeof(*acc));
    memset(gyro, 0, sizeof(*gyro));

    while (monotonic_ns() < end) {
        EchoImuRawSample raw;
        if (echo_imu_read_raw(imu, &raw) < 0)
            return -1;

        double a[3], g[3];
        echo_imu_internal_raw_to_accel(imu, &raw, a);
        echo_imu_internal_raw_to_gyro(imu, &raw, g);
        stats_add(acc, a);
        stats_add(gyro, g);

        uint64_t now = monotonic_ns();
        if (now - last_report >= 250000000ULL) {
            unsigned remaining = now < end ? (unsigned)((end - now) / 1000000ULL) : 0;
            if (report(progress, user, "%s: %u samples, %u ms remaining",
                       label, acc->n, remaining) != 0) {
                errno = ECANCELED;
                echo_imu_internal_set_error(imu, ECANCELED,
                                            "%s cancelled by caller", label);
                return -1;
            }
            last_report = now;
        }

        next += period;
        if (next <= now)
            next = now + period;
        sleep_until_ns(next);
    }

    if (acc->n < 10) {
        errno = EBUSY;
        echo_imu_internal_set_error(imu, EBUSY,
                                    "%s collected only %u samples", label,
                                    acc->n);
        return -1;
    }
    return 0;
}

static int calibrate_gyro(EchoImu *imu, unsigned duration_ms,
                          EchoImuCalibrationProgress progress, void *user)
{
    Stats3 acc_stats, gyro_stats;
    if (collect_block(imu, duration_ms, "gyro bias", &acc_stats, &gyro_stats,
                      progress, user) < 0)
        return -1;

    double am[3], as[3], gm[3], gs[3];
    stats_finalize(&acc_stats, am, as);
    stats_finalize(&gyro_stats, gm, gs);
    double anorm = norm3(am);
    double gyro_stddev = max3(gs);
    double bias_norm = norm3(gm);

    if (gyro_stddev > 0.05) {
        errno = EBUSY;
        echo_imu_internal_set_error(
            imu, EBUSY,
            "gyro calibration rejected: motion/noise stddev %.4f rad/s "
            "(limit 0.05); keep the device still",
            gyro_stddev);
        return -1;
    }
    if (anorm < 0.5 * ECHO_IMU_GRAVITY_MPS2 ||
        anorm > 2.0 * ECHO_IMU_GRAVITY_MPS2) {
        errno = EBUSY;
        echo_imu_internal_set_error(
            imu, EBUSY,
            "gyro calibration rejected: accelerometer norm %.2f m/s2",
            anorm);
        return -1;
    }
    if (bias_norm > 0.5) {
        errno = ERANGE;
        echo_imu_internal_set_error(
            imu, ERANGE,
            "gyro calibration rejected: bias %.3f rad/s is implausible",
            bias_norm);
        return -1;
    }

    for (int i = 0; i < 3; i++)
        imu->cal.gyro_bias_rps[i] = gm[i];
    imu->cal.gyro_samples = gyro_stats.n;
    imu->cal.gyro_valid = 1;
    report(progress, user,
           "gyro bias: x=%.4f y=%.4f z=%.4f rad/s (%.2f %.2f %.2f deg/s), "
           "%u samples",
           gm[0], gm[1], gm[2], gm[0] * 57.29577951308232,
           gm[1] * 57.29577951308232, gm[2] * 57.29577951308232,
           gyro_stats.n);
    return 0;
}

static int calibrate_accel_static(EchoImu *imu, unsigned duration_ms,
                                  EchoImuCalibrationProgress progress,
                                  void *user)
{
    Stats3 acc_stats, gyro_stats;
    if (collect_block(imu, duration_ms, "accelerometer", &acc_stats,
                      &gyro_stats, progress, user) < 0)
        return -1;

    double am[3], as[3];
    stats_finalize(&acc_stats, am, as);
    double anorm = norm3(am);
    double accel_stddev = max3(as);

    if (accel_stddev > 0.5) {
        errno = EBUSY;
        echo_imu_internal_set_error(
            imu, EBUSY,
            "accelerometer calibration rejected: motion stddev %.3f m/s2 "
            "(limit 0.5)",
            accel_stddev);
        return -1;
    }
    if (anorm < 0.8 * ECHO_IMU_GRAVITY_MPS2 ||
        anorm > 1.2 * ECHO_IMU_GRAVITY_MPS2) {
        errno = ERANGE;
        echo_imu_internal_set_error(
            imu, ERANGE,
            "accelerometer calibration rejected: gravity norm %.3f m/s2",
            anorm);
        return -1;
    }

    int dominant = 0;
    if (fabs(am[1]) > fabs(am[dominant])) dominant = 1;
    if (fabs(am[2]) > fabs(am[dominant])) dominant = 2;
    int level = fabs(am[dominant]) > 0.9 * ECHO_IMU_GRAVITY_MPS2;
    for (int i = 0; i < 3; i++) {
        if (i != dominant && fabs(am[i]) > 0.25 * ECHO_IMU_GRAVITY_MPS2)
            level = 0;
    }

    double scale = ECHO_IMU_GRAVITY_MPS2 / anorm;
    for (int i = 0; i < 3; i++) {
        imu->cal.accel_bias_mps2[i] = (level && i != dominant) ? am[i] : 0.0;
        imu->cal.accel_scale[i] = scale;
    }
    imu->cal.gravity_reference_mps2 = anorm;
    imu->cal.accel_samples = acc_stats.n;
    imu->cal.accel_valid = 1;
    imu->cal.accel_six_position = 0;

    report(progress, user,
           "accelerometer: |g|=%.4f m/s2 scale=%.5f; %s (dominant %c, "
           "mean %.3f %.3f %.3f)",
           anorm, scale,
           level ? "level pose, per-axis bias applied"
                 : "not level, scale calibrated only",
           dominant == 0 ? 'X' : (dominant == 1 ? 'Y' : 'Z'),
           am[0], am[1], am[2]);
    return 0;
}

static int calibrate_accel_six(EchoImu *imu, unsigned per_pose_ms,
                               EchoImuCalibrationProgress progress, void *user)
{
    static const char *faces[6] = {
        "+X up", "-X up", "+Y up", "-Y up", "+Z up", "-Z up"
    };
    double means[6][3];
    uint32_t total_samples = 0;

    if (!progress) {
        errno = EINVAL;
        echo_imu_internal_set_error(
            imu, EINVAL,
            "six-position calibration requires a progress callback");
        return -1;
    }

    for (int face = 0; face < 6; face++) {
        if (report(progress, user,
                   "Place the sensor with %s, then press Enter "
                   "(Ctrl-D aborts)",
                   faces[face]) != 0) {
            errno = ECANCELED;
            echo_imu_internal_set_error(imu, ECANCELED,
                                        "six-position calibration cancelled");
            return -1;
        }

        Stats3 acc_stats, gyro_stats;
        char label[64];
        snprintf(label, sizeof(label), "six-position %s", faces[face]);
        if (collect_block(imu, per_pose_ms, label, &acc_stats, &gyro_stats,
                          progress, user) < 0)
            return -1;

        double mean[3], stddev[3];
        stats_finalize(&acc_stats, mean, stddev);
        double anorm = norm3(mean);
        if (max3(stddev) > 0.5) {
            errno = EBUSY;
            echo_imu_internal_set_error(
                imu, EBUSY,
                "%s rejected: motion stddev %.3f m/s2 (limit 0.5)",
                faces[face], max3(stddev));
            return -1;
        }
        if (anorm < 0.5 * ECHO_IMU_GRAVITY_MPS2 ||
            anorm > 1.5 * ECHO_IMU_GRAVITY_MPS2) {
            errno = ERANGE;
            echo_imu_internal_set_error(
                imu, ERANGE, "%s rejected: gravity norm %.3f m/s2",
                faces[face], anorm);
            return -1;
        }
        memcpy(means[face], mean, sizeof(mean));
        total_samples += acc_stats.n;
        report(progress, user, "%s: mean %.3f %.3f %.3f m/s2",
               faces[face], mean[0], mean[1], mean[2]);
    }

    double bias[3], scale[3];
    for (int axis = 0; axis < 3; axis++) {
        const double *plus = means[axis * 2];
        const double *minus = means[axis * 2 + 1];
        double span = plus[axis] - minus[axis];
        double abs_span = fabs(span);
        if (abs_span < 1.5 * ECHO_IMU_GRAVITY_MPS2 ||
            abs_span > 2.5 * ECHO_IMU_GRAVITY_MPS2) {
            errno = ERANGE;
            echo_imu_internal_set_error(
                imu, ERANGE,
                "six-position %c span %.3f m/s2 is outside 1.5..2.5 g",
                axis == 0 ? 'X' : (axis == 1 ? 'Y' : 'Z'), abs_span);
            return -1;
        }
        bias[axis] = (plus[axis] + minus[axis]) * 0.5;
        scale[axis] = 2.0 * ECHO_IMU_GRAVITY_MPS2 / abs_span;
        if (scale[axis] < 0.7 || scale[axis] > 1.3) {
            errno = ERANGE;
            echo_imu_internal_set_error(
                imu, ERANGE,
                "six-position %c scale %.4f is outside 0.7..1.3",
                axis == 0 ? 'X' : (axis == 1 ? 'Y' : 'Z'), scale[axis]);
            return -1;
        }
    }

    for (int i = 0; i < 3; i++) {
        imu->cal.accel_bias_mps2[i] = bias[i];
        imu->cal.accel_scale[i] = scale[i];
    }
    imu->cal.gravity_reference_mps2 = ECHO_IMU_GRAVITY_MPS2;
    imu->cal.accel_samples = total_samples;
    imu->cal.accel_valid = 1;
    imu->cal.accel_six_position = 1;
    report(progress, user,
           "six-position result: bias %.4f %.4f %.4f m/s2, "
           "scale %.5f %.5f %.5f",
           bias[0], bias[1], bias[2], scale[0], scale[1], scale[2]);
    return 0;
}

int echo_imu_calibrate(EchoImu *imu, unsigned flags, unsigned duration_ms,
                       EchoImuCalibrationProgress progress, void *user)
{
    if (!imu || imu->fd < 0 || imu->state == ECHO_IMU_STATE_CLOSED) {
        errno = EINVAL;
        return -1;
    }
    if (flags & ~(unsigned)(ECHO_IMU_CAL_GYRO | ECHO_IMU_CAL_ACCEL |
                            ECHO_IMU_CAL_ACCEL_SIX)) {
        errno = EINVAL;
        return -1;
    }
    if (flags & ECHO_IMU_CAL_ACCEL_SIX)
        flags |= ECHO_IMU_CAL_ACCEL;
    if (!(flags & (ECHO_IMU_CAL_GYRO | ECHO_IMU_CAL_ACCEL))) {
        errno = EINVAL;
        return -1;
    }
    if ((flags & ECHO_IMU_CAL_ACCEL_SIX) && !progress) {
        errno = EINVAL;
        echo_imu_internal_set_error(
            imu, EINVAL,
            "six-position calibration requires a progress callback");
        return -1;
    }

    unsigned default_ms = (flags & ECHO_IMU_CAL_ACCEL_SIX) ? 1500 : 2000;
    if (duration_ms == 0)
        duration_ms = default_ms;
    if (duration_ms < 200)
        duration_ms = 200;

    EchoImuCalibration original = imu->cal;
    if (flags & ECHO_IMU_CAL_GYRO) {
        if (calibrate_gyro(imu, duration_ms, progress, user) < 0)
            goto rollback;
    }
    if (flags & ECHO_IMU_CAL_ACCEL_SIX) {
        if (calibrate_accel_six(imu, duration_ms, progress, user) < 0)
            goto rollback;
    } else if (flags & ECHO_IMU_CAL_ACCEL) {
        if (calibrate_accel_static(imu, duration_ms, progress, user) < 0)
            goto rollback;
    }

    imu->cal.version = 1;
    imu->cal.saved_unix_ns = echo_imu_internal_realtime_ns();
    echo_imu_reset_pose(imu);
    report(progress, user, "calibration complete; save it explicitly");
    return 0;

rollback:
    {
        int saved = errno;
        imu->cal = original;
        echo_imu_reset_pose(imu);
        errno = saved;
        return -1;
    }
}

int echo_imu_internal_validate_calibration(const EchoImuCalibration *cal)
{
    if (!cal || cal->version != 1)
        return 0;
    if (cal->gyro_valid > 1 || cal->accel_valid > 1 ||
        cal->accel_six_position > 1)
        return 0;
    if (cal->accel_six_position && !cal->accel_valid)
        return 0;
    if (!isfinite(cal->gravity_reference_mps2))
        return 0;
    for (int i = 0; i < 3; i++) {
        if (!isfinite(cal->gyro_bias_rps[i]) ||
            !isfinite(cal->accel_bias_mps2[i]) ||
            !isfinite(cal->accel_scale[i]))
            return 0;
    }
    if (cal->gyro_valid) {
        if (cal->gyro_samples == 0 || norm3(cal->gyro_bias_rps) > 0.5)
            return 0;
    }
    if (cal->accel_valid) {
        if (cal->accel_samples == 0)
            return 0;
        if (cal->gravity_reference_mps2 < 8.0 ||
            cal->gravity_reference_mps2 > 11.0)
            return 0;
        for (int i = 0; i < 3; i++) {
            if (fabs(cal->accel_bias_mps2[i]) >
                3.0 * ECHO_IMU_GRAVITY_MPS2)
                return 0;
            if (cal->accel_scale[i] < 0.5 ||
                cal->accel_scale[i] > 1.5)
                return 0;
        }
    }
    return 1;
}

static uint64_t fnv1a_update(uint64_t hash, const uint8_t *data, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        hash ^= data[i];
        hash *= FNV_PRIME;
    }
    return hash;
}

static int write_line(FILE *f, uint64_t *hash, const char *fmt, ...)
{
    char buffer[256];
    va_list ap;
    va_start(ap, fmt);
    int len = vsnprintf(buffer, sizeof(buffer), fmt, ap);
    va_end(ap);
    if (len < 0 || (size_t)len >= sizeof(buffer)) {
        errno = EOVERFLOW;
        return -1;
    }
    if (fwrite(buffer, 1, (size_t)len, f) != (size_t)len)
        return -1;
    *hash = fnv1a_update(*hash, (const uint8_t *)buffer, (size_t)len);
    return 0;
}

int echo_imu_save_calibration(const EchoImu *imu, const char *path)
{
    if (!imu) {
        errno = EINVAL;
        return -1;
    }
    if (!path || !path[0])
        path = ECHO_IMU_DEFAULT_CAL_PATH;

    char tmp[PATH_MAX];
    int n = snprintf(tmp, sizeof(tmp), "%s.tmp.%ld", path, (long)getpid());
    if (n < 0 || (size_t)n >= sizeof(tmp)) {
        errno = ENAMETOOLONG;
        return -1;
    }

    FILE *f = fopen(tmp, "w");
    if (!f)
        return -1;

    uint64_t hash = FNV_OFFSET;
    int failed = 0;
    if (write_line(f, &hash, "# Echo Nano MPU6500 calibration v1\n") < 0 ||
        write_line(f, &hash, "version=1\n") < 0 ||
        write_line(f, &hash, "gyro_valid=%u\n", imu->cal.gyro_valid) < 0 ||
        write_line(f, &hash, "accel_valid=%u\n", imu->cal.accel_valid) < 0 ||
        write_line(f, &hash, "accel_six_position=%u\n",
                   imu->cal.accel_six_position) < 0 ||
        write_line(f, &hash, "gyro_bias_x=%.17g\n",
                   imu->cal.gyro_bias_rps[0]) < 0 ||
        write_line(f, &hash, "gyro_bias_y=%.17g\n",
                   imu->cal.gyro_bias_rps[1]) < 0 ||
        write_line(f, &hash, "gyro_bias_z=%.17g\n",
                   imu->cal.gyro_bias_rps[2]) < 0 ||
        write_line(f, &hash, "accel_bias_x=%.17g\n",
                   imu->cal.accel_bias_mps2[0]) < 0 ||
        write_line(f, &hash, "accel_bias_y=%.17g\n",
                   imu->cal.accel_bias_mps2[1]) < 0 ||
        write_line(f, &hash, "accel_bias_z=%.17g\n",
                   imu->cal.accel_bias_mps2[2]) < 0 ||
        write_line(f, &hash, "accel_scale_x=%.17g\n",
                   imu->cal.accel_scale[0]) < 0 ||
        write_line(f, &hash, "accel_scale_y=%.17g\n",
                   imu->cal.accel_scale[1]) < 0 ||
        write_line(f, &hash, "accel_scale_z=%.17g\n",
                   imu->cal.accel_scale[2]) < 0 ||
        write_line(f, &hash, "gravity_reference=%.17g\n",
                   imu->cal.gravity_reference_mps2) < 0 ||
        write_line(f, &hash, "gyro_samples=%u\n",
                   imu->cal.gyro_samples) < 0 ||
        write_line(f, &hash, "accel_samples=%u\n",
                   imu->cal.accel_samples) < 0 ||
        write_line(f, &hash, "saved_unix_ns=%llu\n",
                   (unsigned long long)imu->cal.saved_unix_ns) < 0 ||
        fprintf(f, "checksum=0x%016llx\n",
                (unsigned long long)hash) < 0)
        failed = 1;

    if (failed) {
        int saved = errno ? errno : EIO;
        fclose(f);
        unlink(tmp);
        errno = saved;
        return -1;
    }
    if (fflush(f) < 0 || fsync(fileno(f)) < 0) {
        int saved = errno;
        fclose(f);
        unlink(tmp);
        errno = saved;
        return -1;
    }
    if (fclose(f) < 0) {
        int saved = errno;
        unlink(tmp);
        errno = saved;
        return -1;
    }
    if (rename(tmp, path) < 0) {
        int saved = errno;
        unlink(tmp);
        errno = saved;
        return -1;
    }
    return 0;
}

static char *trim(char *s)
{
    while (*s && isspace((unsigned char)*s))
        s++;
    char *end = s + strlen(s);
    while (end > s && isspace((unsigned char)end[-1]))
        *--end = '\0';
    return s;
}

static int parse_double(const char *text, double *out)
{
    char *end = NULL;
    errno = 0;
    double value = strtod(text, &end);
    if (end == text || *end != '\0' || errno == ERANGE || !isfinite(value))
        return -1;
    *out = value;
    return 0;
}

static int parse_u64(const char *text, uint64_t *out)
{
    char *end = NULL;
    if (!text || *text == '-')
        return -1;
    errno = 0;
    unsigned long long value = strtoull(text, &end, 0);
    if (end == text || *end != '\0' || errno == ERANGE)
        return -1;
    *out = (uint64_t)value;
    return 0;
}

static int parse_u32(const char *text, uint32_t *out)
{
    uint64_t value;
    if (parse_u64(text, &value) < 0 || value > UINT32_MAX)
        return -1;
    *out = (uint32_t)value;
    return 0;
}

enum {
    SEEN_VERSION = 1u << 0,
    SEEN_GYRO_VALID = 1u << 1,
    SEEN_ACCEL_VALID = 1u << 2,
    SEEN_ACCEL_SIX = 1u << 3,
    SEEN_GBX = 1u << 4,
    SEEN_GBY = 1u << 5,
    SEEN_GBZ = 1u << 6,
    SEEN_ABX = 1u << 7,
    SEEN_ABY = 1u << 8,
    SEEN_ABZ = 1u << 9,
    SEEN_ASX = 1u << 10,
    SEEN_ASY = 1u << 11,
    SEEN_ASZ = 1u << 12,
    SEEN_GRAVITY = 1u << 13,
    SEEN_GYRO_SAMPLES = 1u << 14,
    SEEN_ACCEL_SAMPLES = 1u << 15,
    SEEN_SAVED = 1u << 16,
    SEEN_ALL = (1u << 17) - 1
};

int echo_imu_load_calibration(EchoImu *imu, const char *path)
{
    if (!imu) {
        errno = EINVAL;
        return -1;
    }
    if (!path || !path[0])
        path = ECHO_IMU_DEFAULT_CAL_PATH;

    FILE *f = fopen(path, "r");
    if (!f)
        return -1;

    EchoImuCalibration cal;
    memset(&cal, 0, sizeof(cal));
    cal.version = 1;
    cal.accel_scale[0] = cal.accel_scale[1] = cal.accel_scale[2] = 1.0;
    cal.gravity_reference_mps2 = ECHO_IMU_GRAVITY_MPS2;

    uint32_t seen = 0;
    uint64_t hash = FNV_OFFSET;
    uint64_t stored_hash = 0;
    int have_checksum = 0;
    char *line = NULL;
    size_t capacity = 0;
    ssize_t length;
    int failed = 0;

    while ((length = getline(&line, &capacity, f)) != -1) {
        char *start = line;
        while (*start == ' ' || *start == '\t')
            start++;
        if (strncmp(start, "checksum=", 9) == 0) {
            char *value = trim(start + 9);
            if (parse_u64(value, &stored_hash) < 0) {
                failed = 1;
                break;
            }
            have_checksum = 1;
            continue;
        }

        hash = fnv1a_update(hash, (const uint8_t *)line, (size_t)length);

        char *end = strpbrk(start, "\r\n");
        if (end)
            *end = '\0';
        if (*start == '\0' || *start == '#')
            continue;

        char *equals = strchr(start, '=');
        if (!equals) {
            errno = EBADMSG;
            failed = 1;
            break;
        }
        *equals = '\0';
        char *key = trim(start);
        char *value = trim(equals + 1);

        if (strcmp(key, "version") == 0) {
            uint32_t v;
            if (parse_u32(value, &v) < 0) { failed = 1; break; }
            cal.version = v;
            seen |= SEEN_VERSION;
        } else if (strcmp(key, "gyro_valid") == 0) {
            uint32_t v;
            if (parse_u32(value, &v) < 0) { failed = 1; break; }
            cal.gyro_valid = (uint8_t)v;
            seen |= SEEN_GYRO_VALID;
        } else if (strcmp(key, "accel_valid") == 0) {
            uint32_t v;
            if (parse_u32(value, &v) < 0) { failed = 1; break; }
            cal.accel_valid = (uint8_t)v;
            seen |= SEEN_ACCEL_VALID;
        } else if (strcmp(key, "accel_six_position") == 0) {
            uint32_t v;
            if (parse_u32(value, &v) < 0) { failed = 1; break; }
            cal.accel_six_position = (uint8_t)v;
            seen |= SEEN_ACCEL_SIX;
        } else if (strcmp(key, "gyro_bias_x") == 0) {
            if (parse_double(value, &cal.gyro_bias_rps[0]) < 0) { failed = 1; break; }
            seen |= SEEN_GBX;
        } else if (strcmp(key, "gyro_bias_y") == 0) {
            if (parse_double(value, &cal.gyro_bias_rps[1]) < 0) { failed = 1; break; }
            seen |= SEEN_GBY;
        } else if (strcmp(key, "gyro_bias_z") == 0) {
            if (parse_double(value, &cal.gyro_bias_rps[2]) < 0) { failed = 1; break; }
            seen |= SEEN_GBZ;
        } else if (strcmp(key, "accel_bias_x") == 0) {
            if (parse_double(value, &cal.accel_bias_mps2[0]) < 0) { failed = 1; break; }
            seen |= SEEN_ABX;
        } else if (strcmp(key, "accel_bias_y") == 0) {
            if (parse_double(value, &cal.accel_bias_mps2[1]) < 0) { failed = 1; break; }
            seen |= SEEN_ABY;
        } else if (strcmp(key, "accel_bias_z") == 0) {
            if (parse_double(value, &cal.accel_bias_mps2[2]) < 0) { failed = 1; break; }
            seen |= SEEN_ABZ;
        } else if (strcmp(key, "accel_scale_x") == 0) {
            if (parse_double(value, &cal.accel_scale[0]) < 0) { failed = 1; break; }
            seen |= SEEN_ASX;
        } else if (strcmp(key, "accel_scale_y") == 0) {
            if (parse_double(value, &cal.accel_scale[1]) < 0) { failed = 1; break; }
            seen |= SEEN_ASY;
        } else if (strcmp(key, "accel_scale_z") == 0) {
            if (parse_double(value, &cal.accel_scale[2]) < 0) { failed = 1; break; }
            seen |= SEEN_ASZ;
        } else if (strcmp(key, "gravity_reference") == 0) {
            if (parse_double(value, &cal.gravity_reference_mps2) < 0) { failed = 1; break; }
            seen |= SEEN_GRAVITY;
        } else if (strcmp(key, "gyro_samples") == 0) {
            if (parse_u32(value, &cal.gyro_samples) < 0) { failed = 1; break; }
            seen |= SEEN_GYRO_SAMPLES;
        } else if (strcmp(key, "accel_samples") == 0) {
            if (parse_u32(value, &cal.accel_samples) < 0) { failed = 1; break; }
            seen |= SEEN_ACCEL_SAMPLES;
        } else if (strcmp(key, "saved_unix_ns") == 0) {
            if (parse_u64(value, &cal.saved_unix_ns) < 0) { failed = 1; break; }
            seen |= SEEN_SAVED;
        }
    }

    if (!failed && ferror(f))
        failed = 1;
    if (!failed && (!have_checksum || hash != stored_hash || seen != SEEN_ALL))
        failed = 1;
    if (!failed && !echo_imu_internal_validate_calibration(&cal))
        failed = 1;

    free(line);
    fclose(f);

    if (failed) {
        if (errno == 0)
            errno = EBADMSG;
        int saved = errno;
        echo_imu_internal_set_error(imu, saved,
                                    "calibration load %s failed: %s", path,
                                    strerror(saved));
        errno = saved;
        return -1;
    }

    imu->cal = cal;
    echo_imu_reset_pose(imu);
    return 0;
}
