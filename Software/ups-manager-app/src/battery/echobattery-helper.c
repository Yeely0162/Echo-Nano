// SPDX-License-Identifier: MIT
/*
 * echobattery-helper — the only process that touches the battery chips.
 *
 * Installed setuid root, executable by the echo-nano-display group, so the
 * Studio page can request configuration changes without I2C access of its
 * own.  Every command is fixed; the helper accepts no file paths, no shell and
 * no arbitrary register access.
 *
 * Output is key=value text on stdout, one pair per line.  Failures print an
 * error=... line and exit 1.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include "battery/battery_backend.h"
#include "battery/battery_config.h"
#include "battery/battery_i2c.h"

static int lock_fd = -1;

static void fail(const char *msg)
{
    printf("error=%s\n", msg ? msg : "unknown error");
    fflush(stdout);
}

/* Returns 0 when the lock is held, -1 when another process kept it for the
 * whole timeout.  A mutating command must not proceed without it: two
 * writers interleaving unseal/CFGUPDATE is exactly the kind of corruption
 * this helper exists to prevent.  Read-only commands may continue. */
static int acquire_lock(void)
{
    int waited = 0;
    lock_fd = open(ECHO_BATTERY_LOCK_PATH, O_RDWR | O_CREAT | O_CLOEXEC, 0644);
    if (lock_fd < 0)
        return -1;
    while (flock(lock_fd, LOCK_EX | LOCK_NB) < 0) {
        if (errno != EWOULDBLOCK || waited >= 5000) {
            close(lock_fd);
            lock_fd = -1;
            return -1;
        }
        usleep(100000);
        waited += 100;
    }
    return 0;
}

static int command_writes(const char *cmd)
{
    return strcmp(cmd, "set") == 0 || strcmp(cmd, "apply") == 0 ||
           strcmp(cmd, "calibrate") == 0 || strcmp(cmd, "learn") == 0 ||
           strcmp(cmd, "ship-now") == 0 || strcmp(cmd, "shutdown-hook") == 0 ||
           strcmp(cmd, "shutdown-record") == 0 ||
           strcmp(cmd, "reset-defaults") == 0;
}

static const char *security_name(int s)
{
    switch (s) {
    case 1: return "full-access";
    case 2: return "unsealed";
    case 3: return "sealed";
    default: return "unknown";
    }
}

static const char *chg_status_name(int s)
{
    switch (s) {
    case 1: return "precharge";
    case 2: return "fast-charge";
    case 3: return "done";
    default: return "not-charging";
    }
}

static int open_io(BatteryI2c *io, int retry)
{
    char err[256];
    int waited = 0;
    for (;;) {
        if (battery_i2c_open(io, err, sizeof(err)) == 0)
            return 0;
        if (!retry || waited >= 10000)
            return -1;
        usleep(250000);
        waited += 250;
    }
}

static void print_status(const GaugeTelemetry *g, const ChargerTelemetry *c,
                         int i2c_ok)
{
    printf("present=%d\n", g->present);
    printf("soc=%d\n", g->soc);
    printf("soc_gauge=%d\n", g->soc);
    printf("soc_ocv=%d\n", g->soc_ocv);
    printf("soc_use_ocv=%d\n", g->soc_use_ocv);
    printf("voltage_mv=%d\n", g->voltage_mv);
    printf("current_ma=%d\n", g->current_ma);
    printf("avg_current_ma=%d\n", g->avg_current_ma);
    printf("power_mw=%d\n", g->power_mw);
    printf("temp_dc=%d\n", g->temp_dc);
    printf("remaining_mah=%d\n", g->remaining_mah);
    printf("full_mah=%d\n", g->full_mah);
    printf("design_mah=%d\n", g->design_mah);
    printf("cycle_count=%d\n", g->cycle_count);
    printf("soh=%d\n", g->soh);
    printf("tte_min=%d\n", g->tte_min);
    printf("ttf_min=%d\n", g->ttf_min);
    printf("raw_current=%d\n", g->raw_current);
    printf("raw_voltage_mv=%d\n", g->raw_voltage_mv);
    printf("batt_id=%d\n", g->batt_id);
    printf("security=%s\n", security_name(g->security));
    printf("fc=%d\n", g->fc_flag);
    printf("dsg=%d\n", g->dsg_flag);
    printf("status=%s\n", g->status);
    printf("health=%s\n", g->health);

    printf("charger_present=%d\n", c->present);
    printf("online=%d\n", c->online);
    printf("vbus_mv=%d\n", c->vbus_mv);
    printf("vbat_mv=%d\n", c->vbat_mv);
    printf("vsys_mv=%d\n", c->vsys_mv);
    printf("ichg_ma=%d\n", c->ichg_ma);
    printf("input_limit_ma=%d\n", c->input_limit_ma);
    printf("charge_current_ma=%d\n", c->charge_current_ma);
    printf("charge_voltage_mv=%d\n", c->charge_voltage_mv);
    printf("termination_ma=%d\n", c->termination_ma);
    printf("precharge_ma=%d\n", c->precharge_ma);
    printf("charge_enabled=%d\n", c->charge_enabled);
    printf("chg_status=%s\n", chg_status_name(c->chg_status));
    printf("pg=%d\n", c->pg);
    printf("batfet_dis=%d\n", c->batfet_dis);
    printf("batfet_dly=%d\n", c->batfet_dly);
    printf("sys_min_mv=%d\n", c->sys_min_mv);
    /* Read-only register dump for diagnostics (see REG00 bit7 EN_HIZ). */
    printf("charger_regs=00:%02x 03:%02x 04:%02x 05:%02x 06:%02x 07:%02x "
           "09:%02x 0b:%02x 0c:%02x 0d:%02x 0e:%02x 0f:%02x 11:%02x 12:%02x\n",
           c->reg00, c->reg03, c->reg04, c->reg05, c->reg06, c->reg07,
           c->reg09, c->reg0b, c->reg0c, c->reg0d, c->reg0e, c->reg0f,
           c->reg11, c->reg12);
    printf("charger_temp_dc=%d\n", c->temp_dc);
    printf("i2c=%d\n", i2c_ok);
}

static void config_emit(void *ctx, const char *k, const char *v)
{
    (void)ctx;
    printf("%s=%s\n", k, v);
}

static void config_emit_prefixed(void *ctx, const char *k, const char *v)
{
    const char *prefix = ctx;
    printf("%s%s=%s\n", prefix, k, v);
}

static void emit_config(const BatteryConfig *cfg)
{
    battery_config_format(cfg, config_emit, NULL);
}

static void print_state(const BatteryState *st)
{
    printf("state_last_action=%s\n", st->last_action);
    printf("state_last_result=%s\n", st->last_result);
    printf("state_last_time=%s\n", st->last_time);
    printf("state_last_detail=%s\n", st->last_detail);
    printf("state_ship_action=%s\n", st->ship_action);
    printf("state_ship_result=%s\n", st->ship_result);
    printf("state_ship_time=%s\n", st->ship_time);
    printf("state_ship_detail=%s\n", st->ship_detail);
}

static void print_learn(const BatteryLearnState *ls)
{
    printf("learn_active=%d\n", ls->active);
    printf("learn_started=%s\n", ls->started);
    printf("learn_updated=%s\n", ls->updated);
    printf("learn_start_fcc=%d\n", ls->start_fcc);
    printf("learn_start_soc=%d\n", ls->start_soc);
    printf("learn_start_cycles=%d\n", ls->start_cycles);
    printf("learn_min_soc=%d\n", ls->min_soc);
    printf("learn_max_soc=%d\n", ls->max_soc);
    printf("learn_seen_full=%d\n", ls->seen_full);
    printf("learn_seen_empty=%d\n", ls->seen_empty);
    printf("learn_samples=%d\n", ls->samples);
    printf("learn_phase=%s\n", ls->phase);
    printf("learn_result=%s\n", ls->result);
}

static int load_config(BatteryConfig *cfg, char *err, size_t err_len)
{
    char msg[256] = "";
    int r = battery_config_load(cfg, msg, sizeof(msg));
    if (err && err_len)
        snprintf(err, err_len, "%s", msg);
    return r;
}

/* While a learning session is active, every status/snapshot call also
 * records one CSV row (rate-limited in battery_learn_sample). */
static void learn_tick(const GaugeTelemetry *g)
{
    BatteryLearnState ls;
    if (!g || battery_learn_load(&ls, NULL, 0) < 0)
        return;
    if (ls.active)
        (void)battery_learn_sample(&ls, g, NULL, 0);
}

static int cmd_status(int retry)
{
    BatteryI2c io = { .fd = -1 };
    GaugeTelemetry g;
    ChargerTelemetry c;
    char err[256] = "";
    int ok = open_io(&io, retry) == 0;
    battery_read_status(&io, &g, &c, err, sizeof(err));
    print_status(&g, &c, ok);
    learn_tick(&g);
    if (io.fd >= 0)
        battery_i2c_close(&io);
    printf("error=%s\n", err);
    return 0;
}

static int apply_charger(const BatteryConfig *cfg)
{
    BatteryI2c io = { .fd = -1 };
    char err[256] = "";
    int r;

    if (open_io(&io, 1) < 0) {
        fail("cannot open /dev/i2c-0");
        return 1;
    }
    r = battery_charger_apply(&io, cfg, err, sizeof(err));
    battery_i2c_close(&io);
    if (r < 0) {
        battery_state_record("charger-apply", "failed", err, NULL, 0);
        fail(err);
        return 1;
    }
    char detail[160];
    snprintf(detail, sizeof(detail),
             "%d mA / %d mV / ITERM %d mA / IINLIM %d mA / charger %s",
             cfg->charge_current_ma, cfg->charge_voltage_mv,
             cfg->termination_current_ma, cfg->input_current_limit_ma,
             cfg->charger_enabled ? "enabled" : "disabled");
    battery_state_record("charger-apply", "ok", detail, NULL, 0);
    printf("applied=charger\n");
    return 0;
}

static int apply_gauge(const BatteryConfig *cfg)
{
    BatteryI2c io = { .fd = -1 };
    char err[256] = "";
    int r;

    if (open_io(&io, 1) < 0) {
        fail("cannot open /dev/i2c-0");
        return 1;
    }
    r = battery_gauge_apply(&io, cfg, cfg->cedv_profile > 0, err, sizeof(err));
    battery_i2c_close(&io);
    if (r < 0) {
        battery_state_record("gauge-apply", "failed", err, NULL, 0);
        fail(err);
        return 1;
    }
    char detail[160];
    snprintf(detail, sizeof(detail), "%d mAh @ %d mV%s",
             cfg->design_capacity_mah, cfg->design_voltage_mv,
             cfg->cedv_profile > 0 ? " with CEDV profile" : "");
    battery_state_record("gauge-apply", "ok", detail, NULL, 0);
    printf("applied=gauge\n");
    printf("design_capacity_mah=%d\n", cfg->design_capacity_mah);
    printf("design_voltage_mv=%d\n", cfg->design_voltage_mv);
    return 0;
}

static int cmd_config(void)
{
    BatteryConfig cfg;
    char err[256] = "";
    load_config(&cfg, err, sizeof(err));
    emit_config(&cfg);
    printf("config_error=%s\n", err);
    return 0;
}

/* One locked transaction for the Studio page: telemetry, saved config and the
 * last action/learning records together, so the page never mixes readings
 * from different moments. */
static int cmd_snapshot(void)
{
    BatteryI2c io = { .fd = -1 };
    GaugeTelemetry g;
    ChargerTelemetry c;
    BatteryConfig cfg;
    BatteryState st;
    BatteryLearnState ls;
    char err[256] = "";
    int ok = open_io(&io, 0) == 0;

    battery_read_status(&io, &g, &c, err, sizeof(err));
    print_status(&g, &c, ok);
    learn_tick(&g);
    if (io.fd >= 0)
        battery_i2c_close(&io);

    (void)load_config(&cfg, err, sizeof(err));
    battery_config_format(&cfg, config_emit_prefixed, "cfg_");
    if (battery_state_load(&st, NULL, 0) < 0)
        battery_state_defaults(&st);
    if (battery_learn_load(&ls, NULL, 0) < 0)
        battery_learn_defaults(&ls);
    print_state(&st);
    print_learn(&ls);
    printf("snapshot=ok\n");
    return 0;
}

static int cmd_reset_defaults(void)
{
    BatteryConfig cfg;
    char err[256] = "";
    battery_config_defaults(&cfg);
    if (battery_config_save(&cfg, err, sizeof(err)) < 0) {
        fail(err);
        return 1;
    }
    emit_config(&cfg);
    if (apply_charger(&cfg) != 0)
        return 1;
    if (apply_gauge(&cfg) != 0)
        return 1;
    battery_state_record("reset-defaults", "ok", "factory defaults applied",
                         NULL, 0);
    printf("reset=ok\n");
    return 0;
}

static int cmd_state(void)
{
    BatteryState st;
    BatteryLearnState ls;
    if (battery_state_load(&st, NULL, 0) < 0)
        battery_state_defaults(&st);
    if (battery_learn_load(&ls, NULL, 0) < 0)
        battery_learn_defaults(&ls);
    print_state(&st);
    print_learn(&ls);
    return 0;
}

static int cmd_set(int argc, char **argv)
{
    BatteryConfig cfg;
    char err[256] = "";
    char msg[256] = "";
    int apply = 0, apply_profile = 0;

    load_config(&cfg, msg, sizeof(msg));
    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--apply") == 0) {
            apply = 1;
            continue;
        }
        if (strcmp(argv[i], "--gauge") == 0) {
            apply_profile = 1;
            continue;
        }
        char *eq = strchr(argv[i], '=');
        if (!eq) {
            fail("set expects key=value");
            return 1;
        }
        *eq = '\0';
        if (battery_config_set(&cfg, argv[i], eq + 1, err, sizeof(err)) < 0) {
            fail(err);
            return 1;
        }
        *eq = '=';
    }
    if (battery_config_validate(&cfg, err, sizeof(err)) < 0) {
        fail(err);
        return 1;
    }
    if (battery_config_save(&cfg, err, sizeof(err)) < 0) {
        fail(err);
        return 1;
    }
    emit_config(&cfg);
    if (apply && apply_charger(&cfg) != 0)
        return 1;
    if (apply_profile && apply_gauge(&cfg) != 0)
        return 1;
    return 0;
}

static int cmd_apply(int argc, char **argv)
{
    BatteryConfig cfg;
    char err[256] = "";
    int do_charger = 1, do_gauge = 1;

    if (argc > 2 && strcmp(argv[2], "charger") == 0)
        do_gauge = 0;
    else if (argc > 2 && strcmp(argv[2], "gauge") == 0)
        do_charger = 0;
    if (load_config(&cfg, err, sizeof(err)) < 0)
        fprintf(stderr, "battery configuration: %s\n", err);
    if (do_charger && apply_charger(&cfg) != 0)
        return 1;
    if (do_gauge && apply_gauge(&cfg) != 0)
        return 1;
    printf("applied=ok\n");
    return 0;
}

static int cmd_calibrate(int argc, char **argv)
{
    BatteryI2c io = { .fd = -1 };
    char err[256] = "";
    int r;

    if (argc < 3) {
        fail("calibrate needs offsets|current|voltage|snapshot");
        return 1;
    }
    if (open_io(&io, 0) < 0) {
        fail("cannot open /dev/i2c-0");
        return 1;
    }
    if (strcmp(argv[2], "snapshot") == 0) {
        int cc = 0, board = 0, voff = 0;
        double gain = 0, delta = 0;
        r = battery_cal_snapshot(&io, &cc, &board, &gain, &delta, &voff,
                                 err, sizeof(err));
        if (r == 0) {
            printf("cc_offset=%d\n", cc);
            printf("board_offset=%d\n", board);
            printf("cc_gain=%.6f\n", gain);
            printf("cc_delta=%.1f\n", delta);
            printf("v_offset=%d\n", voff);
        }
    } else if (strcmp(argv[2], "offsets") == 0) {
        int cc = 0, board = 0;
        r = battery_cal_offsets(&io, &cc, &board, err, sizeof(err));
        if (r == 0) {
            printf("cc_offset=%d\n", cc);
            printf("board_offset=%d\n", board);
        }
    } else if (strcmp(argv[2], "current") == 0 && argc >= 4) {
        double gain = 0;
        int known = atoi(argv[3]);
        r = battery_cal_current(&io, known, &gain, err, sizeof(err));
        if (r == 0) {
            printf("known_current_ma=%d\n", known);
            printf("cc_gain=%.6f\n", gain);
            printf("cc_delta=%.1f\n", gain * 1193046.0);
        }
    } else if (strcmp(argv[2], "voltage") == 0 && argc >= 4) {
        int off = 0, known = atoi(argv[3]);
        r = battery_cal_voltage(&io, known, &off, err, sizeof(err));
        if (r == 0) {
            printf("known_voltage_mv=%d\n", known);
            printf("v_offset=%d\n", off);
        }
    } else {
        battery_i2c_close(&io);
        fail("unknown calibration target");
        return 1;
    }
    battery_i2c_close(&io);
    if (r < 0) {
        battery_state_record("calibrate", "failed", err, NULL, 0);
        fail(err);
        return 1;
    }
    battery_state_record("calibrate", "ok", argv[2], NULL, 0);
    return 0;
}

static int cmd_learn(int argc, char **argv)
{
    BatteryLearnState ls;
    char err[256] = "";
    int r = 0;

    if (argc < 3) {
        fail("learn needs start|status|finish|abort");
        return 1;
    }
    if (strcmp(argv[2], "start") == 0)
        r = battery_learn_start(&ls, err, sizeof(err));
    else if (strcmp(argv[2], "status") == 0) {
        if (battery_learn_load(&ls, err, sizeof(err)) < 0)
            battery_learn_defaults(&ls);
        r = 0;
    } else if (strcmp(argv[2], "abort") == 0) {
        if (battery_learn_load(&ls, err, sizeof(err)) < 0 ||
            !ls.active) {
            fail("no learning session");
            return 1;
        }
        r = battery_learn_abort(&ls, err, sizeof(err));
    } else if (strcmp(argv[2], "finish") == 0) {
        if (battery_learn_load(&ls, err, sizeof(err)) < 0) {
            fail("no learning session");
            return 1;
        }
        r = battery_learn_finish(&ls, err, sizeof(err));
    } else {
        fail("unknown learn action");
        return 1;
    }
    if (r < 0) {
        fail(err);
        return 1;
    }
    print_learn(&ls);
    return 0;
}

static int cmd_ship_now(int argc, char **argv)
{
    BatteryI2c io = { .fd = -1 };
    char err[256] = "";
    int confirm = 0;

    for (int i = 2; i < argc; i++)
        if (strcmp(argv[i], "--confirm") == 0)
            confirm = 1;
    if (!confirm) {
        fail("ship-now requires --confirm");
        return 1;
    }
    if (battery_state_record_ship("ship-now", "pending",
                                  "manual ship mode requested", NULL, 0) < 0) {
        fail("cannot record ship mode state");
        return 1;
    }
    if (open_io(&io, 0) < 0 && access("/sys/bus/i2c/devices/0-006a/"
                                        "batfet_ship_mode", W_OK) != 0) {
        battery_state_record_ship("ship-now", "failed", "no charger access",
                                  NULL, 0);
        fail("cannot reach the charger");
        return 1;
    }
    usleep(200000);
    if (battery_ship_mode(&io, err, sizeof(err)) < 0) {
        battery_state_record_ship("ship-now", "failed", err, NULL, 0);
        fail(err);
        if (io.fd >= 0)
            battery_i2c_close(&io);
        return 1;
    }
    if (io.fd >= 0)
        battery_i2c_close(&io);
    /* Manual ship mode runs while the filesystems are still writable, so the
     * result can be recorded.  The automatic shutdown path records "armed"
     * early instead (see shutdown-record). */
    battery_state_record_ship("ship-now", "ok",
                              "BATFET disabled; power will drop", NULL, 0);
    printf("ship=triggered\n");
    return 0;
}

/* Called early in the poweroff/halt transaction, while /var is still writable.
 * systemd-shutdown hooks run after the filesystems are unmounted or read-only,
 * so the late hook cannot reliably record that ship mode was attempted.  This
 * subcommand records the action, time and "armed" state; the late hook then
 * performs the actual BATFET write. */
static int cmd_shutdown_record(int argc, char **argv)
{
    BatteryConfig cfg;
    char err[256] = "";

    (void)argc;
    (void)argv;
    (void)load_config(&cfg, err, sizeof(err));
    if (!cfg.ship_on_shutdown) {
        battery_state_record_ship("shutdown", "skipped",
                                  "automatic ship mode is disabled", NULL, 0);
        printf("ship=skipped\n");
        return 0;
    }
    battery_state_record_ship("shutdown", "armed",
                              "ship mode will run at shutdown", NULL, 0);
    printf("ship=armed\n");
    return 0;
}

static int cmd_shutdown_hook(int argc, char **argv)
{
    BatteryConfig cfg;
    char err[256] = "";
    int dry = 0;

    for (int i = 2; i < argc; i++)
        if (strcmp(argv[i], "--dry-run") == 0)
            dry = 1;

    /* A missing or corrupt file falls back to the last good copy and then to
     * the defaults, which have ship mode on.  Never block a shutdown. */
    (void)load_config(&cfg, err, sizeof(err));
    if (!cfg.ship_on_shutdown) {
        battery_state_record_ship("shutdown-hook", "skipped",
                                  "automatic ship mode is disabled", NULL, 0);
        printf("ship=skipped\n");
        printf("reason=disabled\n");
        return 0;
    }
    if (dry) {
        /* Dry run only inspects the configured intent: it must not overwrite
         * the last real ship-mode outcome. */
        printf("ship=dry-run\n");
        return 0;
    }

    battery_state_record_ship("shutdown-hook", "pending",
                              "poweroff requested with ship mode enabled", NULL, 0);
    usleep(200000);
    BatteryI2c io = { .fd = -1 };
    /* The sysfs BATFET interface does not need the I2C character device.
     * Requiring it first used to abort the hook on a board where the node was
     * already gone, even though the driver path was still usable. */
    if (open_io(&io, 0) < 0 &&
        access("/sys/bus/i2c/devices/0-006a/batfet_ship_mode", W_OK) != 0) {
        battery_state_record_ship("shutdown-hook", "failed",
                                  "no charger access at shutdown", NULL, 0);
        fail("no charger access at shutdown");
        return 0;
    }
    if (battery_ship_mode(&io, err, sizeof(err)) < 0) {
        battery_state_record_ship("shutdown-hook", "failed", err, NULL, 0);
        fail(err);
        battery_i2c_close(&io);
        return 0;
    }
    battery_i2c_close(&io);
    printf("ship=triggered\n");
    return 0;
}

int main(int argc, char **argv)
{
    const char *cmd;

    if (argc < 2) {
        fail("usage: echobattery-helper status|config|state|set|apply|"
             "calibrate|learn|ship-now|shutdown-hook|shutdown-record|"
             "snapshot");
        return 1;
    }
    cmd = argv[1];
    if (acquire_lock() < 0 && command_writes(cmd)) {
        fail("battery access is busy; no change was written");
        return 1;
    }

    if (strcmp(cmd, "snapshot") == 0)
        return cmd_snapshot();
    if (strcmp(cmd, "reset-defaults") == 0)
        return cmd_reset_defaults();
    if (strcmp(cmd, "status") == 0)
        return cmd_status(0);
    if (strcmp(cmd, "config") == 0)
        return cmd_config();
    if (strcmp(cmd, "state") == 0)
        return cmd_state();
    if (strcmp(cmd, "set") == 0)
        return cmd_set(argc, argv);
    if (strcmp(cmd, "apply") == 0)
        return cmd_apply(argc, argv);
    if (strcmp(cmd, "calibrate") == 0)
        return cmd_calibrate(argc, argv);
    if (strcmp(cmd, "learn") == 0)
        return cmd_learn(argc, argv);
    if (strcmp(cmd, "ship-now") == 0)
        return cmd_ship_now(argc, argv);
    if (strcmp(cmd, "shutdown-hook") == 0)
        return cmd_shutdown_hook(argc, argv);
    if (strcmp(cmd, "shutdown-record") == 0)
        return cmd_shutdown_record(argc, argv);

    fail("unknown command");
    return 1;
}
