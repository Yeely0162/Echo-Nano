#define _GNU_SOURCE
#include "battery/battery_config.h"

#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#define CFG_MAX 8192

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

void battery_config_defaults(BatteryConfig *cfg)
{
    if (!cfg)
        return;
    memset(cfg, 0, sizeof(*cfg));
    cfg->version = 1;
    cfg->design_capacity_mah = 3000;
    cfg->design_voltage_mv = 3700;
    snprintf(cfg->chemistry, sizeof(cfg->chemistry), "%s", "li-ion");
    cfg->cedv_profile = 0;
    cfg->charger_enabled = 1;
    cfg->charge_current_ma = 1472;
    cfg->charge_voltage_mv = 4192;
    cfg->termination_current_ma = 64;
    cfg->precharge_current_ma = 320;
    cfg->input_current_limit_ma = 1500;
    cfg->ship_on_shutdown = 1;
    cfg->updated[0] = 0;
}

int battery_chemistry_valid(const char *value)
{
    static const char *names[] = { "li-ion", "li-po", "lifepo4", "lto",
                                   "other", NULL };
    if (!value)
        return 0;
    for (int i = 0; names[i]; i++)
        if (strcmp(value, names[i]) == 0)
            return 1;
    return 0;
}

const char *battery_chemistry_name(const char *value)
{
    return battery_chemistry_valid(value) ? value : "unknown";
}

static int parse_int(const char *v, int *out)
{
    char *end = NULL;
    long n;
    if (!v || !*v)
        return -1;
    errno = 0;
    n = strtol(v, &end, 10);
    if (errno || !end || *end != '\0' || n < -100000 || n > 100000)
        return -1;
    *out = (int)n;
    return 0;
}

int battery_config_validate(const BatteryConfig *cfg, char *err,
                            size_t err_len)
{
    if (!cfg) {
        set_err(err, err_len, "no configuration");
        return -1;
    }
    if (cfg->design_capacity_mah < CFG_DESIGN_CAP_MIN ||
        cfg->design_capacity_mah > CFG_DESIGN_CAP_MAX) {
        set_err(err, err_len, "design capacity %d mAh outside %d–%d",
                cfg->design_capacity_mah, CFG_DESIGN_CAP_MIN,
                CFG_DESIGN_CAP_MAX);
        return -1;
    }
    if (cfg->design_voltage_mv < CFG_DESIGN_VOLT_MIN ||
        cfg->design_voltage_mv > CFG_DESIGN_VOLT_MAX) {
        set_err(err, err_len, "design voltage %d mV outside %d–%d",
                cfg->design_voltage_mv, CFG_DESIGN_VOLT_MIN,
                CFG_DESIGN_VOLT_MAX);
        return -1;
    }
    if (!battery_chemistry_valid(cfg->chemistry)) {
        set_err(err, err_len, "unknown chemistry '%s'", cfg->chemistry);
        return -1;
    }
    if (cfg->cedv_profile < 0 || cfg->cedv_profile > 6) {
        set_err(err, err_len, "CEDV profile must be 0–6 (0 = unchanged)");
        return -1;
    }
    if (cfg->charger_enabled != 0 && cfg->charger_enabled != 1) {
        set_err(err, err_len, "charger_enabled must be 0 or 1");
        return -1;
    }
    if (cfg->ship_on_shutdown != 0 && cfg->ship_on_shutdown != 1) {
        set_err(err, err_len, "ship_on_shutdown must be 0 or 1");
        return -1;
    }
    if (cfg->charge_current_ma < 0 || cfg->charge_current_ma > CFG_ICHG_MAX ||
        cfg->charge_current_ma % 64 != 0) {
        set_err(err, err_len,
                "charge current must be 0–%d mA in 64 mA steps",
                CFG_ICHG_MAX);
        return -1;
    }
    if (cfg->charge_voltage_mv < CFG_VREG_MIN ||
        cfg->charge_voltage_mv > CFG_VREG_MAX ||
        (cfg->charge_voltage_mv - CFG_VREG_MIN) % 16 != 0) {
        set_err(err, err_len,
                "charge voltage must be %d–%d mV in 16 mV steps",
                CFG_VREG_MIN, CFG_VREG_MAX);
        return -1;
    }
    if (cfg->termination_current_ma < CFG_ITERM_MIN ||
        cfg->termination_current_ma > CFG_ITERM_MAX ||
        (cfg->termination_current_ma - CFG_ITERM_MIN) % 64 != 0) {
        set_err(err, err_len,
                "termination current must be %d–%d mA in 64 mA steps",
                CFG_ITERM_MIN, CFG_ITERM_MAX);
        return -1;
    }
    if (cfg->precharge_current_ma < CFG_IPRECHG_MIN ||
        cfg->precharge_current_ma > CFG_IPRECHG_MAX ||
        (cfg->precharge_current_ma - CFG_IPRECHG_MIN) % 64 != 0) {
        set_err(err, err_len,
                "precharge current must be %d–%d mA in 64 mA steps",
                CFG_IPRECHG_MIN, CFG_IPRECHG_MAX);
        return -1;
    }
    if (cfg->input_current_limit_ma < CFG_IINLIM_MIN ||
        cfg->input_current_limit_ma > CFG_IINLIM_MAX ||
        (cfg->input_current_limit_ma - CFG_IINLIM_MIN) % 50 != 0) {
        set_err(err, err_len,
                "input current limit must be %d–%d mA in 50 mA steps",
                CFG_IINLIM_MIN, CFG_IINLIM_MAX);
        return -1;
    }
    return 0;
}

int battery_config_set(BatteryConfig *cfg, const char *key, const char *value,
                       char *err, size_t err_len)
{
    int n = 0;

    if (!cfg || !key || !value)
        return -1;
    if (strcmp(key, "version") == 0) {
        if (parse_int(value, &n) < 0 || n < 1 || n > 99)
            goto bad_int;
        cfg->version = n;
        return 0;
    }
    if (strcmp(key, "design_capacity_mah") == 0) {
        if (parse_int(value, &n) < 0)
            goto bad_int;
        cfg->design_capacity_mah = n;
        return 0;
    }
    if (strcmp(key, "design_voltage_mv") == 0) {
        if (parse_int(value, &n) < 0)
            goto bad_int;
        cfg->design_voltage_mv = n;
        return 0;
    }
    if (strcmp(key, "chemistry") == 0) {
        if (!battery_chemistry_valid(value)) {
            set_err(err, err_len, "unknown chemistry '%s'", value);
            return -1;
        }
        snprintf(cfg->chemistry, sizeof(cfg->chemistry), "%s", value);
        return 0;
    }
    if (strcmp(key, "cedv_profile") == 0) {
        if (parse_int(value, &n) < 0)
            goto bad_int;
        cfg->cedv_profile = n;
        return 0;
    }
    if (strcmp(key, "charger_enabled") == 0) {
        if (parse_int(value, &n) < 0)
            goto bad_int;
        cfg->charger_enabled = n;
        return 0;
    }
    if (strcmp(key, "charge_current_ma") == 0) {
        if (parse_int(value, &n) < 0)
            goto bad_int;
        cfg->charge_current_ma = n;
        return 0;
    }
    if (strcmp(key, "charge_voltage_mv") == 0) {
        if (parse_int(value, &n) < 0)
            goto bad_int;
        cfg->charge_voltage_mv = n;
        return 0;
    }
    if (strcmp(key, "termination_current_ma") == 0) {
        if (parse_int(value, &n) < 0)
            goto bad_int;
        cfg->termination_current_ma = n;
        return 0;
    }
    if (strcmp(key, "precharge_current_ma") == 0) {
        if (parse_int(value, &n) < 0)
            goto bad_int;
        cfg->precharge_current_ma = n;
        return 0;
    }
    if (strcmp(key, "input_current_limit_ma") == 0) {
        if (parse_int(value, &n) < 0)
            goto bad_int;
        cfg->input_current_limit_ma = n;
        return 0;
    }
    if (strcmp(key, "ship_on_shutdown") == 0) {
        if (parse_int(value, &n) < 0)
            goto bad_int;
        cfg->ship_on_shutdown = n;
        return 0;
    }
    if (strcmp(key, "updated") == 0) {
        snprintf(cfg->updated, sizeof(cfg->updated), "%s", value);
        return 0;
    }
    /* Unknown keys are ignored so a newer file can be read by an older
     * helper without losing the settings it does understand. */
    return 0;

bad_int:
    set_err(err, err_len, "invalid number for %s: '%s'", key, value);
    return -1;
}

static int read_file(const char *path, char *buf, size_t len)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    ssize_t n;
    if (fd < 0)
        return -1;
    n = read(fd, buf, len - 1);
    close(fd);
    if (n < 0)
        return -1;
    buf[n] = 0;
    return 0;
}

static int load_file(const char *path, BatteryConfig *cfg, char *err,
                     size_t err_len)
{
    char buf[CFG_MAX];
    char *line, *save = NULL;

    if (read_file(path, buf, sizeof(buf)) < 0) {
        set_err(err, err_len, "cannot read %s: %s", path, strerror(errno));
        return -1;
    }
    battery_config_defaults(cfg);
    for (line = strtok_r(buf, "\n", &save); line;
         line = strtok_r(NULL, "\n", &save)) {
        char *eq, *key, *val, *p;
        size_t n;
        while (*line == ' ' || *line == '\t')
            line++;
        if (*line == '#' || *line == '\0' || *line == '\r')
            continue;
        eq = strchr(line, '=');
        if (!eq) {
            set_err(err, err_len, "malformed line in %s: %s", path, line);
            return -1;
        }
        *eq = '\0';
        key = line;
        val = eq + 1;
        for (p = key + strlen(key); p > key && (p[-1] == ' ' || p[-1] == '\t');
             p--)
            p[-1] = '\0';
        while (*val == ' ' || *val == '\t')
            val++;
        n = strlen(val);
        while (n && (val[n - 1] == '\r' || val[n - 1] == ' ' ||
                     val[n - 1] == '\t'))
            val[--n] = '\0';
        if (battery_config_set(cfg, key, val, err, err_len) < 0) {
            char msg[256];
            snprintf(msg, sizeof(msg), "%s (in %s)", err, path);
            snprintf(err, err_len, "%s", msg);
            return -1;
        }
    }
    return battery_config_validate(cfg, err, err_len);
}

int battery_config_load(BatteryConfig *cfg, char *err, size_t err_len)
{
    char first[256] = "";
    if (!cfg)
        return -1;
    if (load_file(ECHO_BATTERY_CFG_PATH, cfg, first, sizeof(first)) == 0)
        return 0;
    char bak[512];
    snprintf(bak, sizeof(bak), "%s.bak", ECHO_BATTERY_CFG_PATH);
    if (load_file(bak, cfg, err, err_len) == 0) {
        /* Report the fallback through err but keep the successful config. */
        if (err && err_len)
            snprintf(err, err_len,
                     "%s; using last known good configuration", first);
        return 0;
    }
    battery_config_defaults(cfg);
    set_err(err, err_len, "%s", first[0] ? first : "no battery configuration");
    return -1;
}

static int copy_file(const char *src, const char *dst)
{
    int in, out;
    char buf[4096];
    ssize_t n;
    in = open(src, O_RDONLY | O_CLOEXEC);
    if (in < 0)
        return -1;
    out = open(dst, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0640);
    if (out < 0) {
        close(in);
        return -1;
    }
    while ((n = read(in, buf, sizeof(buf))) > 0) {
        ssize_t off = 0;
        while (off < n) {
            ssize_t w = write(out, buf + off, (size_t)(n - off));
            if (w <= 0) {
                close(in);
                close(out);
                return -1;
            }
            off += w;
        }
    }
    close(in);
    close(out);
    return n < 0 ? -1 : 0;
}

static void format_text(const BatteryConfig *cfg, char *buf, size_t len)
{
    snprintf(buf, len,
             "# Echo Nano battery configuration.  Written atomically by\n"
             "# echobattery-helper; manual edits are validated on load.\n"
             "version=%d\n"
             "design_capacity_mah=%d\n"
             "design_voltage_mv=%d\n"
             "chemistry=%s\n"
             "cedv_profile=%d\n"
             "charger_enabled=%d\n"
             "charge_current_ma=%d\n"
             "charge_voltage_mv=%d\n"
             "termination_current_ma=%d\n"
             "precharge_current_ma=%d\n"
             "input_current_limit_ma=%d\n"
             "ship_on_shutdown=%d\n"
             "updated=%s\n",
             cfg->version, cfg->design_capacity_mah, cfg->design_voltage_mv,
             cfg->chemistry, cfg->cedv_profile, cfg->charger_enabled,
             cfg->charge_current_ma, cfg->charge_voltage_mv,
             cfg->termination_current_ma, cfg->precharge_current_ma,
             cfg->input_current_limit_ma, cfg->ship_on_shutdown,
             cfg->updated);
}

int battery_config_save(BatteryConfig *cfg, char *err, size_t err_len)
{
    char text[2048];
    char tmp[512], bak[512], dir[256];
    int fd;

    if (battery_config_validate(cfg, err, err_len) < 0)
        return -1;
    now_iso(cfg->updated, sizeof(cfg->updated));

    snprintf(dir, sizeof(dir), "%s", ECHO_BATTERY_CFG_PATH);
    char *slash = strrchr(dir, '/');
    if (slash) {
        *slash = '\0';
        mkdir(dir, 0750);
    }

    snprintf(bak, sizeof(bak), "%s.bak", ECHO_BATTERY_CFG_PATH);
    if (access(ECHO_BATTERY_CFG_PATH, R_OK) == 0)
        copy_file(ECHO_BATTERY_CFG_PATH, bak);

    snprintf(tmp, sizeof(tmp), "/etc/echo-nano/.battery.conf.XXXXXX");
    fd = mkstemp(tmp);
    if (fd < 0) {
        set_err(err, err_len, "cannot create temporary config: %s",
                strerror(errno));
        return -1;
    }
    format_text(cfg, text, sizeof(text));
    if (write(fd, text, strlen(text)) != (ssize_t)strlen(text)) {
        set_err(err, err_len, "cannot write config: %s", strerror(errno));
        close(fd);
        unlink(tmp);
        return -1;
    }
    fchmod(fd, 0640);
    if (geteuid() == 0) {
        struct group *g = getgrnam("echo-nano-display");
        if (g) {
            int rc = fchown(fd, 0, g->gr_gid);
            (void)rc;
        }
    }
    fsync(fd);
    close(fd);
    if (rename(tmp, ECHO_BATTERY_CFG_PATH) < 0) {
        set_err(err, err_len, "cannot install config: %s", strerror(errno));
        unlink(tmp);
        return -1;
    }
    /* Make the rename durable. */
    int dfd = open("/etc/echo-nano", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dfd >= 0) {
        fsync(dfd);
        close(dfd);
    }
    return 0;
}

void battery_config_format(const BatteryConfig *cfg,
                           void (*emit)(void *ctx, const char *key,
                                        const char *value),
                           void *ctx)
{
    char num[32];
    if (!cfg || !emit)
        return;
#define EMIT_INT(k, v) do { snprintf(num, sizeof(num), "%d", (v)); \
                            emit(ctx, k, num); } while (0)
    EMIT_INT("version", cfg->version);
    EMIT_INT("design_capacity_mah", cfg->design_capacity_mah);
    EMIT_INT("design_voltage_mv", cfg->design_voltage_mv);
    emit(ctx, "chemistry", cfg->chemistry);
    EMIT_INT("cedv_profile", cfg->cedv_profile);
    EMIT_INT("charger_enabled", cfg->charger_enabled);
    EMIT_INT("charge_current_ma", cfg->charge_current_ma);
    EMIT_INT("charge_voltage_mv", cfg->charge_voltage_mv);
    EMIT_INT("termination_current_ma", cfg->termination_current_ma);
    EMIT_INT("precharge_current_ma", cfg->precharge_current_ma);
    EMIT_INT("input_current_limit_ma", cfg->input_current_limit_ma);
    EMIT_INT("ship_on_shutdown", cfg->ship_on_shutdown);
    emit(ctx, "updated", cfg->updated);
#undef EMIT_INT
}
