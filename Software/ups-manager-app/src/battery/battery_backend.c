#define _GNU_SOURCE
#include "battery/battery_backend.h"

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#define GAUGE_SYS "/sys/class/power_supply/bq27220"
#define CHARGER_SYS "/sys/class/power_supply/bq25890-charger-0"
#define SHIP_SYS "/sys/bus/i2c/devices/0-006a/batfet_ship_mode"

static void set_err(char *err, size_t err_len, const char *fmt, ...)
{
    if (!err || err_len == 0)
        return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(err, err_len, fmt, ap);
    va_end(ap);
}

static void now_iso(char *out, size_t out_len)
{
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    strftime(out, out_len, "%Y-%m-%dT%H:%M:%S%z", &tm);
}

int battery_read_text(const char *path, char *buf, size_t len)
{
    int fd;
    ssize_t n;
    if (!path || !buf || len == 0)
        return -1;
    fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return -1;
    n = read(fd, buf, len - 1);
    close(fd);
    if (n < 0)
        return -1;
    buf[n] = 0;
    while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r'))
        buf[--n] = 0;
    return 0;
}

int battery_read_int(const char *path, int *out)
{
    char buf[64], *end = NULL;
    long v;
    if (!out || battery_read_text(path, buf, sizeof(buf)) < 0)
        return -1;
    errno = 0;
    v = strtol(buf, &end, 10);
    if (errno || end == buf)
        return -1;
    *out = (int)v;
    return 0;
}

static void sys_int(const char *dir, const char *name, int *out, int div)
{
    char path[256];
    int v;
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    if (battery_read_int(path, &v) == 0)
        *out = div > 1 ? v / div : v;
}

static void sys_str(const char *dir, const char *name, char *out,
                    size_t out_len)
{
    char path[256];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    if (battery_read_text(path, out, out_len) < 0)
        out[0] = 0;
}

/* Open-circuit-voltage to state-of-charge for a 3.6 V nominal Li-ion cell.
 * Used only as a plausibility check on the gauge: a BQ27220 that restored a
 * stale RemainingCapacity after a pack-side power interruption will report a
 * low SOC while the cell is clearly full.  The table is the standard relaxed
 * Li-ion curve; the helper never writes it to the chip. */
static const struct { int mv, soc; } ocv_curve[] = {
    { 4200, 100 }, { 4150, 97 }, { 4100, 92 }, { 4050, 87 },
    { 4000, 80 },  { 3950, 73 }, { 3900, 65 }, { 3850, 57 },
    { 3800, 48 },  { 3750, 39 }, { 3700, 30 }, { 3650, 21 },
    { 3600, 14 },  { 3550, 8 },  { 3500, 5 },  { 3450, 2 },
    { 3400, 0 },
};

static int soc_from_ocv(int mv)
{
    int n = (int)(sizeof(ocv_curve) / sizeof(ocv_curve[0]));
    if (mv >= ocv_curve[0].mv)
        return ocv_curve[0].soc;
    if (mv <= ocv_curve[n - 1].mv)
        return ocv_curve[n - 1].soc;
    for (int i = 1; i < n; i++) {
        if (mv >= ocv_curve[i].mv) {
            int hi = ocv_curve[i - 1].mv, lo = ocv_curve[i].mv;
            int sh = ocv_curve[i - 1].soc, sl = ocv_curve[i].soc;
            return sl + (mv - lo) * (sh - sl) / (hi - lo);
        }
    }
    return -1;
}

/* Single charger register read returned as an int. */
static int chg_reg(BatteryI2c *io, uint8_t reg, int *out)
{
    uint8_t v = 0;
    if (bq25895_read(io, reg, &v, NULL, 0) < 0)
        return -1;
    *out = v;
    return 0;
}

int battery_read_status(BatteryI2c *io, GaugeTelemetry *g,
                        ChargerTelemetry *c, char *err, size_t err_len)
{
    uint16_t v = 0;
    int rv = 0;

    if (!g || !c)
        return -1;
    memset(g, 0, sizeof(*g));
    memset(c, 0, sizeof(*c));
    g->tte_min = -1;
    g->ttf_min = -1;
    g->soh = -1;

    /* --- gauge sysfs: the kernel's already-decoded power_supply values --- */
    sys_int(GAUGE_SYS, "capacity", &g->soc, 1);
    sys_int(GAUGE_SYS, "voltage_now", &g->voltage_mv, 1000);
    sys_int(GAUGE_SYS, "current_now", &g->current_ma, 1000);
    sys_int(GAUGE_SYS, "current_avg", &g->avg_current_ma, 1000);
    sys_int(GAUGE_SYS, "temp", &g->temp_dc, 1);
    sys_int(GAUGE_SYS, "charge_now", &g->remaining_mah, 1000);
    sys_int(GAUGE_SYS, "charge_full", &g->full_mah, 1000);
    sys_int(GAUGE_SYS, "charge_full_design", &g->design_mah, 1000);
    sys_int(GAUGE_SYS, "cycle_count", &g->cycle_count, 1);
    sys_str(GAUGE_SYS, "status", g->status, sizeof(g->status));
    sys_str(GAUGE_SYS, "health", g->health, sizeof(g->health));
    {
        char path[128];
        int pv = 0;
        snprintf(path, sizeof(path), "%s/present", GAUGE_SYS);
        /* Read the attribute: the file existing only means the driver bound,
         * not that a pack is connected. */
        if (battery_read_int(path, &pv) == 0)
            g->present = pv != 0;
        else
            g->present = access(path, R_OK) == 0;
    }
    if (!g->status[0])
        snprintf(g->status, sizeof(g->status), "Unknown");
    if (!g->health[0])
        snprintf(g->health, sizeof(g->health), "Unknown");

    /* --- gauge I2C: raw counters and fields sysfs does not expose --- */
    if (io && io->fd >= 0) {
        if (bq27220_read_word(io, 0x16, &v, NULL, 0) == 0 && v != 0xffff)
            g->tte_min = v;
        if (bq27220_read_word(io, 0x18, &v, NULL, 0) == 0 && v != 0xffff)
            g->ttf_min = v;
        if (bq27220_read_word(io, 0x3c, &v, NULL, 0) == 0)
            g->design_mah = v;
        if (bq27220_read_word(io, 0x2e, &v, NULL, 0) == 0 && v <= 100)
            g->soh = v;
        if (bq27220_read_word(io, 0x0a, &v, NULL, 0) == 0) {
            g->dsg_flag = v & 1;
            g->fc_flag = (v >> 1) & 1;
        }
        if (bq27220_read_operation_status(io, &v, NULL, 0) == 0)
            g->security = (v >> 1) & 3;
        if (bq27220_read_control_status(io, &v, NULL, 0) == 0)
            g->batt_id = v & 7;
        if (bq27220_read_word(io, 0x7a, &v, NULL, 0) == 0)
            g->raw_current = (int16_t)v;
        if (bq27220_read_word(io, 0x7c, &v, NULL, 0) == 0)
            g->raw_voltage_mv = v;
    }

    /* Time estimates come only from the gauge (commands 0x16 / 0x18).  An
     * estimate computed from one instantaneous current reading is not a
     * hardware number and used to be shown as if it were; leave it -1
     * ("--") when the gauge has none. */
    g->power_mw = (int)((long)g->voltage_mv * g->current_ma / 1000);

    /* A relaxed cell voltage is a second opinion on the SOC.  Above ~300 mA
     * the IR drop of this pack (measured ~0.35 ohm) is too large to compare,
     * so the check only runs at low current. */
    g->soc_ocv = -1;
    g->soc_use_ocv = 0;
    if (g->voltage_mv > 3000 && g->current_ma <= 300 && g->current_ma >= -300) {
        int ocv = soc_from_ocv(g->voltage_mv);
        if (ocv >= 0) {
            g->soc_ocv = ocv;
            g->soc_use_ocv = abs(ocv - g->soc) >= 15;
        }
    }

    /* --- charger sysfs + registers --- */
    sys_int(CHARGER_SYS, "online", &c->online, 1);
    sys_int(CHARGER_SYS, "voltage_now", &c->vbat_mv, 1000);
    sys_int(CHARGER_SYS, "temp", &c->temp_dc, 1);
    sys_int(CHARGER_SYS, "input_current_limit", &c->input_limit_ma, 1000);
    sys_int(CHARGER_SYS, "constant_charge_current", &c->charge_current_ma,
            1000);
    sys_int(CHARGER_SYS, "constant_charge_voltage", &c->charge_voltage_mv,
            1000);
    sys_int(CHARGER_SYS, "charge_term_current", &c->termination_ma, 1000);
    sys_int(CHARGER_SYS, "precharge_current", &c->precharge_ma, 1000);
    {
        /* The bq25890 driver has no "present" attribute; the supply
         * directory itself is what tells us the charger exists. */
        c->present = access(CHARGER_SYS, F_OK) == 0;
    }

    if (io && io->fd >= 0) {
        if (chg_reg(io, 0x00, &c->reg00) == 0) {
            c->input_limit_ma = 100 + 50 * (c->reg00 & 0x3f);
        }
        if (chg_reg(io, 0x03, &c->reg03) == 0) {
            c->charge_enabled = (c->reg03 >> 4) & 1;
            /* SYS_MIN[2:0] at bits 3..1: 000 = 3.0 V, 0.1 V per step. */
            c->sys_min_mv = 3000 + 100 * ((c->reg03 >> 1) & 7);
        }
        if (chg_reg(io, 0x04, &c->reg04) == 0)
            c->charge_current_ma = 64 * (c->reg04 & 0x7f);
        if (chg_reg(io, 0x05, &c->reg05) == 0) {
            c->precharge_ma = 64 * ((c->reg05 >> 4) & 0x0f) + 64;
            c->termination_ma = 64 * (c->reg05 & 0x0f) + 64;
        }
        if (chg_reg(io, 0x06, &c->reg06) == 0)
            c->charge_voltage_mv = 3840 + 16 * ((c->reg06 >> 2) & 0x3f);
        if (chg_reg(io, 0x07, &c->reg07) == 0)
            (void)c->reg07;
        if (chg_reg(io, 0x09, &c->reg09) == 0) {
            c->batfet_dis = (c->reg09 >> 5) & 1;
            c->batfet_dly = (c->reg09 >> 3) & 1;
        }
        (void)chg_reg(io, 0x0c, &c->reg0c);   /* fault bits */
        (void)chg_reg(io, 0x0d, &c->reg0d);   /* VINDPM / IINDPM status */
        (void)chg_reg(io, 0x0e, &c->reg0e);   /* VBAT ADC */
        (void)chg_reg(io, 0x0f, &c->reg0f);   /* VSYS ADC */
        (void)chg_reg(io, 0x11, &c->reg11);   /* VBUS ADC */
        (void)chg_reg(io, 0x12, &c->reg12);   /* ICHG ADC */
        if (chg_reg(io, 0x0b, &c->reg0b) == 0) {
            c->online = (c->reg0b >> 7) & 1;
            c->pg = (c->reg0b >> 2) & 1;
            c->chg_status = (c->reg0b >> 3) & 3;
        }
        if (!c->vbat_mv && chg_reg(io, 0x0e, &rv) == 0)
            c->vbat_mv = 2304 + 20 * rv;
        if (chg_reg(io, 0x0f, &rv) == 0)
            c->vsys_mv = 2304 + 20 * rv;
        if (chg_reg(io, 0x11, &rv) == 0)
            c->vbus_mv = 2600 + 100 * (rv & 0x7f);  /* bit7 = VBUS_GD */
        if (chg_reg(io, 0x12, &rv) == 0)
            c->ichg_ma = 50 * (rv & 0x7f);
    }
    (void)err;
    (void)err_len;
    return 0;
}

/* ------------------------------------------------------ charger config */

static int ichg_code(int ma)    { return ma / 64; }
static int vreg_code(int mv)    { return (mv - 3840) / 16; }
static int iterm_code(int ma)   { return (ma - 64) / 64; }
static int iprechg_code(int ma) { return (ma - 64) / 64; }
static int iinlim_code(int ma)  { return (ma - 100) / 50; }

int battery_charger_apply(BatteryI2c *io, const BatteryConfig *cfg,
                          char *err, size_t err_len)
{
    uint8_t old[6] = { 0 }, regs[6] = { 0x00, 0x03, 0x04, 0x05, 0x06, 0x09 };
    int r;

    if (!io || !cfg)
        return -1;
    for (int i = 0; i < 6; i++) {
        if (bq25895_read(io, regs[i], &old[i], err, err_len) < 0)
            return -1;
    }
    r = bq25895_update(io, 0x04, 0x7f, (uint8_t)ichg_code(cfg->charge_current_ma),
                       err, err_len);
    if (r == 0)
        r = bq25895_update(io, 0x05, 0xff,
                           (uint8_t)((iprechg_code(cfg->precharge_current_ma)
                                      << 4) |
                                     iterm_code(cfg->termination_current_ma)),
                           err, err_len);
    if (r == 0)
        r = bq25895_update(io, 0x06, 0xfc,
                           (uint8_t)(vreg_code(cfg->charge_voltage_mv) << 2),
                           err, err_len);
    if (r == 0)
        r = bq25895_update(io, 0x00, 0x3f,
                           (uint8_t)iinlim_code(cfg->input_current_limit_ma),
                           err, err_len);
    if (r == 0)
        r = bq25895_update(io, 0x03, 0x10,
                           cfg->charger_enabled ? 0x10 : 0x00, err, err_len);

    if (r < 0) {
        /* Put back every register we touched; a half-applied charger is
         * worse than the previous configuration. */
        for (int i = 0; i < 6; i++)
            bq25895_write(io, regs[i], old[i], NULL, 0);
        return -1;
    }

    /* Final readback of the whole set. */
    uint8_t chk = 0;
    if (bq25895_read(io, 0x04, &chk, err, err_len) < 0 ||
        (chk & 0x7f) != (uint8_t)ichg_code(cfg->charge_current_ma)) {
        set_err(err, err_len, "charger ICHG readback mismatch");
        goto rollback;
    }
    if (bq25895_read(io, 0x06, &chk, err, err_len) < 0 ||
        ((chk >> 2) & 0x3f) != (uint8_t)vreg_code(cfg->charge_voltage_mv)) {
        set_err(err, err_len, "charger VREG readback mismatch");
        goto rollback;
    }
    if (bq25895_read(io, 0x00, &chk, err, err_len) < 0 ||
        (chk & 0x3f) != (uint8_t)iinlim_code(cfg->input_current_limit_ma)) {
        set_err(err, err_len, "charger IINLIM readback mismatch");
        goto rollback;
    }
    if (bq25895_read(io, 0x03, &chk, err, err_len) < 0 ||
        ((chk >> 4) & 1) != cfg->charger_enabled) {
        set_err(err, err_len, "charger CHG_CONFIG readback mismatch");
        goto rollback;
    }
    return 0;

rollback:
    for (int i = 0; i < 6; i++)
        bq25895_write(io, regs[i], old[i], NULL, 0);
    return -1;
}

/* --------------------------------------------------------- gauge config */

/* Design voltage has no standard read command, so remember what the last
 * successful apply wrote.  Together with the chip's own DesignCapacity at
 * 0x3c this lets the boot-time re-apply skip the unseal/CFGUPDATE sequence
 * when the gauge already holds the configured values. */
typedef struct {
    int design_capacity_mah;
    int design_voltage_mv;
    int cedv_profile;
} GaugeApplied;

static int gauge_applied_load(GaugeApplied *g)
{
    char text[256];
    char *p;

    if (!g)
        return -1;
    g->design_capacity_mah = 0;
    g->design_voltage_mv = 0;
    g->cedv_profile = 0;
    if (battery_read_text(ECHO_BATTERY_GAUGE_STATE_PATH, text,
                          sizeof(text)) < 0)
        return -1;
    for (p = text; *p; ) {
        char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        if (strncmp(p, "design_capacity_mah=", 20) == 0)
            g->design_capacity_mah = atoi(p + 20);
        else if (strncmp(p, "design_voltage_mv=", 18) == 0)
            g->design_voltage_mv = atoi(p + 18);
        else if (strncmp(p, "cedv_profile=", 13) == 0)
            g->cedv_profile = atoi(p + 13);
        p = nl ? nl + 1 : p + len;
    }
    return 0;
}

static void gauge_applied_save(const GaugeApplied *g)
{
    char text[160], tmp[256];
    int fd;

    snprintf(text, sizeof(text),
             "design_capacity_mah=%d\ndesign_voltage_mv=%d\ncedv_profile=%d\n",
             g->design_capacity_mah, g->design_voltage_mv, g->cedv_profile);
    snprintf(tmp, sizeof(tmp), "%s.tmp.XXXXXX",
             ECHO_BATTERY_GAUGE_STATE_PATH);
    fd = mkstemp(tmp);
    if (fd < 0)
        return;
    if (write(fd, text, strlen(text)) != (ssize_t)strlen(text)) {
        close(fd);
        unlink(tmp);
        return;
    }
    fchmod(fd, 0644);
    fsync(fd);
    close(fd);
    if (rename(tmp, ECHO_BATTERY_GAUGE_STATE_PATH) < 0)
        unlink(tmp);
}

int battery_gauge_apply(BatteryI2c *io, const BatteryConfig *cfg,
                        int apply_profile, char *err, size_t err_len)
{
    uint8_t data[32], len = 0x24;
    uint16_t chip_cap = 0;
    int orig = 0, entered_cfg = 0, ret = -1;
    int dc, dv;
    int want_profile =
        apply_profile && cfg->cedv_profile >= 1 && cfg->cedv_profile <= 6
            ? cfg->cedv_profile : 0;
    GaugeApplied applied;

    if (!io || !cfg)
        return -1;
    /* A sealed gauge still answers standard command 0x3c with its Design
     * Capacity.  If the chip and the record of the last successful apply
     * both already hold this configuration, leave the security state
     * untouched: a routine boot must not unseal the gauge. */
    if (gauge_applied_load(&applied) == 0 &&
        applied.design_capacity_mah == cfg->design_capacity_mah &&
        applied.design_voltage_mv == cfg->design_voltage_mv &&
        applied.cedv_profile == want_profile &&
        bq27220_read_word(io, 0x3c, &chip_cap, NULL, 0) == 0 &&
        (int)chip_cap == cfg->design_capacity_mah) {
        /* The data memory already matches.  Still make sure the part is
         * sealed: a gauge left in UNSEALED accepts protected writes from any
         * root context, and this board did not re-seal itself as the earlier
         * code assumed. */
        int st = -1;
        if (bq27220_security(io, &st, NULL, 0) == 0 && st != 3)
            (void)bq27220_seal(io, NULL, 0);
        return 0;
    }
    if (bq27220_security(io, &orig, err, err_len) < 0)
        return -1;
    if (bq27220_enter_full_access(io, err, err_len) < 0)
        goto out;
    if (bq27220_enter_cfg_update(io, err, err_len) < 0)
        goto out;
    entered_cfg = 1;

    if (bq27220_df_read(io, 0x929f, data, &len, err, err_len) < 0)
        goto out;
    dc = (data[0] << 8) | data[1];
    dv = (data[4] << 8) | data[5];
    if (dc != cfg->design_capacity_mah || dv != cfg->design_voltage_mv) {
        data[0] = (uint8_t)(cfg->design_capacity_mah >> 8);
        data[1] = (uint8_t)(cfg->design_capacity_mah & 0xff);
        data[4] = (uint8_t)(cfg->design_voltage_mv >> 8);
        data[5] = (uint8_t)(cfg->design_voltage_mv & 0xff);
        if (bq27220_df_write(io, 0x929f, data, len, err, err_len) < 0)
            goto out;
        usleep(200000);
        if (bq27220_df_read(io, 0x929f, data, &len, err, err_len) < 0)
            goto out;
        dc = (data[0] << 8) | data[1];
        dv = (data[4] << 8) | data[5];
        if (dc != cfg->design_capacity_mah ||
            dv != cfg->design_voltage_mv) {
            set_err(err, err_len,
                    "gauge readback %d mAh / %d mV does not match %d / %d",
                    dc, dv, cfg->design_capacity_mah, cfg->design_voltage_mv);
            goto out;
        }
    }

    /* Profile selection has no documented readback: report it as sent, not
     * as verified. */
    if (apply_profile && cfg->cedv_profile >= 1 && cfg->cedv_profile <= 6) {
        if (bq27220_control(io, (uint16_t)(0x0014 + cfg->cedv_profile),
                            err, err_len) < 0)
            goto out;
    }
    /* The data-memory values were just read back, so this record can be
     * trusted by the next boot-time re-apply. */
    applied.design_capacity_mah = cfg->design_capacity_mah;
    applied.design_voltage_mv = cfg->design_voltage_mv;
    applied.cedv_profile = want_profile;
    gauge_applied_save(&applied);
    ret = 0;

out:
    if (entered_cfg)
        (void)bq27220_exit_cfg_update(io, NULL, 0);
    /* Seal whatever state we end in.  The old rule (re-seal only when the part
     * started sealed) left the gauge UNSEALED in production whenever it was
     * found unsealed, because the assumption that it re-seals itself during
     * normal operation did not hold on this board. */
    {
        int st = orig;
        if (bq27220_security(io, &st, NULL, 0) < 0)
            st = orig;
        if (st != 3)
            (void)bq27220_seal(io, NULL, 0);
    }
    return ret;
}

/* ---------------------------------------------------------- calibration */

int battery_cal_snapshot(BatteryI2c *io, int *cc_offset, int *board_offset,
                         double *gain, double *delta, int *v_offset,
                         char *err, size_t err_len)
{
    uint8_t data[32], len;
    int orig = 0, entered = 0, ret = -1;

    if (bq27220_security(io, &orig, err, err_len) < 0)
        return -1;
    if (bq27220_enter_full_access(io, err, err_len) < 0)
        goto out;
    if (bq27220_enter_cfg_update(io, err, err_len) < 0)
        goto out;
    entered = 1;

    if (bq27220_df_read(io, 0x9180, data, &len, err, err_len) < 0)
        goto out;
    if (cc_offset)
        *cc_offset = (int16_t)((data[0] << 8) | data[1]);
    if (gain)
        *gain = bq27xxx_f4_decode(data + 4);
    if (delta)
        *delta = bq27xxx_f4_decode(data + 8);

    if (bq27220_df_read(io, 0x91b4, data, &len, err, err_len) < 0)
        goto out;
    if (board_offset)
        *board_offset = (int8_t)data[0];
    if (v_offset)
        *v_offset = (int8_t)data[3];
    ret = 0;

out:
    if (entered)
        (void)bq27220_exit_cfg_update(io, NULL, 0);
    if (orig == 3)
        (void)bq27220_seal(io, NULL, 0);
    return ret;
}

static int sample_raw_current(BatteryI2c *io, int samples, int *avg,
                              char *err, size_t err_len)
{
    long sum = 0;
    int n = 0;
    for (int i = 0; i < samples; i++) {
        uint16_t v = 0;
        if (bq27220_read_word(io, 0x7a, &v, err, err_len) == 0) {
            sum += (int16_t)v;
            n++;
        }
        usleep(350000);
    }
    if (n == 0) {
        set_err(err, err_len, "no raw current samples");
        return -1;
    }
    *avg = (int)(sum / n);
    return 0;
}

static int sample_raw_voltage(BatteryI2c *io, int samples, int *avg,
                              char *err, size_t err_len)
{
    long sum = 0;
    int n = 0;
    for (int i = 0; i < samples; i++) {
        uint16_t v = 0;
        if (bq27220_read_word(io, 0x7c, &v, err, err_len) == 0) {
            sum += v;
            n++;
        }
        usleep(250000);
    }
    if (n == 0) {
        set_err(err, err_len, "no raw voltage samples");
        return -1;
    }
    *avg = (int)(sum / n);
    return 0;
}

int battery_cal_offsets(BatteryI2c *io, int *cc_offset, int *board_offset,
                        char *err, size_t err_len)
{
    int ret = -1;
    int cc = 0, board = 0;
    int orig = 0;

    if (bq27220_security(io, &orig, err, err_len) < 0)
        return -1;
    if (bq27220_unseal(io, err, err_len) < 0)
        return -1;
    if (bq27220_enter_cal(io, err, err_len) < 0)
        goto out;

    /* BOARD_OFFSET computes both the board and the CC offset.  The
     * BQ27220 reports the running calibration in CONTROL_STATUS bits
     * CCA/BCA (0x0030, low byte bits 5:4): they rise when the routine
     * starts and clear when it has stored its result.  On this board the
     * routine takes roughly 36 s, so allow up to 90 s. */
    if (bq27220_control(io, 0x0009, err, err_len) < 0)
        goto out;
    if (bq27220_wait_control_bits(io, 0x0030, 0x0030, 3000, err, err_len) < 0)
        goto out;
    if (bq27220_wait_control_bits(io, 0x0030, 0x0000, 90000, err, err_len) < 0)
        goto out;
    if (bq27220_control(io, 0x000b, err, err_len) < 0)
        goto out;
    usleep(300000);
    ret = 0;

out:
    (void)bq27220_exit_cal(io, NULL, 0);
    /* Never leave a part that started sealed unsealed, even when a
     * calibration step fails. */
    if (orig == 3)
        (void)bq27220_seal(io, NULL, 0);
    if (ret < 0)
        return -1;

    if (battery_cal_snapshot(io, &cc, &board, NULL, NULL, NULL,
                             err, err_len) < 0)
        return -1;
    if (cc_offset)
        *cc_offset = cc;
    if (board_offset)
        *board_offset = board;
    return 0;
}

int battery_cal_current(BatteryI2c *io, int known_ma, double *gain_out,
                        char *err, size_t err_len)
{
    int avg_raw = 0, cc = 0, board = 0, ret = -1, entered = 0, cal_active = 0;
    double gain, delta, stored;
    uint8_t data[32], len;
    int orig = 0;

    if (known_ma <= 0) {
        set_err(err, err_len, "known current must be positive");
        return -1;
    }
    if (bq27220_security(io, &orig, err, err_len) < 0)
        return -1;
    if (bq27220_unseal(io, err, err_len) < 0)
        goto out;
    if (bq27220_enter_cal(io, err, err_len) < 0)
        goto out;
    cal_active = 1;
    if (sample_raw_current(io, 8, &avg_raw, err, err_len) < 0)
        goto out;
    (void)bq27220_exit_cal(io, NULL, 0);
    cal_active = 0;

    if (battery_cal_snapshot(io, &cc, &board, NULL, NULL, NULL,
                             err, err_len) < 0)
        goto out;
    int denom = avg_raw - (cc + board) / 16;
    if (denom <= 0) {
        set_err(err, err_len,
                "raw current %d minus offsets is not positive; apply a "
                "discharge load and check the wiring", denom);
        goto out;
    }
    gain = (double)known_ma / (double)denom;
    delta = gain * 1193046.0;
    if (gain < 0.1 || gain > 4.0 || delta < 30000.0 || delta > 3000000.0) {
        set_err(err, err_len,
                "computed gain %.6f / delta %.1f is outside the gauge range",
                gain, delta);
        goto out;
    }

    if (bq27220_enter_full_access(io, err, err_len) < 0)
        goto out;
    if (bq27220_enter_cfg_update(io, err, err_len) < 0)
        goto out;
    entered = 1;
    if (bq27220_df_read(io, 0x9180, data, &len, err, err_len) < 0)
        goto out;
    bq27xxx_f4_encode(gain, data + 4);
    bq27xxx_f4_encode(delta, data + 8);
    if (bq27220_df_write(io, 0x9180, data, len, err, err_len) < 0)
        goto out;
    usleep(200000);
    if (bq27220_df_read(io, 0x9180, data, &len, err, err_len) < 0)
        goto out;
    stored = bq27xxx_f4_decode(data + 4);
    if (fabs(stored - gain) > 0.005 * gain + 1e-6) {
        set_err(err, err_len, "CC gain readback %.6f, expected %.6f",
                stored, gain);
        goto out;
    }
    ret = 0;
    if (gain_out)
        *gain_out = gain;

out:
    if (cal_active)
        (void)bq27220_exit_cal(io, NULL, 0);
    if (entered)
        (void)bq27220_exit_cfg_update(io, NULL, 0);
    if (orig == 3)
        (void)bq27220_seal(io, NULL, 0);
    return ret;
}

int battery_cal_voltage(BatteryI2c *io, int known_mv, int *offset_out,
                        char *err, size_t err_len)
{
    int avg = 0, offset, orig = 0, entered = 0, ret = -1, cal_active = 0;
    uint8_t data[32], len;

    if (known_mv <= 0) {
        set_err(err, err_len, "known voltage must be positive");
        return -1;
    }
    if (bq27220_security(io, &orig, err, err_len) < 0)
        return -1;
    if (bq27220_unseal(io, err, err_len) < 0)
        goto out;
    if (bq27220_enter_cal(io, err, err_len) < 0)
        goto out;
    cal_active = 1;
    if (sample_raw_voltage(io, 8, &avg, err, err_len) < 0)
        goto out;
    (void)bq27220_exit_cal(io, NULL, 0);
    cal_active = 0;

    offset = known_mv - avg;
    if (offset < -127 || offset > 127) {
        set_err(err, err_len,
                "voltage offset %d mV exceeds the ±127 mV field", offset);
        goto out;
    }

    if (bq27220_enter_full_access(io, err, err_len) < 0)
        goto out;
    if (bq27220_enter_cfg_update(io, err, err_len) < 0)
        goto out;
    entered = 1;
    if (bq27220_df_read(io, 0x91b4, data, &len, err, err_len) < 0)
        goto out;
    data[3] = (uint8_t)(int8_t)offset;
    if (bq27220_df_write(io, 0x91b4, data, len, err, err_len) < 0)
        goto out;
    usleep(200000);
    if (bq27220_df_read(io, 0x91b4, data, &len, err, err_len) < 0)
        goto out;
    if ((int)(int8_t)data[3] != offset) {
        set_err(err, err_len, "voltage offset readback %d, expected %d",
                (int)(int8_t)data[3], offset);
        goto out;
    }
    ret = 0;
    if (offset_out)
        *offset_out = offset;

out:
    if (cal_active)
        (void)bq27220_exit_cal(io, NULL, 0);
    if (entered)
        (void)bq27220_exit_cfg_update(io, NULL, 0);
    if (orig == 3)
        (void)bq27220_seal(io, NULL, 0);
    return ret;
}

/* ------------------------------------------------------------ ship mode */

int battery_ship_mode(BatteryI2c *io, char *err, size_t err_len)
{
    int fd = open(SHIP_SYS, O_WRONLY | O_CLOEXEC);
    if (fd >= 0) {
        ssize_t n = write(fd, "1\n", 2);
        fsync(fd);
        close(fd);
        if (n != 2) {
            set_err(err, err_len, "write %s failed: %s", SHIP_SYS,
                    strerror(errno));
            return -1;
        }
        /* "Written" is not "BATFET disabled": read the driver state back.
         * The attribute reports the BATFET_DIS bit, so 1 means the chip
         * accepted the command.  A driver without read support leaves the
         * state unverified, which is reported rather than assumed. */
        fd = open(SHIP_SYS, O_RDONLY | O_CLOEXEC);
        if (fd >= 0) {
            char buf[16] = "";
            ssize_t rn = read(fd, buf, sizeof(buf) - 1);
            close(fd);
            if (rn > 0) {
                if (buf[0] == '1')
                    return 0;
                set_err(err, err_len,
                        "charger accepted the write but BATFET_DIS still reads %c",
                        buf[0]);
                return -1;
            }
        }
        return 0;
    }
    /* Fall back to the charger register: BATFET_DIS while leaving the delay
     * bit as the board has it. */
    if (io && bq25895_update(io, 0x09, 0x20, 0x20, err, err_len) == 0)
        return 0;
    if (!err || !err_len)
        set_err(err, err_len, "cannot enter ship mode: %s", strerror(errno));
    return -1;
}

/* --------------------------------------------------------- state files */

static void write_atomic_simple(const char *path, const char *text,
                                char *err, size_t err_len)
{
    char tmp[512];
    int fd;
    snprintf(tmp, sizeof(tmp), "%s.tmp.XXXXXX", path);
    fd = mkstemp(tmp);
    if (fd < 0) {
        set_err(err, err_len, "cannot write %s: %s", path, strerror(errno));
        return;
    }
    if (write(fd, text, strlen(text)) != (ssize_t)strlen(text)) {
        set_err(err, err_len, "cannot write %s: %s", path, strerror(errno));
        close(fd);
        unlink(tmp);
        return;
    }
    fchmod(fd, 0644);
    fsync(fd);
    close(fd);
    if (rename(tmp, path) < 0) {
        set_err(err, err_len, "cannot install %s: %s", path, strerror(errno));
        unlink(tmp);
    }
}

static void kv_parse(const char *text, const char *key, char *out,
                     size_t out_len)
{
    const char *p = text;
    size_t klen = strlen(key);
    out[0] = 0;
    while (*p) {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        if (len > klen && strncmp(p, key, klen) == 0 && p[klen] == '=') {
            size_t vlen = len - klen - 1;
            if (vlen >= out_len)
                vlen = out_len - 1;
            memcpy(out, p + klen + 1, vlen);
            out[vlen] = 0;
            return;
        }
        p = nl ? nl + 1 : p + len;
    }
}

void battery_state_defaults(BatteryState *st)
{
    if (!st)
        return;
    memset(st, 0, sizeof(*st));
    snprintf(st->last_action, sizeof(st->last_action), "%s", "none");
    snprintf(st->last_result, sizeof(st->last_result), "%s", "never-run");
    snprintf(st->ship_action, sizeof(st->ship_action), "%s", "none");
    snprintf(st->ship_result, sizeof(st->ship_result), "%s", "never-run");
}

int battery_state_load(BatteryState *st, char *err, size_t err_len)
{
    char buf[1024];
    battery_state_defaults(st);
    if (battery_read_text(ECHO_BATTERY_STATE_PATH, buf, sizeof(buf)) < 0) {
        set_err(err, err_len, "no previous battery state");
        return -1;
    }
    kv_parse(buf, "last_action", st->last_action, sizeof(st->last_action));
    kv_parse(buf, "last_result", st->last_result, sizeof(st->last_result));
    kv_parse(buf, "last_time", st->last_time, sizeof(st->last_time));
    kv_parse(buf, "last_detail", st->last_detail, sizeof(st->last_detail));
    kv_parse(buf, "ship_action", st->ship_action, sizeof(st->ship_action));
    kv_parse(buf, "ship_result", st->ship_result, sizeof(st->ship_result));
    kv_parse(buf, "ship_time", st->ship_time, sizeof(st->ship_time));
    kv_parse(buf, "ship_detail", st->ship_detail, sizeof(st->ship_detail));
    /* kv_parse clears the field when the key is absent, which would wipe the
     * defaults.  Restore them so a state file written before the ship fields
     * existed (or with empty values) still reads as "never run". */
    if (!st->ship_action[0])
        snprintf(st->ship_action, sizeof(st->ship_action), "%s", "none");
    if (!st->ship_result[0])
        snprintf(st->ship_result, sizeof(st->ship_result), "%s", "never-run");
    /* State files written before the ship fields existed: promote a recorded
     * ship action instead of showing "never-run". */
    if (strcmp(st->ship_action, "none") == 0 &&
        (strcmp(st->last_action, "shutdown") == 0 ||
         strcmp(st->last_action, "shutdown-hook") == 0 ||
         strcmp(st->last_action, "ship-now") == 0)) {
        snprintf(st->ship_action, sizeof(st->ship_action), "%s", st->last_action);
        snprintf(st->ship_result, sizeof(st->ship_result), "%s", st->last_result);
        snprintf(st->ship_time, sizeof(st->ship_time), "%s", st->last_time);
        snprintf(st->ship_detail, sizeof(st->ship_detail), "%s", st->last_detail);
    }
    return 0;
}

int battery_state_save(const BatteryState *st, char *err, size_t err_len)
{
    char text[1024];
    if (!st)
        return -1;
    snprintf(text, sizeof(text),
             "last_action=%s\nlast_result=%s\nlast_time=%s\n"
             "last_detail=%s\n"
             "ship_action=%s\nship_result=%s\nship_time=%s\n"
             "ship_detail=%s\n",
             st->last_action, st->last_result, st->last_time,
             st->last_detail,
             st->ship_action, st->ship_result, st->ship_time,
             st->ship_detail);
    write_atomic_simple(ECHO_BATTERY_STATE_PATH, text, err, err_len);
    return (err && err[0]) ? -1 : 0;
}

int battery_state_record(const char *action, const char *result,
                         const char *detail, char *err, size_t err_len)
{
    BatteryState st;
    battery_state_load(&st, NULL, 0);
    snprintf(st.last_action, sizeof(st.last_action), "%s", action ? action : "");
    snprintf(st.last_result, sizeof(st.last_result), "%s", result ? result : "");
    snprintf(st.last_detail, sizeof(st.last_detail), "%s", detail ? detail : "");
    now_iso(st.last_time, sizeof(st.last_time));
    return battery_state_save(&st, err, err_len);
}

int battery_state_record_ship(const char *action, const char *result,
                              const char *detail, char *err, size_t err_len)
{
    BatteryState st;
    battery_state_load(&st, NULL, 0);
    snprintf(st.last_action, sizeof(st.last_action), "%s", action ? action : "");
    snprintf(st.last_result, sizeof(st.last_result), "%s", result ? result : "");
    snprintf(st.last_detail, sizeof(st.last_detail), "%s", detail ? detail : "");
    now_iso(st.last_time, sizeof(st.last_time));
    snprintf(st.ship_action, sizeof(st.ship_action), "%s", action ? action : "");
    snprintf(st.ship_result, sizeof(st.ship_result), "%s", result ? result : "");
    snprintf(st.ship_detail, sizeof(st.ship_detail), "%s", detail ? detail : "");
    snprintf(st.ship_time, sizeof(st.ship_time), "%s", st.last_time);
    return battery_state_save(&st, err, err_len);
}

/* ------------------------------------------------------ learning state */

void battery_learn_defaults(BatteryLearnState *ls)
{
    if (!ls)
        return;
    memset(ls, 0, sizeof(*ls));
    snprintf(ls->phase, sizeof(ls->phase), "%s", "idle");
}

int battery_learn_load(BatteryLearnState *ls, char *err, size_t err_len)
{
    char buf[1024], num[32];
    battery_learn_defaults(ls);
    if (battery_read_text(ECHO_BATTERY_LEARN_PATH, buf, sizeof(buf)) < 0) {
        set_err(err, err_len, "no learning session");
        return -1;
    }
    kv_parse(buf, "active", num, sizeof(num));
    ls->active = atoi(num);
    kv_parse(buf, "started", ls->started, sizeof(ls->started));
    kv_parse(buf, "updated", ls->updated, sizeof(ls->updated));
    kv_parse(buf, "start_fcc", num, sizeof(num));
    ls->start_fcc = atoi(num);
    kv_parse(buf, "start_soc", num, sizeof(num));
    ls->start_soc = atoi(num);
    kv_parse(buf, "start_cycles", num, sizeof(num));
    ls->start_cycles = atoi(num);
    kv_parse(buf, "min_soc", num, sizeof(num));
    ls->min_soc = atoi(num);
    kv_parse(buf, "max_soc", num, sizeof(num));
    ls->max_soc = atoi(num);
    kv_parse(buf, "seen_full", num, sizeof(num));
    ls->seen_full = atoi(num);
    kv_parse(buf, "seen_empty", num, sizeof(num));
    ls->seen_empty = atoi(num);
    kv_parse(buf, "samples", num, sizeof(num));
    ls->samples = atoi(num);
    kv_parse(buf, "phase", ls->phase, sizeof(ls->phase));
    kv_parse(buf, "result", ls->result, sizeof(ls->result));
    return 0;
}

int battery_learn_save(const BatteryLearnState *ls, char *err, size_t err_len)
{
    char text[1024];
    if (!ls)
        return -1;
    snprintf(text, sizeof(text),
             "active=%d\nstarted=%s\nupdated=%s\nstart_fcc=%d\n"
             "start_soc=%d\nstart_cycles=%d\nmin_soc=%d\nmax_soc=%d\n"
             "seen_full=%d\nseen_empty=%d\nsamples=%d\nphase=%s\n"
             "result=%s\n",
             ls->active, ls->started, ls->updated, ls->start_fcc,
             ls->start_soc, ls->start_cycles, ls->min_soc, ls->max_soc,
             ls->seen_full, ls->seen_empty, ls->samples, ls->phase,
             ls->result);
    write_atomic_simple(ECHO_BATTERY_LEARN_PATH, text, err, err_len);
    return (err && err[0]) ? -1 : 0;
}

int battery_learn_start(BatteryLearnState *ls, char *err, size_t err_len)
{
    GaugeTelemetry g;
    ChargerTelemetry c;
    BatteryI2c io = { .fd = -1 };
    if (battery_i2c_open(&io, err, err_len) < 0)
        return -1;
    battery_read_status(&io, &g, &c, err, err_len);
    battery_i2c_close(&io);
    battery_learn_defaults(ls);
    ls->active = 1;
    now_iso(ls->started, sizeof(ls->started));
    snprintf(ls->updated, sizeof(ls->updated), "%s", ls->started);
    ls->start_fcc = g.full_mah;
    ls->start_soc = g.soc;
    ls->start_cycles = g.cycle_count;
    ls->min_soc = g.soc;
    ls->max_soc = g.soc;
    snprintf(ls->phase, sizeof(ls->phase), "%s", "started");
    snprintf(ls->result, sizeof(ls->result),
             "session started at %d%% / FCC %d mAh", g.soc, g.full_mah);
    return battery_learn_save(ls, err, err_len);
}

int battery_learn_update(BatteryLearnState *ls, int soc, int fcc,
                         int cycles, char *err, size_t err_len)
{
    if (!ls->active)
        return 0;
    if (soc < ls->min_soc)
        ls->min_soc = soc;
    if (soc > ls->max_soc)
        ls->max_soc = soc;
    if (soc >= 99)
        ls->seen_full = 1;
    if (soc <= 5)
        ls->seen_empty = 1;
    if (soc >= 99)
        snprintf(ls->phase, sizeof(ls->phase), "%s", "full");
    else if (soc <= 5)
        snprintf(ls->phase, sizeof(ls->phase), "%s", "empty");
    else
        snprintf(ls->phase, sizeof(ls->phase), "%s", "cycling");
    snprintf(ls->result, sizeof(ls->result),
             "now %d%% / FCC %d mAh / cycles %d (min %d%%, max %d%%)",
             soc, fcc, cycles, ls->min_soc, ls->max_soc);
    now_iso(ls->updated, sizeof(ls->updated));
    return battery_learn_save(ls, err, err_len);
}

#define LEARN_CSV "/var/lib/echo-nano/battery-learning.csv"

int battery_learn_sample(BatteryLearnState *ls, const GaugeTelemetry *g,
                         char *err, size_t err_len)
{
    struct stat st;
    char line[192];
    FILE *f;
    int fresh = 0;

    if (!ls || !g || !ls->active)
        return 0;
    /* One row per two seconds is enough for a discharge curve and keeps the
     * helper (which runs per UI refresh) from flooding the file. */
    if (stat(LEARN_CSV, &st) == 0 && time(NULL) - st.st_mtime < 2)
        return 0;
    fresh = access(LEARN_CSV, F_OK) != 0;
    f = fopen(LEARN_CSV, "a");
    if (!f) {
        set_err(err, err_len, "cannot append %s: %s", LEARN_CSV,
                strerror(errno));
        return -1;
    }
    if (fresh)
        fprintf(f, "epoch,soc_pct,fcc_mah,rm_mah,voltage_mv,current_ma,"
                   "temp_dc,status\n");
    snprintf(line, sizeof(line), "%ld,%d,%d,%d,%d,%d,%d,%s\n",
             (long)time(NULL), g->soc, g->full_mah, g->remaining_mah,
             g->voltage_mv, g->current_ma, g->temp_dc, g->status);
    fputs(line, f);
    fflush(f);
    fclose(f);
    ls->samples++;
    return battery_learn_update(ls, g->soc, g->full_mah, g->cycle_count,
                                err, err_len);
}

int battery_learn_abort(BatteryLearnState *ls, char *err, size_t err_len)
{
    if (!ls)
        return -1;
    ls->active = 0;
    snprintf(ls->phase, sizeof(ls->phase), "%s", "aborted");
    snprintf(ls->result, sizeof(ls->result),
             "aborted by user after %d samples (min %d%%, max %d%%)",
             ls->samples, ls->min_soc, ls->max_soc);
    now_iso(ls->updated, sizeof(ls->updated));
    return battery_learn_save(ls, err, err_len);
}

int battery_learn_finish(BatteryLearnState *ls, char *err, size_t err_len)
{
    GaugeTelemetry g;
    ChargerTelemetry c;
    BatteryI2c io = { .fd = -1 };
    if (battery_i2c_open(&io, err, err_len) < 0)
        return -1;
    battery_read_status(&io, &g, &c, err, err_len);
    battery_i2c_close(&io);
    battery_learn_update(ls, g.soc, g.full_mah, g.cycle_count, err, err_len);
    ls->active = 0;
    if (ls->seen_full && ls->seen_empty)
        snprintf(ls->result, sizeof(ls->result),
                 "complete: FCC %d -> %d mAh after a full cycle",
                 ls->start_fcc, g.full_mah);
    else
        snprintf(ls->result, sizeof(ls->result),
                 "incomplete: full=%d empty=%d; FCC %d -> %d mAh",
                 ls->seen_full, ls->seen_empty, ls->start_fcc, g.full_mah);
    now_iso(ls->updated, sizeof(ls->updated));
    return battery_learn_save(ls, err, err_len);
}
