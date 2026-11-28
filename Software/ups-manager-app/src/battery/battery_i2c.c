#define _GNU_SOURCE
#include "battery/battery_i2c.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/i2c-dev.h>
#include <linux/i2c.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

static void set_err(char *err, size_t err_len, const char *fmt, ...)
{
    if (!err || err_len == 0)
        return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(err, err_len, fmt, ap);
    va_end(ap);
}

/* One combined write/read transaction.  A read of n bytes sends the register
 * byte first; a write sends all bytes in one message. */
static int i2c_xfer(BatteryI2c *io, uint8_t addr, const uint8_t *w,
                    size_t wlen, uint8_t *r, size_t rlen, char *err,
                    size_t err_len)
{
    struct i2c_msg msgs[2];
    struct i2c_rdwr_ioctl_data data;
    int n = 0;

    if (!io || io->fd < 0) {
        set_err(err, err_len, "I2C bus is not open");
        return -1;
    }
    if (wlen) {
        msgs[n].addr = addr;
        msgs[n].flags = 0;
        msgs[n].len = (uint16_t)wlen;
        msgs[n].buf = (uint8_t *)w;
        n++;
    }
    if (rlen) {
        msgs[n].addr = addr;
        msgs[n].flags = I2C_M_RD;
        msgs[n].len = (uint16_t)rlen;
        msgs[n].buf = r;
        n++;
    }
    if (n == 0)
        return 0;
    data.msgs = msgs;
    data.nmsgs = (uint32_t)n;
    if (ioctl(io->fd, I2C_RDWR, &data) < 0) {
        set_err(err, err_len, "I2C %s at 0x%02x failed: %s",
                rlen ? "read" : "write", addr, strerror(errno));
        return -1;
    }
    return 0;
}

static int i2c_write(BatteryI2c *io, uint8_t addr, const uint8_t *buf,
                     size_t len, char *err, size_t err_len)
{
    return i2c_xfer(io, addr, buf, len, NULL, 0, err, err_len);
}

int battery_i2c_open(BatteryI2c *io, char *err, size_t err_len)
{
    if (!io)
        return -1;
    io->fd = open(ECHO_BATTERY_I2C_BUS, O_RDWR | O_CLOEXEC);
    if (io->fd < 0) {
        set_err(err, err_len, "cannot open %s: %s", ECHO_BATTERY_I2C_BUS,
                strerror(errno));
        return -1;
    }
    return 0;
}

void battery_i2c_close(BatteryI2c *io)
{
    if (io && io->fd >= 0) {
        close(io->fd);
        io->fd = -1;
    }
}

/* --------------------------------------------------------------- BQ27220 */

int bq27220_read_bytes(BatteryI2c *io, uint8_t cmd, uint8_t *buf, size_t len,
                       char *err, size_t err_len)
{
    uint8_t reg = cmd;
    if (!buf || len == 0)
        return -1;
    if (i2c_xfer(io, BQ27220_ADDR, &reg, 1, buf, len, err, err_len) < 0)
        return -1;
    return 0;
}

int bq27220_read_word(BatteryI2c *io, uint8_t cmd, uint16_t *out,
                      char *err, size_t err_len)
{
    uint8_t b[2];
    if (!out)
        return -1;
    if (bq27220_read_bytes(io, cmd, b, sizeof(b), err, err_len) < 0)
        return -1;
    *out = (uint16_t)(b[0] | ((uint16_t)b[1] << 8));
    return 0;
}

/* ------------------------------------------------ vendor sysfs bridge */

/* The board's vendor gauge driver (i2c address 0-0055) serialises access to
 * the BQ27220 and exposes the security and data-memory commands that the ROM
 * key sequence needs.  Raw I2C security writes do not work on this board, so
 * every path that changes protected gauge state goes through these
 * attributes when they are present.  They are root-only: the helper is
 * setuid root and is the only process expected to write them. */

#define NATIVE_PATH_MAX 160

static const char *native_dir(void)
{
    static char found[NATIVE_PATH_MAX];
    static const char *const candidates[] = {
        "/sys/bus/i2c/devices/0-0055",
        "/sys/class/power_supply/bq27220",
    };
    char path[NATIVE_PATH_MAX];

    if (found[0])
        return found;
    for (size_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]); i++) {
        snprintf(path, sizeof(path), "%s/native_security_state", candidates[i]);
        if (access(path, F_OK) == 0) {
            snprintf(found, sizeof(found), "%s", candidates[i]);
            return found;
        }
    }
    return NULL;
}

static int native_read(const char *name, char *buf, size_t len)
{
    const char *dir = native_dir();
    char path[NATIVE_PATH_MAX];
    ssize_t n;
    int fd;

    if (!dir || len < 2)
        return -1;
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return -1;
    n = read(fd, buf, len - 1);
    close(fd);
    if (n < 0)
        return -1;
    while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r' ||
                     buf[n - 1] == ' ' || buf[n - 1] == '\t'))
        n--;
    buf[n] = '\0';
    return 0;
}

static int native_write_once(const char *name, const char *value)
{
    const char *dir = native_dir();
    char path[NATIVE_PATH_MAX];
    size_t len = strlen(value);
    ssize_t n;
    int fd;

    if (!dir)
        return -1;
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    fd = open(path, O_WRONLY | O_CLOEXEC);
    if (fd < 0)
        return -1;
    n = write(fd, value, len);
    close(fd);
    return n == (ssize_t)len ? 0 : -1;
}

/* The vendor attributes intermittently fail with EIO or ETIMEDOUT while the
 * gauge is busy, so retry transient errors a few times before giving up. */
static int native_write(const char *name, const char *value, int tries,
                        char *err, size_t err_len)
{
    int last = EIO;

    if (!native_dir()) {
        set_err(err, err_len, "vendor gauge attribute %s is not available",
                name);
        return -1;
    }
    if (tries < 1)
        tries = 1;
    for (int i = 0; i < tries; i++) {
        if (native_write_once(name, value) == 0)
            return 0;
        last = errno;
        if (last == EACCES || last == EPERM || last == EINVAL ||
            last == ERANGE || last == ENODEV)
            break; /* retrying cannot help */
        usleep(50000 + 50000 * i);
    }
    if (last == EACCES || last == EPERM)
        set_err(err, err_len,
                "%s: permission denied (root/CAP_SYS_ADMIN required)", name);
    else
        set_err(err, err_len, "%s: %s", name, strerror(last));
    errno = last;
    return -1;
}

static int native_retryable(int e)
{
    return !(e == EACCES || e == EPERM || e == EINVAL || e == ERANGE ||
             e == ENODEV);
}

static int native_security_state(int *state)
{
    char b[32];

    if (native_read("native_security_state", b, sizeof(b)) < 0)
        return -1;
    if (strcmp(b, "FULL_ACCESS") == 0)
        *state = 1;
    else if (strcmp(b, "UNSEALED") == 0)
        *state = 2;
    else if (strcmp(b, "SEALED") == 0)
        *state = 3;
    else
        return -1;
    return 0;
}

static int raw_control_word(BatteryI2c *io, uint16_t sub, char *err,
                            size_t err_len)
{
    uint8_t lo[2] = { 0x00, (uint8_t)(sub & 0xff) };
    uint8_t hi[2] = { 0x01, (uint8_t)((sub >> 8) & 0xff) };

    /* The gauge needs the two halves as separate transactions.  A combined
     * [0x00 lo hi] write makes it interpret the second byte as data for a
     * different command. */
    if (i2c_write(io, BQ27220_ADDR, lo, sizeof(lo), err, err_len) < 0)
        return -1;
    usleep(5000);
    if (i2c_write(io, BQ27220_ADDR, hi, sizeof(hi), err, err_len) < 0)
        return -1;
    usleep(5000);
    return 0;
}

int bq27220_control(BatteryI2c *io, uint16_t sub, char *err, size_t err_len)
{
    char word[8];

    if (native_dir()) {
        snprintf(word, sizeof(word), "0x%04x", sub);
        return native_write("native_control", word, 4, err, err_len);
    }
    return raw_control_word(io, sub, err, err_len);
}

int bq27220_read_operation_status(BatteryI2c *io, uint16_t *out,
                                  char *err, size_t err_len)
{
    return bq27220_read_word(io, 0x3a, out, err, err_len);
}

int bq27220_read_control_status(BatteryI2c *io, uint16_t *out,
                                char *err, size_t err_len)
{
    return bq27220_read_word(io, 0x00, out, err, err_len);
}

int bq27220_security(BatteryI2c *io, int *state, char *err, size_t err_len)
{
    uint16_t op = 0;
    if (!state)
        return -1;
    if (native_dir() && native_security_state(state) == 0)
        return 0;
    if (bq27220_read_operation_status(io, &op, err, err_len) < 0)
        return -1;
    *state = (op >> 1) & 0x03;
    return 0;
}

static int wait_cfg_update(BatteryI2c *io, int want, int timeout_ms,
                           char *err, size_t err_len)
{
    int waited = 0;
    while (waited <= timeout_ms) {
        uint16_t op = 0;
        if (bq27220_read_operation_status(io, &op, err, err_len) < 0)
            return -1;
        if (((op & 0x0400) != 0) == (want != 0))
            return 0;
        usleep(20000);
        waited += 20;
    }
    set_err(err, err_len, "gauge did not %s CONFIG UPDATE mode",
            want ? "enter" : "leave");
    return -1;
}

int bq27220_wait_control_bits(BatteryI2c *io, uint16_t mask, uint16_t value,
                              int timeout_ms, char *err, size_t err_len)
{
    int waited = 0;
    while (waited <= timeout_ms) {
        uint16_t st = 0;
        if (bq27220_read_control_status(io, &st, err, err_len) < 0)
            return -1;
        if ((st & mask) == value)
            return 0;
        usleep(100000);
        waited += 100;
    }
    set_err(err, err_len, "gauge calibration bits 0x%04x did not reach "
            "0x%04x", mask, value);
    return -1;
}

static int native_unseal(char *err, size_t err_len)
{
    int state = 3;
    int last = 0;

    /* The board's gauge accepts the TI app-note key pair 0x0414/0x3672.  The
     * driver's write occasionally times out (ETIMEDOUT) while the gauge is
     * busy, so retry the whole attempt with a pause instead of trusting one
     * write. */
    for (int i = 0; i < 6; i++) {
        if (native_write("native_unseal", "0x0414:0x3672", 3, err,
                         err_len) == 0) {
            usleep(150000);
            if (native_security_state(&state) == 0 &&
                (state == 1 || state == 2))
                return 0;
        } else {
            last = errno;
            if (!native_retryable(last))
                return -1;
        }
        usleep(200000);
    }
    if (native_security_state(&state) < 0)
        state = -1;
    if (last)
        set_err(err, err_len,
                "gauge did not unseal through the vendor interface (state "
                "%d, last error %s)", state, strerror(last));
    else
        set_err(err, err_len,
                "gauge did not unseal through the vendor interface (state "
                "%d)", state);
    return -1;
}

static int raw_unseal(BatteryI2c *io, char *err, size_t err_len)
{
    int state = 0;

    /* The ROM key pair is 0x8000, 0x8000 (TRM section 3.3).  Some firmware
     * builds use the TI app-note pair 0x0414, 0x3672.  Try the documented
     * pair first, then the alternate, waiting between attempts. */
    if (raw_control_word(io, 0x8000, err, err_len) < 0 ||
        raw_control_word(io, 0x8000, err, err_len) < 0)
        return -1;
    usleep(100000);
    if (bq27220_security(io, &state, err, err_len) < 0)
        return -1;
    if (state == 1 || state == 2)
        return 0;

    if (raw_control_word(io, 0x0414, err, err_len) < 0 ||
        raw_control_word(io, 0x3672, err, err_len) < 0)
        return -1;
    usleep(100000);
    if (bq27220_security(io, &state, err, err_len) < 0)
        return -1;
    if (state == 1 || state == 2)
        return 0;

    set_err(err, err_len, "gauge refused both unseal key pairs (state %d)",
            state);
    return -1;
}

int bq27220_unseal(BatteryI2c *io, char *err, size_t err_len)
{
    int state = 0;
    if (bq27220_security(io, &state, err, err_len) < 0)
        return -1;
    if (state == 1 || state == 2)
        return 0; /* already unsealed or in full access */
    if (native_dir())
        return native_unseal(err, err_len);
    return raw_unseal(io, err, err_len);
}

int bq27220_enter_full_access(BatteryI2c *io, char *err, size_t err_len)
{
    int state = 0;
    if (bq27220_security(io, &state, err, err_len) < 0)
        return -1;
    if (state == 0 || state == 3) {
        if (bq27220_unseal(io, err, err_len) < 0)
            return -1;
        if (bq27220_security(io, &state, err, err_len) < 0)
            return -1;
    }
    if (state == 1)
        return 0;

    if (native_dir()) {
        for (int i = 0; i < 6; i++) {
            if (native_write("native_full_access", "0xffff:0xffff", 3, err,
                             err_len) < 0) {
                if (!native_retryable(errno))
                    return -1;
                usleep(200000);
                continue;
            }
            usleep(50000);
            if (native_security_state(&state) == 0 && state == 1)
                return 0;
            usleep(150000);
        }
    } else if (raw_control_word(io, 0xffff, err, err_len) == 0 &&
               raw_control_word(io, 0xffff, err, err_len) == 0) {
        usleep(50000);
        if (bq27220_security(io, &state, err, err_len) == 0 && state == 1)
            return 0;
    }
    set_err(err, err_len, "gauge did not enter FULL ACCESS (state %d)",
            state);
    return -1;
}

static int native_cfg_update(int on, char *err, size_t err_len)
{
    char b[8];

    for (int i = 0; i < 3; i++) {
        if (native_write("native_cfgupdate_control", on ? "1" : "0", 3, err,
                         err_len) == 0)
            break;
        if (!native_retryable(errno))
            return -1;
        usleep(200000);
    }
    /* A timed-out write may still have been accepted by the gauge, so the
     * poll below decides whether the mode was actually reached. */
    /* Entering CONFIG UPDATE makes the driver sleep for about two seconds,
     * so the write above only returns once the gauge has the bit set. */
    for (int waited = 0; waited <= 3000; waited += 50) {
        if (native_read("native_cfgupdate", b, sizeof(b)) == 0 &&
            atoi(b) == (on ? 1 : 0))
            return 0;
        usleep(50000);
    }
    set_err(err, err_len, "gauge did not %s CONFIG UPDATE mode",
            on ? "enter" : "leave");
    return -1;
}

int bq27220_enter_cfg_update(BatteryI2c *io, char *err, size_t err_len)
{
    if (native_dir())
        return native_cfg_update(1, err, err_len);
    if (raw_control_word(io, 0x0090, err, err_len) < 0)
        return -1;
    return wait_cfg_update(io, 1, 2000, err, err_len);
}

int bq27220_exit_cfg_update(BatteryI2c *io, char *err, size_t err_len)
{
    if (native_dir())
        return native_cfg_update(0, err, err_len);
    if (raw_control_word(io, 0x0091, err, err_len) < 0)
        return -1;
    return wait_cfg_update(io, 0, 2000, err, err_len);
}

int bq27220_seal(BatteryI2c *io, char *err, size_t err_len)
{
    int state = 0;

    if (bq27220_security(io, &state, err, err_len) == 0 && state == 3)
        return 0;
    if (native_dir()) {
        for (int i = 0; i < 6; i++) {
            if (native_write("native_seal", "1", 3, err, err_len) < 0) {
                if (!native_retryable(errno))
                    return -1;
                usleep(200000);
                continue;
            }
            usleep(50000);
            if (native_security_state(&state) == 0 && state == 3)
                return 0;
            usleep(150000);
        }
        set_err(err, err_len, "gauge did not seal (state %d)", state);
        return -1;
    }
    if (raw_control_word(io, 0x0030, err, err_len) < 0)
        return -1;
    usleep(50000);
    return 0;
}

int bq27220_reset(BatteryI2c *io, char *err, size_t err_len)
{
    if (bq27220_control(io, 0x0041, err, err_len) < 0)
        return -1;
    usleep(300000);
    return 0;
}

int bq27220_enter_cal(BatteryI2c *io, char *err, size_t err_len)
{
    if (bq27220_control(io, 0x0081, err, err_len) < 0)
        return -1;
    usleep(20000);
    return 0;
}

int bq27220_exit_cal(BatteryI2c *io, char *err, size_t err_len)
{
    if (bq27220_control(io, 0x0080, err, err_len) < 0)
        return -1;
    usleep(20000);
    return 0;
}

/* --------------------------------------------------------- data memory */

static uint8_t df_checksum(uint16_t addr, const uint8_t data[32])
{
    unsigned sum = 0;
    for (int i = 0; i < 32; i++)
        sum += data[i];
    sum += (addr & 0xff) + ((addr >> 8) & 0xff);
    return (uint8_t)(255 - (sum & 0xff));
}

static int df_set_addr(BatteryI2c *io, uint16_t addr, char *err,
                       size_t err_len)
{
    uint8_t w[2];
    /* Two separate single-byte writes.  A combined write shifts the block
     * pointer by 0x20 on this gauge. */
    w[0] = 0x3e;
    w[1] = (uint8_t)(addr & 0xff);
    if (i2c_write(io, BQ27220_ADDR, w, sizeof(w), err, err_len) < 0)
        return -1;
    usleep(2000);
    w[0] = 0x3f;
    w[1] = (uint8_t)((addr >> 8) & 0xff);
    if (i2c_write(io, BQ27220_ADDR, w, sizeof(w), err, err_len) < 0)
        return -1;
    usleep(2000);
    return 0;
}

static int df_read_once(BatteryI2c *io, uint16_t addr, uint8_t data[32],
                        uint8_t *len, char *err, size_t err_len)
{
    uint8_t cmd = 0x40;
    uint8_t chk = 0, ln = 0;

    if (df_set_addr(io, addr, err, err_len) < 0)
        return -1;
    usleep(2000);
    if (i2c_xfer(io, BQ27220_ADDR, &cmd, 1, data, 32, err, err_len) < 0)
        return -1;
    usleep(2000);
    cmd = 0x60;
    if (i2c_xfer(io, BQ27220_ADDR, &cmd, 1, &chk, 1, err, err_len) < 0)
        return -1;
    usleep(2000);
    cmd = 0x61;
    if (i2c_xfer(io, BQ27220_ADDR, &cmd, 1, &ln, 1, err, err_len) < 0)
        return -1;
    if (chk != df_checksum(addr, data)) {
        set_err(err, err_len,
                "data memory 0x%04x checksum mismatch (got 0x%02x, "
                "expected 0x%02x)", addr, chk, df_checksum(addr, data));
        return -1;
    }
    if (len)
        *len = ln;
    return 0;
}

int bq27220_df_read(BatteryI2c *io, uint16_t addr, uint8_t data[32],
                    uint8_t *len, char *err, size_t err_len)
{
    /* A read taken immediately after entering CONFIG UPDATE, or while the
     * vendor driver is busy with its own transaction, occasionally returns a
     * block whose checksum does not match.  Re-addressing the block and
     * reading again recovers it; a persistent mismatch still fails. */
    for (int i = 0; i < 3; i++) {
        if (df_read_once(io, addr, data, len, NULL, 0) == 0)
            return 0;
        usleep(50000);
    }
    return df_read_once(io, addr, data, len, err, err_len);
}

static int raw_df_write(BatteryI2c *io, uint16_t addr, const uint8_t data[32],
                        uint8_t len, char *err, size_t err_len)
{
    uint8_t buf[33];
    uint8_t w[2];

    /* BlockDataControl selects data-memory access. */
    w[0] = 0x61;
    w[1] = 0x00;
    if (i2c_write(io, BQ27220_ADDR, w, sizeof(w), err, err_len) < 0)
        return -1;
    usleep(2000);
    /* Reading the checksum/length above can move the pointer, so set the
     * address again immediately before the block write. */
    if (df_set_addr(io, addr, err, err_len) < 0)
        return -1;
    buf[0] = 0x40;
    memcpy(buf + 1, data, 32);
    if (i2c_write(io, BQ27220_ADDR, buf, sizeof(buf), err, err_len) < 0)
        return -1;
    usleep(5000);
    w[0] = 0x60;
    w[1] = df_checksum(addr, data);
    if (i2c_write(io, BQ27220_ADDR, w, sizeof(w), err, err_len) < 0)
        return -1;
    usleep(1000);
    w[0] = 0x61;
    w[1] = len ? len : 0x24;
    if (i2c_write(io, BQ27220_ADDR, w, sizeof(w), err, err_len) < 0)
        return -1;
    usleep(5000);
    return 0;
}

static int native_df_write(uint16_t addr, const uint8_t data[32], uint8_t len,
                           char *err, size_t err_len)
{
    char line[NATIVE_PATH_MAX];
    unsigned n = len ? len : 32;
    size_t used;

    /* The vendor attribute accepts at most 30 data bytes per write.  The
     * blocks we change (Design Capacity, Design Voltage, ...) start at the
     * beginning of 0x929f, and the caller has already read the block, so the
     * bytes past the write are already correct on the chip. */
    if (n > 30)
        n = 30;
    used = (size_t)snprintf(line, sizeof(line), "0x%04x", addr);
    for (unsigned i = 0; i < n && used + 4 < sizeof(line); i++)
        used += (size_t)snprintf(line + used, sizeof(line) - used, " %02x",
                                 data[i]);
    return native_write("native_dm_write", line, 8, err, err_len);
}

int bq27220_df_write(BatteryI2c *io, uint16_t addr, const uint8_t data[32],
                     uint8_t len, char *err, size_t err_len)
{
    if (native_dir() && native_df_write(addr, data, len, err, err_len) == 0)
        return 0;
    /* Fall through to the raw block write.  The vendor attribute fails with
     * EIO more often than the direct path does, and both write the same
     * block while the gauge is in FULL ACCESS + CONFIG UPDATE. */
    return raw_df_write(io, addr, data, len, err, err_len);
}

/* ------------------------------------------------------------------- F4 */

double bq27xxx_f4_decode(const uint8_t b[4])
{
    int exp = (int)b[0] - 128;
    double mant = (double)(b[1] & 0x7f) + (double)b[2] / 256.0 +
                  (double)b[3] / 65536.0;
    double value = (mant + 128.0) / ldexp(1.0, 8 - exp);
    if (b[1] & 0x80)
        value = -value;
    return value;
}

void bq27xxx_f4_encode(double value, uint8_t out[4])
{
    int negative = value < 0.0;
    double mod = negative ? -value : value;
    int exp = 0;
    double t;

    if (mod == 0.0) {
        memset(out, 0, 4);
        return;
    }
    /* Normalize into [0.5, 1.0), exactly like TI's floating2Byte(). */
    t = mod * (1.0 + ldexp(1.0, -25));
    while (t < 0.5) {
        t *= 2.0;
        exp--;
    }
    while (t >= 1.0) {
        t /= 2.0;
        exp++;
    }
    if (exp > 127)
        exp = 127;
    if (exp < -128)
        exp = -128;

    t = ldexp(mod, 8 - exp) - 128.0;
    int byte2 = (int)floor(t);
    t = 256.0 * (t - (double)byte2);
    int byte1 = (int)floor(t);
    t = 256.0 * (t - (double)byte1);
    int byte0 = (int)floor(t);

    out[0] = (uint8_t)(exp + 128);
    out[1] = (uint8_t)(byte2 | (negative ? 0x80 : 0x00));
    out[2] = (uint8_t)byte1;
    out[3] = (uint8_t)byte0;
}

/* --------------------------------------------------------------- BQ25895 */

int bq25895_read(BatteryI2c *io, uint8_t reg, uint8_t *val,
                 char *err, size_t err_len)
{
    uint8_t r = reg;
    if (!val)
        return -1;
    return i2c_xfer(io, BQ25895_ADDR, &r, 1, val, 1, err, err_len);
}

int bq25895_write(BatteryI2c *io, uint8_t reg, uint8_t val,
                  char *err, size_t err_len)
{
    uint8_t w[2] = { reg, val };
    if (i2c_write(io, BQ25895_ADDR, w, sizeof(w), err, err_len) < 0)
        return -1;
    usleep(15000);
    return 0;
}

int bq25895_update(BatteryI2c *io, uint8_t reg, uint8_t mask, uint8_t value,
                   char *err, size_t err_len)
{
    uint8_t old = 0, now = 0, want;

    if (bq25895_read(io, reg, &old, err, err_len) < 0)
        return -1;
    want = (uint8_t)((old & ~mask) | (value & mask));
    if (want == old)
        return 0;
    if (bq25895_write(io, reg, want, err, err_len) < 0)
        return -1;
    usleep(20000);
    if (bq25895_read(io, reg, &now, err, err_len) < 0) {
        bq25895_write(io, reg, old, NULL, 0);
        return -1;
    }
    if ((now & mask) != (want & mask)) {
        set_err(err, err_len,
                "charger register 0x%02x readback 0x%02x, expected 0x%02x; "
                "restored 0x%02x", reg, now, want, old);
        bq25895_write(io, reg, old, NULL, 0);
        return -1;
    }
    return 0;
}
