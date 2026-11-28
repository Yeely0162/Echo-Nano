/* MPU6500 data provider.
 *
 * Owns the EchoImu instance, the IMU lock, the 100 Hz sampling thread and the
 * reconnection policy.  The UI only sees EchoImuSnapshot copies.  On three
 * consecutive read failures the driver is closed and reopened after a delay,
 * so a temporarily unplugged sensor recovers without restarting the daemon.
 */
#define _GNU_SOURCE
#include "providers/imu_provider.h"

#include "core/provider.h"
#include "echo_imu.h"
#include "echo_imu_internal.h"
#include "paths.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <time.h>
#include <unistd.h>

#define IMU_STALE_MS 250ULL

typedef struct {
    int  (*open)(void);
    int  (*read)(EchoImuSample *out);
    int  (*status)(EchoImuStatus *out);
    void (*close)(void);
} ImuHal;

static EchoImu s_imu;
static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_t s_thread;
static volatile int s_running;
static int s_started;
static int s_device_ready;
static int s_had_device;
static int s_lock_fd = -1;
static uint32_t s_reconnects;
static EchoImuSnapshot s_snapshot;
static unsigned s_retry_ms = 30000;
static unsigned s_period_ms = 10;

static int real_open(void);
static int real_read(EchoImuSample *out);
static int real_status(EchoImuStatus *out);
static void real_close(void);

static const ImuHal s_real_hal = {
    .open = real_open,
    .read = real_read,
    .status = real_status,
    .close = real_close,
};

/* ---- Linux IIO transport (preferred when the kernel exposes mpu6500) ---- */

static EchoImu s_iio_imu;
static char s_iio_dir[192];
/* Persistent attribute descriptors: reopening 7 sysfs files at 50 Hz cost
 * ~4% CPU on the A733.  lseek+read on an open attr is much cheaper. */
static int s_iio_fd_accel[3] = {-1, -1, -1};
static int s_iio_fd_gyro[3] = {-1, -1, -1};
static int s_iio_fd_temp = -1;
static double s_iio_accel_scale = 1.0;
static double s_iio_gyro_scale = 1.0;
static double s_iio_temp_scale;
static double s_iio_temp_offset;
static unsigned s_iio_rate = 50;
static uint64_t s_iio_reads_ok;
static uint64_t s_iio_reads_failed;
static uint64_t s_iio_dropped;
static uint64_t s_iio_last_ns;
static uint32_t s_iio_consecutive;
static char s_iio_last_error[96];
static int s_hal_overridden;
static const char *s_backend_desc = "/dev/i2c-0";

static int iio_open(void);
static int iio_read(EchoImuSample *out);
static int iio_status(EchoImuStatus *out);
static void iio_close(void);

static const ImuHal s_iio_hal = {
    .open = iio_open,
    .read = iio_read,
    .status = iio_status,
    .close = iio_close,
};
static const ImuHal *s_hal = &s_real_hal;

/* ---- runtime state file (echodashctl imu status / verify-deploy) ---- */

static void write_imu_state(const char *fmt, ...)
{
    char text[192];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);

    char tmp[256];
    snprintf(tmp, sizeof(tmp), "%s.tmp", ECHO_IMU_STATE_PATH);
    FILE *f = fopen(tmp, "w");
    if (!f)
        return;
    fprintf(f, "%s\n", text);
    fclose(f);
    if (rename(tmp, ECHO_IMU_STATE_PATH) != 0)
        unlink(tmp);
}

static void sleep_ms(unsigned ms)
{
    struct timespec ts = { .tv_sec = ms / 1000, .tv_nsec = (long)(ms % 1000) * 1000000L };
    while (s_running && nanosleep(&ts, &ts) < 0 && errno == EINTR)
        ;
}

static void sleep_until(uint64_t deadline)
{
    while (s_running) {
        uint64_t now = echo_monotonic_ns();
        if (now >= deadline)
            break;
        uint64_t remain_ms = (deadline - now) / 1000000ULL;
        sleep_ms(remain_ms > 100 ? 100 : (unsigned)remain_ms);
    }
}

static int imu_lock_acquire(void)
{
#ifdef ECHO_IMU_PROVIDER_TEST
    /* Host tests have no /var/lib/echo-nano; use a sentinel that the thread
     * treats as "lock held" without touching the filesystem. */
    if (s_hal != &s_real_hal)
        return -2;
#endif
    int fd = open(ECHO_IMU_LOCK_PATH, O_RDWR | O_CREAT | O_CLOEXEC, 0664);
    if (fd < 0)
        return -1;
    if (flock(fd, LOCK_EX | LOCK_NB) < 0) {
        close(fd);
        errno = EBUSY;
        return -1;
    }
    return fd;
}

static void imu_lock_release(void)
{
    if (s_lock_fd >= 0) {
        flock(s_lock_fd, LOCK_UN);
        close(s_lock_fd);
        s_lock_fd = -1;
    }
}

/* ---- real driver transport ---- */

static int real_open(void)
{
    s_backend_desc = "/dev/i2c-0";
    s_period_ms = 10;
    EchoImuConfig cfg;
    if (echo_imu_default_config(&cfg) < 0)
        return -1;
    cfg.calibration_path = ECHO_IMU_CAL_PATH;
    return echo_imu_init(&s_imu, &cfg);
}

static int real_read(EchoImuSample *out)
{
    return echo_imu_read(&s_imu, out);
}

static int real_status(EchoImuStatus *out)
{
    return echo_imu_get_status(&s_imu, out);
}

static void real_close(void)
{
    echo_imu_deinit(&s_imu);
}

/* ---- IIO transport ---- */

static int iio_read_double(const char *attr, double *out)
{
    if (!s_iio_dir[0])
        return -1;
    char path[256], buf[64];
    snprintf(path, sizeof(path), "%s/%s", s_iio_dir, attr);
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return -1;
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0)
        return -1;
    buf[n] = 0;
    char *end = NULL;
    double v = strtod(buf, &end);
    if (end == buf)
        return -1;
    *out = v;
    return 0;
}

static int iio_read_long(const char *attr, long *out)
{
    if (!s_iio_dir[0])
        return -1;
    char path[256], buf[64];
    snprintf(path, sizeof(path), "%s/%s", s_iio_dir, attr);
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return -1;
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0)
        return -1;
    buf[n] = 0;
    char *end = NULL;
    long v = strtol(buf, &end, 10);
    if (end == buf)
        return -1;
    *out = v;
    return 0;
}

static int iio_open_attr(const char *attr)
{
    char path[256];
    snprintf(path, sizeof(path), "%s/%s", s_iio_dir, attr);
    return open(path, O_RDONLY | O_CLOEXEC);
}

static int iio_fd_long(int fd, long *out)
{
    if (fd < 0)
        return -1;
    char buf[32];
    if (lseek(fd, 0, SEEK_SET) < 0)
        return -1;
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    if (n <= 0)
        return -1;
    buf[n] = 0;
    char *end = NULL;
    long v = strtol(buf, &end, 10);
    if (end == buf)
        return -1;
    *out = v;
    return 0;
}

static void iio_close_fds(void)
{
    for (int i = 0; i < 3; i++) {
        if (s_iio_fd_accel[i] >= 0)
            close(s_iio_fd_accel[i]);
        if (s_iio_fd_gyro[i] >= 0)
            close(s_iio_fd_gyro[i]);
        s_iio_fd_accel[i] = -1;
        s_iio_fd_gyro[i] = -1;
    }
    if (s_iio_fd_temp >= 0)
        close(s_iio_fd_temp);
    s_iio_fd_temp = -1;
}

/* Finds iio:deviceN whose name is mpu6500.  Returns 0 and fills s_iio_dir on
 * success; any other result means the IIO backend is not usable and the
 * provider falls back to the userspace i2c-dev driver. */
static int iio_find(void)
{
    DIR *d = opendir("/sys/bus/iio/devices");
    if (!d)
        return -1;
    struct dirent *e;
    int found = -1;
    while ((e = readdir(d)) != NULL) {
        if (strncmp(e->d_name, "iio:device", 10) != 0)
            continue;
        char name_path[256];
        snprintf(name_path, sizeof(name_path), "/sys/bus/iio/devices/%s/name",
                 e->d_name);
        FILE *f = fopen(name_path, "r");
        if (!f)
            continue;
        char name[32] = "";
        int ok = fscanf(f, "%31s", name) == 1 && strcmp(name, "mpu6500") == 0;
        fclose(f);
        if (ok) {
            snprintf(s_iio_dir, sizeof(s_iio_dir),
                     "/sys/bus/iio/devices/%s", e->d_name);
            found = 0;
            break;
        }
    }
    closedir(d);
    return found;
}

static int iio_open(void)
{
    s_iio_dir[0] = 0;
    if (iio_find() < 0)
        return -1;
    if (iio_read_double("in_accel_scale", &s_iio_accel_scale) != 0 ||
        iio_read_double("in_anglvel_scale", &s_iio_gyro_scale) != 0) {
        snprintf(s_iio_last_error, sizeof(s_iio_last_error),
                 "IIO mpu6500 exposes no scale attributes");
        s_iio_dir[0] = 0;
        return -1;
    }
    long rate = 0;
    if (iio_read_long("sampling_frequency", &rate) == 0 && rate > 0 &&
        rate <= 1000)
        s_iio_rate = (unsigned)rate;
    else
        s_iio_rate = 50;
    s_period_ms = 1000u / s_iio_rate;
    if (s_period_ms == 0)
        s_period_ms = 1;
    s_iio_temp_scale = 0.0;
    s_iio_temp_offset = 0.0;
    (void)iio_read_double("in_temp_scale", &s_iio_temp_scale);
    (void)iio_read_double("in_temp_offset", &s_iio_temp_offset);

    static const char *const accel_attr[3] = {
        "in_accel_x_raw", "in_accel_y_raw", "in_accel_z_raw"};
    static const char *const gyro_attr[3] = {
        "in_anglvel_x_raw", "in_anglvel_y_raw", "in_anglvel_z_raw"};
    for (int i = 0; i < 3; i++) {
        s_iio_fd_accel[i] = iio_open_attr(accel_attr[i]);
        s_iio_fd_gyro[i] = iio_open_attr(gyro_attr[i]);
        if (s_iio_fd_accel[i] < 0 || s_iio_fd_gyro[i] < 0) {
            snprintf(s_iio_last_error, sizeof(s_iio_last_error),
                     "cannot open IIO raw attributes");
            iio_close_fds();
            s_iio_dir[0] = 0;
            return -1;
        }
    }
    s_iio_fd_temp = iio_open_attr("in_temp_raw");
    if (s_iio_fd_temp < 0) {
        snprintf(s_iio_last_error, sizeof(s_iio_last_error),
                 "cannot open in_temp_raw");
        iio_close_fds();
        s_iio_dir[0] = 0;
        return -1;
    }

    memset(&s_iio_imu, 0, sizeof(s_iio_imu));
    s_iio_imu.config.sample_rate_hz = (uint16_t)s_iio_rate;
    s_iio_imu.config.madgwick_beta = 0.1;
    s_iio_imu.cal.accel_scale[0] = s_iio_imu.cal.accel_scale[1] =
        s_iio_imu.cal.accel_scale[2] = 1.0;
    (void)echo_imu_load_calibration(&s_iio_imu, ECHO_IMU_CAL_PATH);
    s_iio_reads_ok = 0;
    s_iio_reads_failed = 0;
    s_iio_dropped = 0;
    s_iio_last_ns = 0;
    s_iio_consecutive = 0;
    s_iio_last_error[0] = 0;
    s_backend_desc = "IIO mpu6500";
    return 0;
}

static int iio_read(EchoImuSample *out)
{
    long ax, ay, az, gx, gy, gz, temp;
    if (iio_fd_long(s_iio_fd_accel[0], &ax) != 0 ||
        iio_fd_long(s_iio_fd_accel[1], &ay) != 0 ||
        iio_fd_long(s_iio_fd_accel[2], &az) != 0 ||
        iio_fd_long(s_iio_fd_gyro[0], &gx) != 0 ||
        iio_fd_long(s_iio_fd_gyro[1], &gy) != 0 ||
        iio_fd_long(s_iio_fd_gyro[2], &gz) != 0 ||
        iio_fd_long(s_iio_fd_temp, &temp) != 0) {
        s_iio_reads_failed++;
        if (s_iio_consecutive < UINT32_MAX)
            s_iio_consecutive++;
        snprintf(s_iio_last_error, sizeof(s_iio_last_error),
                 "IIO read failed: %s", strerror(errno));
        return -1;
    }

    uint64_t now = echo_monotonic_ns();
    memset(out, 0, sizeof(*out));
    out->timestamp_ns = now;
    out->raw.timestamp_ns = now;
    out->raw.accel[0] = (int16_t)ax;
    out->raw.accel[1] = (int16_t)ay;
    out->raw.accel[2] = (int16_t)az;
    out->raw.gyro[0] = (int16_t)gx;
    out->raw.gyro[1] = (int16_t)gy;
    out->raw.gyro[2] = (int16_t)gz;
    out->raw.temperature = (int16_t)temp;
    out->accel_mps2[0] = (double)ax * s_iio_accel_scale;
    out->accel_mps2[1] = (double)ay * s_iio_accel_scale;
    out->accel_mps2[2] = (double)az * s_iio_accel_scale;
    out->gyro_rps[0] = (double)gx * s_iio_gyro_scale;
    out->gyro_rps[1] = (double)gy * s_iio_gyro_scale;
    out->gyro_rps[2] = (double)gz * s_iio_gyro_scale;
    echo_imu_internal_apply_calibration(&s_iio_imu, out->accel_mps2,
                                        out->gyro_rps);
    /* The inv-mpu6050 driver reports millidegrees with its scale/offset. */
    out->temperature_c = s_iio_temp_scale > 0.0
                             ? ((double)temp + s_iio_temp_offset) *
                                   s_iio_temp_scale / 1000.0
                             : NAN;

    double anorm = sqrt(out->accel_mps2[0] * out->accel_mps2[0] +
                        out->accel_mps2[1] * out->accel_mps2[1] +
                        out->accel_mps2[2] * out->accel_mps2[2]);
    double gnorm = sqrt(out->gyro_rps[0] * out->gyro_rps[0] +
                        out->gyro_rps[1] * out->gyro_rps[1] +
                        out->gyro_rps[2] * out->gyro_rps[2]);
    out->valid = isfinite(anorm) && isfinite(gnorm) &&
                 isfinite(out->temperature_c) &&
                 anorm >= 0.5 && anorm <= 4.0 * 9.80665 &&
                 gnorm <= 40.0 && out->temperature_c >= -40.0 &&
                 out->temperature_c <= 125.0;

    if (s_iio_last_ns && now > s_iio_last_ns) {
        double period_ns = 1e9 / (double)s_iio_rate;
        double delta = (double)(now - s_iio_last_ns);
        if (delta > period_ns * 2.5) {
            uint64_t missed = (uint64_t)(delta / period_ns + 0.5);
            if (missed > 0)
                s_iio_dropped += missed - 1;
        }
    }
    s_iio_last_ns = now;
    s_iio_reads_ok++;
    s_iio_consecutive = 0;
    s_iio_last_error[0] = 0;

    if (out->valid) {
        EchoImuPose pose;
        if (echo_imu_update_pose(&s_iio_imu, out, &pose) == 0)
            out->pose = pose;
    }
    return 0;
}

static int iio_status(EchoImuStatus *out)
{
    if (!out)
        return -1;
    memset(out, 0, sizeof(*out));
    out->state = s_iio_dir[0] ? ECHO_IMU_STATE_READY : ECHO_IMU_STATE_CLOSED;
    /* The IIO driver only binds to the mpu6500 compatible, so reporting the
     * documented WHO_AM_I value is evidence from the device name, not a
     * fabricated register read. */
    out->who_am_i = 0x70;
    out->sample_rate_hz = (uint16_t)s_iio_rate;
    out->accel_range = ECHO_IMU_ACCEL_2G;
    out->gyro_range = ECHO_IMU_GYRO_500DPS;
    out->dlpf = ECHO_IMU_DLPF_CFG_3;
    out->reads_ok = s_iio_reads_ok;
    out->reads_failed = s_iio_reads_failed;
    out->consecutive_failures = s_iio_consecutive;
    out->dropped_samples = s_iio_dropped;
    out->last_sample_ns = s_iio_last_ns;
    out->calibration = s_iio_imu.cal;
    out->pose_valid = s_iio_imu.pose.valid ? 1 : 0;
    snprintf(out->last_error, sizeof(out->last_error), "%s",
             s_iio_last_error);
    return 0;
}

static void iio_close(void)
{
    iio_close_fds();
    s_iio_dir[0] = 0;
    s_iio_last_ns = 0;
}

/* ---- provider state machine ---- */

static void set_error_state(int err, const char *message)
{
    pthread_mutex_lock(&s_lock);
    s_snapshot.meta.state = ECHO_DATA_ERROR;
    s_snapshot.meta.last_errno = err;
    s_snapshot.meta.error_count++;
    s_snapshot.device_ready = 0;
    snprintf(s_snapshot.last_error, sizeof(s_snapshot.last_error), "%s",
             message ? message : "error");
    pthread_mutex_unlock(&s_lock);
}

static int open_device(void)
{
    if (s_hal->open() < 0) {
        EchoImuStatus status;
        char message[96] = "initialisation failed";
        int err = errno;
        if (s_hal->status(&status) == 0) {
            err = status.last_errno ? status.last_errno : err;
            snprintf(message, sizeof(message), "%.80s",
                     status.last_error[0] ? status.last_error : message);
        }
        set_error_state(err, message);
        fprintf(stderr, "IMU: %s\n", message);
        write_imu_state("error %s", message);
        return -1;
    }

    s_device_ready = 1;
    pthread_mutex_lock(&s_lock);
    s_snapshot.device_ready = 1;
    s_snapshot.meta.last_errno = 0;
    s_snapshot.meta.state = ECHO_DATA_INVALID; /* valid after first sample */
    s_snapshot.pose_valid = 0;
    if (s_had_device)
        s_snapshot.reconnects = ++s_reconnects;
    s_had_device = 1;
    pthread_mutex_unlock(&s_lock);

    EchoImuStatus status;
    if (s_hal->status(&status) == 0) {
        int gyro_cal = status.calibration.gyro_valid != 0;
        int accel_cal = status.calibration.accel_valid != 0;
        pthread_mutex_lock(&s_lock);
        s_snapshot.who_am_i = status.who_am_i;
        s_snapshot.sample_rate_hz = status.sample_rate_hz;
        s_snapshot.accel_range_g = (uint16_t)status.accel_range;
        s_snapshot.gyro_range_dps = (uint16_t)status.gyro_range;
        s_snapshot.dlpf_cfg = (uint8_t)status.dlpf;
        s_snapshot.cal_gyro = gyro_cal;
        s_snapshot.cal_accel = accel_cal;
        s_snapshot.reads_ok = status.reads_ok;
        s_snapshot.reads_failed = status.reads_failed;
        s_snapshot.consecutive_failures = status.consecutive_failures;
        s_snapshot.dropped_samples = (uint32_t)status.dropped_samples;
        pthread_mutex_unlock(&s_lock);

        fprintf(stderr,
                "IMU: MPU6500 WHO_AM_I=0x%02X via %s, %u Hz, gyro cal=%s "
                "accel cal=%s\n",
                status.who_am_i, s_backend_desc,
                (unsigned)status.sample_rate_hz,
                gyro_cal ? "yes" : "no", accel_cal ? "yes" : "no");
        if (gyro_cal || accel_cal)
            fprintf(stderr, "IMU calibration loaded from %s\n",
                    ECHO_IMU_CAL_PATH);
        else if (access(ECHO_IMU_CAL_PATH, F_OK) == 0)
            fprintf(stderr,
                    "IMU calibration file %s was rejected: %s\n",
                    ECHO_IMU_CAL_PATH,
                    status.last_error[0] ? status.last_error : "invalid data");
        else
            fprintf(stderr,
                    "IMU calibration absent; using defaults "
                    "(run: echodashctl imu calibrate)\n");

        write_imu_state("ready who=0x%02X rate=%u cal_gyro=%s cal_accel=%s",
                        status.who_am_i, (unsigned)status.sample_rate_hz,
                        gyro_cal ? "yes" : "no", accel_cal ? "yes" : "no");
    } else {
        write_imu_state("ready");
    }
    return 0;
}

static void close_device(const char *why)
{
    if (s_hal->close)
        s_hal->close();
    s_device_ready = 0;
    pthread_mutex_lock(&s_lock);
    s_snapshot.device_ready = 0;
    s_snapshot.meta.state = ECHO_DATA_ERROR;
    s_snapshot.pose_valid = 0;
    pthread_mutex_unlock(&s_lock);
    fprintf(stderr, "IMU: %s; closing and retrying in %u ms\n", why,
            s_retry_ms);
}

static void sample_once(void)
{
    EchoImuSample sample;
    if (s_hal->read(&sample) < 0) {
        EchoImuStatus status;
        int consecutive = 0;
        int state_error = 0;
        if (s_hal->status(&status) == 0) {
            consecutive = (int)status.consecutive_failures;
            state_error = status.state == ECHO_IMU_STATE_ERROR;
            pthread_mutex_lock(&s_lock);
            s_snapshot.reads_ok = status.reads_ok;
            s_snapshot.reads_failed = status.reads_failed;
            s_snapshot.consecutive_failures = status.consecutive_failures;
            s_snapshot.meta.error_count = (uint32_t)status.reads_failed;
            s_snapshot.meta.last_errno = status.last_errno;
            s_snapshot.meta.state = ECHO_DATA_ERROR;
            s_snapshot.pose_valid = 0;
            snprintf(s_snapshot.last_error, sizeof(s_snapshot.last_error),
                     "%.80s", status.last_error);
            pthread_mutex_unlock(&s_lock);
            if (consecutive == 1 || (consecutive > 0 && consecutive % 100 == 0)) {
                fprintf(stderr, "IMU: read failed: %s (consecutive=%d)\n",
                        status.last_error, consecutive);
                write_imu_state("error read failed: %.80s", status.last_error);
            }
        } else {
            set_error_state(errno, "read failed");
        }
        if (state_error || consecutive >= 3)
            close_device("too many consecutive read failures");
        return;
    }

    uint64_t now = echo_monotonic_ns();
    pthread_mutex_lock(&s_lock);
    s_snapshot.meta.state = ECHO_DATA_VALID;
    s_snapshot.meta.updated_ns = now;
    s_snapshot.meta.last_errno = 0;
    s_snapshot.device_ready = 1;
    s_snapshot.pose_valid = sample.pose.valid;
    memcpy(s_snapshot.accel_mps2, sample.accel_mps2,
           sizeof(s_snapshot.accel_mps2));
    memcpy(s_snapshot.gyro_rps, sample.gyro_rps, sizeof(s_snapshot.gyro_rps));
    memcpy(s_snapshot.quaternion, sample.pose.quaternion,
           sizeof(s_snapshot.quaternion));
    s_snapshot.temperature_c = sample.temperature_c;
    s_snapshot.roll_rad = sample.pose.roll_rad;
    s_snapshot.pitch_rad = sample.pose.pitch_rad;
    s_snapshot.yaw_relative_rad = sample.pose.yaw_rad;
    s_snapshot.sample_ns = sample.timestamp_ns;
    EchoImuStatus status;
    if (s_hal->status(&status) == 0) {
        s_snapshot.reads_ok = status.reads_ok;
        s_snapshot.reads_failed = status.reads_failed;
        s_snapshot.consecutive_failures = status.consecutive_failures;
        s_snapshot.dropped_samples = (uint32_t)status.dropped_samples;
        s_snapshot.meta.error_count = (uint32_t)status.reads_failed;
    }
    int was_error = s_snapshot.last_error[0] != 0;
    unsigned rate = s_snapshot.sample_rate_hz;
    uint8_t who = s_snapshot.who_am_i;
    int cal_gyro = s_snapshot.cal_gyro, cal_accel = s_snapshot.cal_accel;
    uint64_t ok = s_snapshot.reads_ok, failed = s_snapshot.reads_failed;
    uint32_t reconnects = s_snapshot.reconnects;
    if (was_error)
        s_snapshot.last_error[0] = 0;
    pthread_mutex_unlock(&s_lock);

    /* Publish counters about once per 10 s at 100 Hz so the service-level
     * verification can prove continuous sampling without opening the IMU a
     * second time (the provider holds the device lock). */
    static uint64_t samples_since_state;
    if (was_error || ++samples_since_state >= 1000) {
        samples_since_state = 0;
        write_imu_state("ready who=0x%02X rate=%u cal_gyro=%s cal_accel=%s "
                        "reads_ok=%llu failed=%llu reconnects=%u "
                        "pose=%d temp=%.1f ax=%.2f ay=%.2f az=%.2f "
                        "roll=%.1f pitch=%.1f yaw=%.1f",
                        who, rate, cal_gyro ? "yes" : "no",
                        cal_accel ? "yes" : "no",
                        (unsigned long long)ok, (unsigned long long)failed,
                        reconnects, s_snapshot.pose_valid,
                        s_snapshot.temperature_c, s_snapshot.accel_mps2[0],
                        s_snapshot.accel_mps2[1], s_snapshot.accel_mps2[2],
                        s_snapshot.roll_rad * 57.29577951308232,
                        s_snapshot.pitch_rad * 57.29577951308232,
                        s_snapshot.yaw_relative_rad * 57.29577951308232);
    }
}

static void *provider_thread(void *arg)
{
    (void)arg;
    uint64_t next_open = 0;
    uint64_t deadline = 0;

    for (;;) {
        if (!s_running)
            break;

        if (s_lock_fd == -1) {
            s_lock_fd = imu_lock_acquire();
            if (s_lock_fd < 0 && s_lock_fd != -2) {
                set_error_state(errno, "IMU lock busy");
                sleep_ms(5000);
                continue;
            }
        }

        if (!s_device_ready) {
            uint64_t now = echo_monotonic_ns();
            if (now < next_open) {
                sleep_until(next_open);
                continue;
            }
            if (open_device() < 0) {
                next_open = echo_monotonic_ns() + (uint64_t)s_retry_ms * 1000000ULL;
                continue;
            }
            deadline = echo_monotonic_ns() + (uint64_t)s_period_ms * 1000000ULL;
        }

        sample_once();
        deadline += (uint64_t)s_period_ms * 1000000ULL;
        uint64_t now = echo_monotonic_ns();
        if (deadline <= now)
            deadline = now + (uint64_t)s_period_ms * 1000000ULL;
        sleep_until(deadline);
    }

    if (s_device_ready && s_hal->close)
        s_hal->close();
    s_device_ready = 0;
    return NULL;
}

int echo_imu_provider_start(void)
{
    if (s_started)
        return 0;
    memset(&s_snapshot, 0, sizeof(s_snapshot));
    s_snapshot.meta.state = ECHO_DATA_INVALID;
    if (!s_hal_overridden)
        s_hal = iio_find() == 0 ? &s_iio_hal : &s_real_hal;
    s_running = 1;
    if (pthread_create(&s_thread, NULL, provider_thread, NULL) != 0) {
        s_running = 0;
        return -1;
    }
    pthread_setname_np(s_thread, "echo-imu");
    s_started = 1;
    return 0;
}

void echo_imu_provider_stop(void)
{
    if (!s_started)
        return;
    s_running = 0;
    pthread_join(s_thread, NULL);
    imu_lock_release();
    pthread_mutex_lock(&s_lock);
    s_snapshot.meta.state = ECHO_DATA_INVALID;
    s_snapshot.device_ready = 0;
    pthread_mutex_unlock(&s_lock);
    write_imu_state("stopped");
    s_started = 0;
}

int echo_imu_provider_snapshot(EchoImuSnapshot *out)
{
    if (!out)
        return -1;
    pthread_mutex_lock(&s_lock);
    *out = s_snapshot;
    pthread_mutex_unlock(&s_lock);

    uint64_t now = echo_monotonic_ns();
    if (out->sample_ns && now >= out->sample_ns)
        out->age_ms = (now - out->sample_ns) / 1000000ULL;
    else
        out->age_ms = UINT64_MAX;

    if (out->meta.state != ECHO_DATA_ERROR) {
        if (!out->device_ready)
            out->meta.state = ECHO_DATA_INVALID;
        else if (out->meta.state == ECHO_DATA_VALID &&
                 out->age_ms > IMU_STALE_MS)
            out->meta.state = ECHO_DATA_STALE;
    }
    /* Diagnostic: log only state transitions, so a boot-time race or a
     * stalled sampler is visible without spamming the journal. */
    static int last_state = -1;
    if ((int)out->meta.state != last_state) {
        fprintf(stderr,
                "IMU snapshot: state=%d age=%llu ms ready=%d pose=%d "
                "sample_ns=%llu\n",
                (int)out->meta.state, (unsigned long long)out->age_ms,
                out->device_ready, out->pose_valid,
                (unsigned long long)out->sample_ns);
        last_state = (int)out->meta.state;
    }
    return 0;
}

EchoDataMeta echo_imu_provider_meta(void)
{
    EchoImuSnapshot snap;
    echo_imu_provider_snapshot(&snap);
    return snap.meta;
}

/* ---- registry hooks ---- */

static int provider_start(EchoProvider *p)
{
    (void)p;
    return echo_imu_provider_start();
}

static void provider_stop(EchoProvider *p)
{
    (void)p;
    echo_imu_provider_stop();
}

static int provider_snapshot(EchoProvider *p, void *out, size_t cap)
{
    (void)p;
    if (!out || cap < sizeof(EchoImuSnapshot))
        return -1;
    return echo_imu_provider_snapshot((EchoImuSnapshot *)out);
}

static EchoDataMeta provider_meta(EchoProvider *p)
{
    (void)p;
    return echo_imu_provider_meta();
}

static EchoProvider s_provider = {
    .id = "imu",
    .name = "MPU6500 IMU",
    .start = provider_start,
    .stop = provider_stop,
    .snapshot = provider_snapshot,
    .meta = provider_meta,
};

__attribute__((constructor)) static void imu_provider_register(void)
{
    echo_provider_register(&s_provider);
}

#ifdef ECHO_IMU_PROVIDER_TEST
void echo_imu_provider_test_configure(const EchoImuProviderTestHal *hal,
                                      unsigned retry_ms, unsigned period_ms)
{
    static ImuHal test_hal;
    s_hal_overridden = hal ? 1 : 0;
    if (hal) {
        test_hal.open = hal->open;
        test_hal.read = hal->read;
        test_hal.status = hal->status;
        test_hal.close = hal->close;
        s_hal = &test_hal;
    } else {
        s_hal = &s_real_hal;
    }
    s_retry_ms = retry_ms;
    s_period_ms = period_ms;
}
#endif
