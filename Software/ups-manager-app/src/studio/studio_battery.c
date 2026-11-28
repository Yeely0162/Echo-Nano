// SPDX-License-Identifier: MIT
/*
 * Studio — Battery & Power Center page.
 *
 * The page is a pure client: it never opens /dev/i2c-0.  Every reading comes
 * from `echobattery-helper snapshot`, and every change is one of a fixed set
 * of helper commands.  The drawing code shows a measured value only when a
 * value was measured; configured limits and unknown quantities are labelled
 * as such instead of being turned into invented numbers.
 */
#define _GNU_SOURCE
#include "studio/studio_battery.h"

#include <cairo.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#define HELPER_INSTALLED "/usr/lib/echo-nano/echobattery-helper"
#define HELPER_DEV "build/echobattery-helper"

struct StudioBattery {
    GtkWidget *page, *scroll, *content;
    GtkWidget *status_label, *updated_label, *command_label;
    GtkWidget *draw_battery, *draw_flow;
    GtkWidget *flow_caption;

    /* Overview */
    GtkWidget *ov_soc, *ov_state, *ov_voltage, *ov_current, *ov_health,
        *ov_temp, *ov_cap;
    /* Configuration widgets */
    GtkWidget *gauge_cap, *gauge_volt, *gauge_chem, *gauge_profile;
    /* Gauge status: desired vs applied vs learned */
    GtkWidget *gs_des_cap, *gs_des_volt, *gs_prof, *gs_app_cap, *gs_match,
        *gs_fcc, *gs_rm, *gs_cycles, *gs_soh, *gs_sec;
    GtkWidget *chg_enable, *chg_current, *chg_voltage, *chg_term,
        *chg_prechg, *chg_iinlim, *chg_readback;
    GtkWidget *cal_cc, *cal_board, *cal_gain, *cal_delta, *cal_voff;
    GtkWidget *cal_result;
    GtkWidget *learn_phase_w, *learn_detail, *learn_session, *learn_samples;
    GtkWidget *ship_switch, *ship_batfet, *ship_last, *ship_detail;
    GtkWidget *adv_current, *adv_voltage, *adv_security, *adv_battid,
        *adv_regs, *adv_updated, *adv_path, *adv_soc;

    GPtrArray *actions;   /* buttons disabled while a command is in flight */
    guint timer, anim, online_timer;
    int online_seen;
    double phase;
    int busy;
    int poll_inflight;   /* a background snapshot is running */
    int dark;
    int updating;
    int cfg_loaded;

    /* Latest snapshot */
    int present, soc, soc_gauge, soc_ocv, soc_use_ocv, voltage_mv,
        current_ma, avg_current_ma, power_mw,
        temp_dc, remaining_mah, full_mah, design_mah, design_mv, cycle_count,
        soh, tte_min, ttf_min, raw_current, raw_voltage_mv, batt_id;
    int online, vbus_mv, vbat_mv, vsys_mv, ichg_ma, input_limit_ma;
    int charge_current_ma, charge_voltage_mv, termination_ma, precharge_ma;
    int charge_enabled, batfet_dis, batfet_dly;
    int reg00, reg03, reg04, reg05, reg06, reg07, reg09, reg0b;
    int learn_active, learn_seen_full, learn_seen_empty,
        learn_samples_cnt, learn_start_fcc, learn_min_soc, learn_max_soc;
    char status[32], health[24], security[24], chg_status_s[24];
    char state_action[48], state_result[80], state_time[48],
        state_detail[200];
    char ship_act_s[48], ship_res_s[80], ship_time_s[48], ship_det_s[200];
    char learn_started[48], learn_phase[32], learn_result[200];
    char cfg_updated[48];
    char cfg_chemistry[24];
    int cfg_cedv_profile, cfg_ship_on_shutdown;
    int cfg_design_mah, cfg_design_mv;
};

/* ------------------------------------------------------------- utilities */

static void set_text(GtkWidget *l, const char *text)
{
    if (!l)
        return;
    const char *next = text && text[0] ? text : "—";
    /* A 2-second poll repeats the same strings; setting them again would
     * invalidate layout and repaint the page even when nothing changed. */
    if (!strcmp(gtk_label_get_text(GTK_LABEL(l)), next))
        return;
    gtk_label_set_text(GTK_LABEL(l), next);
}

static void set_class(GtkWidget *l, const char *css, int on)
{
    if (!l)
        return;
    int has = gtk_widget_has_css_class(l, css);
    if (on && !has)
        gtk_widget_add_css_class(l, css);
    else if (!on && has)
        gtk_widget_remove_css_class(l, css);
}

static void set_action_enabled(StudioBattery *b, int on)
{
    for (guint i = 0; i < b->actions->len; i++)
        gtk_widget_set_sensitive(g_ptr_array_index(b->actions, i), on);
}

static void register_action(StudioBattery *b, GtkWidget *w)
{
    g_ptr_array_add(b->actions, w);
}

static void set_command(StudioBattery *b, const char *text, int kind)
{
    if (!b->command_label)
        return;
    gtk_label_set_text(GTK_LABEL(b->command_label), text);
    set_class(b->command_label, "bat-ok", kind > 0);
    set_class(b->command_label, "bat-err", kind < 0);
    set_class(b->command_label, "bat-warn", kind == 0);
}

static const char *helper_path(void)
{
    const char *env = g_getenv("ECHOBATTERY_HELPER");
    if (env && g_file_test(env, G_FILE_TEST_IS_EXECUTABLE))
        return env;
    if (g_file_test(HELPER_INSTALLED, G_FILE_TEST_IS_EXECUTABLE))
        return HELPER_INSTALLED;
    if (g_file_test(HELPER_DEV, G_FILE_TEST_IS_EXECUTABLE))
        return HELPER_DEV;
    return HELPER_INSTALLED;
}

static int kv_int(GHashTable *h, const char *key, int def)
{
    const char *v = g_hash_table_lookup(h, key);
    char *end = NULL;
    long n;
    if (!v || !*v)
        return def;
    n = strtol(v, &end, 10);
    return (end && *end == 0) ? (int)n : def;
}

static void kv_str(GHashTable *h, const char *key, char *out, size_t len,
                   const char *def)
{
    const char *v = g_hash_table_lookup(h, key);
    snprintf(out, len, "%s", v ? v : def);
}

static GHashTable *parse_kv(const char *text)
{
    GHashTable *h = g_hash_table_new_full(g_str_hash, g_str_equal, g_free,
                                          g_free);
    char **lines = g_strsplit(text ? text : "", "\n", -1);
    for (int i = 0; lines[i]; i++) {
        char *eq = strchr(lines[i], '=');
        if (!eq)
            continue;
        *eq = 0;
        char *key = g_strstrip(lines[i]);
        char *val = g_strstrip(eq + 1);
        if (key[0])
            g_hash_table_replace(h, g_strdup(key), g_strdup(val));
    }
    g_strfreev(lines);
    return h;
}

static void fmt_watts(char *buf, size_t len, int mw)
{
    double w = fabs((double)mw) / 1000.0;
    snprintf(buf, len, "%.2f W", w);
}

static void fmt_minutes(char *buf, size_t len, int min)
{
    if (min < 0)
        snprintf(buf, len, "—");
    else if (min < 60)
        snprintf(buf, len, "%d min", min);
    else
        snprintf(buf, len, "%d h %02d min", min / 60, min % 60);
}

static void fmt_temp(char *buf, size_t len, int dc)
{
    if (dc == 0)
        snprintf(buf, len, "—");
    else
        snprintf(buf, len, "%.1f °C", (double)dc / 10.0);
}

/* ------------------------------------------------------------- processes */

typedef struct {
    StudioBattery *b;
    char *label;
    int kind;           /* 1 snapshot, 0 command */
    int refresh_after;
} Job;

static gboolean refresh_later(gpointer data);

static void apply_snapshot(StudioBattery *b, GHashTable *h);

static void command_finished(GObject *source, GAsyncResult *res,
                             gpointer user_data)
{
    Job *job = user_data;
    StudioBattery *b = job->b;
    GError *gerr = NULL;
    char *out = NULL;
    if (!g_subprocess_communicate_utf8_finish(G_SUBPROCESS(source), res,
                                             &out, NULL, &gerr)) {
        g_free(out);
        out = NULL;
    }
    int quiet = job->kind == 1;
    if (quiet)
        b->poll_inflight = 0;
    else {
        b->busy = 0;
        set_action_enabled(b, 1);
    }

    if (!out) {
        if (!quiet)
            set_command(b, gerr ? gerr->message : "helper failed", -1);
        if (gerr)
            g_error_free(gerr);
        set_text(b->status_label, "Helper error");
        set_class(b->status_label, "bat-err", 1);
        g_free(job->label);
        g_free(job);
        return;
    }

    GHashTable *h = parse_kv(out);
    if (job->kind == 1) {
        apply_snapshot(b, h);
    } else {
        const char *err = g_hash_table_lookup(h, "error");
        if (err && err[0]) {
            set_command(b, err, -1);
            set_text(b->status_label, "Command failed");
            set_class(b->status_label, "bat-err", 1);
            set_class(b->status_label, "bat-ok", 0);
        } else {
            char msg[256];
            if (job->label)
                snprintf(msg, sizeof(msg), "%s", job->label);
            else
                snprintf(msg, sizeof(msg), "Command completed");
            set_command(b, msg, 1);
            set_text(b->status_label, "Live");
            set_class(b->status_label, "bat-ok", 1);
            set_class(b->status_label, "bat-err", 0);
        }
        /* Result keys from calibration / learn commands. */
        if (g_hash_table_contains(h, "cc_offset"))
            set_text(b->cal_cc, g_hash_table_lookup(h, "cc_offset"));
        if (g_hash_table_contains(h, "board_offset"))
            set_text(b->cal_board, g_hash_table_lookup(h, "board_offset"));
        if (g_hash_table_contains(h, "cc_gain")) {
            char v[64];
            snprintf(v, sizeof(v), "%s mA/count",
                     g_hash_table_lookup(h, "cc_gain"));
            set_text(b->cal_gain, v);
        }
        if (g_hash_table_contains(h, "cc_delta"))
            set_text(b->cal_delta, g_hash_table_lookup(h, "cc_delta"));
        if (g_hash_table_contains(h, "v_offset")) {
            char v[64];
            snprintf(v, sizeof(v), "%s mV",
                     g_hash_table_lookup(h, "v_offset"));
            set_text(b->cal_voff, v);
        }
        if (g_hash_table_contains(h, "learn_phase")) {
            set_text(b->learn_phase_w,
                     g_hash_table_lookup(h, "learn_phase"));
            set_text(b->learn_detail,
                     g_hash_table_lookup(h, "learn_result"));
        }
    }

    g_hash_table_destroy(h);
    g_free(out);
    int refresh_after = job->refresh_after;
    g_free(job->label);
    g_free(job);

    if (refresh_after)
        g_timeout_add(400, refresh_later, b);
}

static void run_helper(StudioBattery *b, const char *label, int kind,
                       int refresh_after, const char *const *args)
{
    int quiet = kind == 1;
    if (b->busy || (quiet && b->poll_inflight))
        return;
    GPtrArray *argv = g_ptr_array_new();
    g_ptr_array_add(argv, (gpointer)helper_path());
    for (int i = 0; args && args[i]; i++)
        g_ptr_array_add(argv, (gpointer)args[i]);
    g_ptr_array_add(argv, NULL);

    GError *gerr = NULL;
    GSubprocess *proc = g_subprocess_newv(
        (const gchar *const *)argv->pdata,
        G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_MERGE,
        &gerr);
    g_ptr_array_free(argv, TRUE);
    if (!proc) {
        if (quiet)
            b->poll_inflight = 0;
        else
            set_command(b, gerr ? gerr->message : "cannot start helper", -1);
        set_text(b->status_label, "Helper unavailable");
        set_class(b->status_label, "bat-err", 1);
        if (gerr)
            g_error_free(gerr);
        return;
    }

    Job *job = g_new0(Job, 1);
    job->b = b;
    job->label = g_strdup(label);
    job->kind = kind;
    job->refresh_after = refresh_after;
    if (quiet) {
        /* A background poll must not gray out every button or flash the
         * command line; it only refreshes the displayed values. */
        b->poll_inflight = 1;
    } else {
        b->busy = 1;
        set_action_enabled(b, 0);
        if (label)
            set_command(b, label, 0);
    }
    g_subprocess_communicate_utf8_async(proc, NULL, NULL, command_finished,
                                        job);
    g_object_unref(proc);
}

static gboolean refresh_later(gpointer data)
{
    StudioBattery *b = data;
    const char *args[] = { "snapshot", NULL };
    run_helper(b, NULL, 1, 0, args);
    return G_SOURCE_REMOVE;
}

/* --------------------------------------------------------- snapshot glue */

static void cfg_widgets_from_snapshot(StudioBattery *b, GHashTable *h)
{
    if (b->cfg_loaded)
        return;
    b->updating = 1;
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(b->gauge_cap),
                              kv_int(h, "cfg_design_capacity_mah", 3000));
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(b->gauge_volt),
                              kv_int(h, "cfg_design_voltage_mv", 3700));
    b->cfg_design_mah = kv_int(h, "cfg_design_capacity_mah", 0);
    b->cfg_design_mv = kv_int(h, "cfg_design_voltage_mv", 0);
    kv_str(h, "cfg_chemistry", b->cfg_chemistry, sizeof(b->cfg_chemistry),
           "li-ion");
    const char *chems[] = { "li-ion", "li-po", "lifepo4", "lto", "other" };
    for (int i = 0; i < 5; i++)
        if (!strcmp(chems[i], b->cfg_chemistry))
            gtk_drop_down_set_selected(GTK_DROP_DOWN(b->gauge_chem), i);
    b->cfg_cedv_profile = kv_int(h, "cfg_cedv_profile", 0);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(b->gauge_profile),
                               b->cfg_cedv_profile);
    gtk_switch_set_active(GTK_SWITCH(b->chg_enable),
                          kv_int(h, "cfg_charger_enabled", 1));
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(b->chg_current),
                              kv_int(h, "cfg_charge_current_ma", 1472));
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(b->chg_voltage),
                              kv_int(h, "cfg_charge_voltage_mv", 4192));
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(b->chg_term),
                              kv_int(h, "cfg_termination_current_ma", 64));
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(b->chg_prechg),
                              kv_int(h, "cfg_precharge_current_ma", 320));
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(b->chg_iinlim),
                              kv_int(h, "cfg_input_current_limit_ma", 1500));
    b->cfg_ship_on_shutdown = kv_int(h, "cfg_ship_on_shutdown", 1);
    gtk_switch_set_active(GTK_SWITCH(b->ship_switch),
                          b->cfg_ship_on_shutdown);
    kv_str(h, "cfg_updated", b->cfg_updated, sizeof(b->cfg_updated), "never");
    set_text(b->adv_updated, b->cfg_updated);
    b->cfg_loaded = 1;
    b->updating = 0;
}

static void apply_snapshot(StudioBattery *b, GHashTable *h)
{
    char buf[128], buf2[128];

    b->present = kv_int(h, "present", 0);
    b->soc_gauge = kv_int(h, "soc_gauge", kv_int(h, "soc", 0));
    b->soc_ocv = kv_int(h, "soc_ocv", -1);
    b->soc_use_ocv = kv_int(h, "soc_use_ocv", 0);
    b->soc = (b->soc_use_ocv && b->soc_ocv >= 0) ? b->soc_ocv : b->soc_gauge;
    b->voltage_mv = kv_int(h, "voltage_mv", 0);
    b->current_ma = kv_int(h, "current_ma", 0);
    b->avg_current_ma = kv_int(h, "avg_current_ma", 0);
    b->power_mw = kv_int(h, "power_mw", 0);
    b->temp_dc = kv_int(h, "temp_dc", 0);
    b->remaining_mah = kv_int(h, "remaining_mah", 0);
    b->full_mah = kv_int(h, "full_mah", 0);
    b->design_mah = kv_int(h, "design_mah", 0);
    b->cycle_count = kv_int(h, "cycle_count", 0);
    b->soh = kv_int(h, "soh", -1);
    b->tte_min = kv_int(h, "tte_min", -1);
    b->ttf_min = kv_int(h, "ttf_min", -1);
    b->raw_current = kv_int(h, "raw_current", 0);
    b->raw_voltage_mv = kv_int(h, "raw_voltage_mv", 0);
    b->batt_id = kv_int(h, "batt_id", 0);
    b->online = kv_int(h, "online", 0);
    b->vbus_mv = kv_int(h, "vbus_mv", 0);
    b->vbat_mv = kv_int(h, "vbat_mv", 0);
    b->vsys_mv = kv_int(h, "vsys_mv", 0);
    b->ichg_ma = kv_int(h, "ichg_ma", 0);
    b->input_limit_ma = kv_int(h, "input_limit_ma", 0);
    b->charge_current_ma = kv_int(h, "charge_current_ma", 0);
    b->charge_voltage_mv = kv_int(h, "charge_voltage_mv", 0);
    b->termination_ma = kv_int(h, "termination_ma", 0);
    b->precharge_ma = kv_int(h, "precharge_ma", 0);
    b->charge_enabled = kv_int(h, "charge_enabled", 0);
    b->batfet_dis = kv_int(h, "batfet_dis", 0);
    b->batfet_dly = kv_int(h, "batfet_dly", 0);
    b->reg00 = kv_int(h, "reg00", 0);
    b->reg03 = kv_int(h, "reg03", 0);
    b->reg04 = kv_int(h, "reg04", 0);
    b->reg05 = kv_int(h, "reg05", 0);
    b->reg06 = kv_int(h, "reg06", 0);
    b->reg07 = kv_int(h, "reg07", 0);
    b->reg09 = kv_int(h, "reg09", 0);
    b->reg0b = kv_int(h, "reg0b", 0);
    kv_str(h, "status", b->status, sizeof(b->status), "Unknown");
    kv_str(h, "health", b->health, sizeof(b->health), "Unknown");
    kv_str(h, "security", b->security, sizeof(b->security), "unknown");
    kv_str(h, "chg_status", b->chg_status_s, sizeof(b->chg_status_s), "—");
    kv_str(h, "state_last_action", b->state_action, sizeof(b->state_action),
           "none");
    kv_str(h, "state_last_result", b->state_result, sizeof(b->state_result),
           "never-run");
    kv_str(h, "state_last_time", b->state_time, sizeof(b->state_time), "");
    kv_str(h, "state_last_detail", b->state_detail,
           sizeof(b->state_detail), "");
    kv_str(h, "state_ship_action", b->ship_act_s, sizeof(b->ship_act_s),
           b->state_action);
    kv_str(h, "state_ship_result", b->ship_res_s, sizeof(b->ship_res_s),
           b->state_result);
    kv_str(h, "state_ship_time", b->ship_time_s, sizeof(b->ship_time_s),
           b->state_time);
    kv_str(h, "state_ship_detail", b->ship_det_s, sizeof(b->ship_det_s),
           b->state_detail);
    b->learn_active = kv_int(h, "learn_active", 0);
    b->learn_seen_full = kv_int(h, "learn_seen_full", 0);
    b->learn_seen_empty = kv_int(h, "learn_seen_empty", 0);
    b->learn_samples_cnt = kv_int(h, "learn_samples", 0);
    b->learn_start_fcc = kv_int(h, "learn_start_fcc", 0);
    b->learn_min_soc = kv_int(h, "learn_min_soc", 0);
    b->learn_max_soc = kv_int(h, "learn_max_soc", 0);
    kv_str(h, "learn_started", b->learn_started, sizeof(b->learn_started),
           "");
    kv_str(h, "learn_phase", b->learn_phase, sizeof(b->learn_phase), "idle");
    kv_str(h, "learn_result", b->learn_result, sizeof(b->learn_result), "");

    /* Overview */
    snprintf(buf, sizeof(buf), "%d", b->soc);
    set_text(b->ov_soc, buf);
    if (b->chg_status_s[0] && strcmp(b->chg_status_s, "not-charging") != 0) {
        snprintf(buf, sizeof(buf), "%s · %s", b->status, b->chg_status_s);
        set_text(b->ov_state, buf);
    } else {
        set_text(b->ov_state, b->status);
    }
    snprintf(buf, sizeof(buf), "%.3f V", b->voltage_mv / 1000.0);
    set_text(b->ov_voltage, buf);
    snprintf(buf, sizeof(buf), "%+.2f A", b->current_ma / 1000.0);
    set_text(b->ov_current, buf);
    fmt_temp(buf, sizeof(buf), b->temp_dc);
    set_text(b->ov_temp, buf);
    /* One quiet line carries the capacity picture; the same figures are
     * laid out in full by the Battery gauge card. */
    if (b->soc_use_ocv)
        snprintf(buf, sizeof(buf),
                 "Gauge reports %d %% · cell %.3f V suggests %d %%",
                 b->soc_gauge, b->voltage_mv / 1000.0, b->soc_ocv);
    else
        snprintf(buf, sizeof(buf), "%d / %d mAh · %d design · %d cycles",
                 b->remaining_mah, b->full_mah, b->design_mah,
                 b->cycle_count);
    set_text(b->ov_cap, buf);

    /* Charger readback line */
    snprintf(buf, sizeof(buf),
             "Hardware readback: ICHG %d mA · VREG %d mV · ITERM %d mA · "
             "IINLIM %d mA · %s",
             b->charge_current_ma, b->charge_voltage_mv, b->termination_ma,
             b->input_limit_ma,
             b->charge_enabled ? "enabled" : "disabled");
    set_text(b->chg_readback, buf);

    /* Gauge status: desired configuration vs chip read-back vs learned.
     * Read the desired values from this snapshot directly: the config
     * widgets are refreshed later in this function. */
    int des_cap = kv_int(h, "cfg_design_capacity_mah", 0);
    int des_mv = kv_int(h, "cfg_design_voltage_mv", 0);
    int des_prof = kv_int(h, "cfg_cedv_profile", 0);
    snprintf(buf, sizeof(buf), "%d mAh", des_cap);
    set_text(b->gs_des_cap, buf);
    snprintf(buf, sizeof(buf), "%d mV", des_mv);
    set_text(b->gs_des_volt, buf);
    if (des_prof > 0) {
        snprintf(buf, sizeof(buf), "Profile %d · sent (no readback)",
                 des_prof);
        set_text(b->gs_prof, buf);
        set_class(b->gs_prof, "bat-warn", 1);
    } else {
        set_text(b->gs_prof, "Profile 0 · unchanged");
        set_class(b->gs_prof, "bat-warn", 0);
    }
    snprintf(buf, sizeof(buf), "%d mAh", b->design_mah);
    set_text(b->gs_app_cap, buf);
    if (des_cap > 0 && b->design_mah > 0) {
        int match = des_cap == b->design_mah;
        set_text(b->gs_match,
                 match ? "Applied · readback matches"
                       : "Pending · readback differs");
        set_class(b->gs_match, "bat-ok", match);
        set_class(b->gs_match, "bat-warn", !match);
    } else {
        set_text(b->gs_match, "Readback unavailable");
    }
    set_text(b->gs_sec, b->security);
    snprintf(buf, sizeof(buf), "%d mAh", b->full_mah);
    set_text(b->gs_fcc, buf);
    snprintf(buf, sizeof(buf), "%d mAh", b->remaining_mah);
    set_text(b->gs_rm, buf);
    snprintf(buf, sizeof(buf), "%d", b->cycle_count);
    set_text(b->gs_cycles, buf);
    if (b->soh >= 0) {
        snprintf(buf, sizeof(buf), "%d %%", b->soh);
        set_text(b->gs_soh, buf);
    } else {
        set_text(b->gs_soh, "—");
    }

    /* Ship / BATFET */
    set_text(b->ship_batfet,
             b->batfet_dis ? "BATFET disabled (ship mode latched)"
                           : "BATFET on · battery connected");
    set_class(b->ship_batfet, "bat-err", b->batfet_dis);
    char last[256];
    snprintf(last, sizeof(last), "%s · %s%s%s", b->ship_act_s,
             b->ship_res_s, b->ship_time_s[0] ? " · " : "",
             b->ship_time_s);
    set_text(b->ship_last, last);
    set_text(b->ship_detail,
             b->ship_det_s[0] ? b->ship_det_s : "No recorded action");

    /* Learning */
    {
        char ph[40];
        snprintf(ph, sizeof(ph), "%s", b->learn_phase);
        set_text(b->learn_phase_w, ph);
    }
    {
        char sess[200];
        if (b->learn_started[0])
            snprintf(sess, sizeof(sess),
                     "%s%s · started %s · FCC %d → now %d mAh · min %d%% "
                     "max %d%%",
                     b->learn_active ? "Active · " : "",
                     b->learn_result[0] ? "recorded" : "no result",
                     b->learn_started, b->learn_start_fcc, b->full_mah,
                     b->learn_min_soc, b->learn_max_soc);
        else
            snprintf(sess, sizeof(sess), "No session");
        set_text(b->learn_session, sess);
    }
    {
        char smp[160];
        snprintf(smp, sizeof(smp),
                 "Samples %d · full %s · empty %s · log "
                 "/var/lib/echo-nano/battery-learning.csv",
                 b->learn_samples_cnt,
                 b->learn_seen_full ? "seen" : "not seen",
                 b->learn_seen_empty ? "seen" : "not seen");
        set_text(b->learn_samples, smp);
    }
    {
        char d[256];
        snprintf(d, sizeof(d), "%s%s", b->learn_active ? "Session active · " : "",
                 b->learn_result[0] ? b->learn_result
                                    : "No learning session recorded");
        set_text(b->learn_detail, d);
    }

    /* Advanced */
    snprintf(buf, sizeof(buf), "%d counts (%d mA)", b->raw_current,
             b->current_ma);
    set_text(b->adv_current, buf);
    snprintf(buf, sizeof(buf), "%d mV (raw %d mV)", b->voltage_mv,
             b->raw_voltage_mv);
    set_text(b->adv_voltage, buf);
    set_text(b->adv_security, b->security);
    if (b->soc_ocv >= 0)
        snprintf(buf, sizeof(buf), "gauge %d %% · voltage %d %% %s",
                 b->soc_gauge, b->soc_ocv,
                 b->soc_use_ocv ? "(mismatch)" : "");
    else
        snprintf(buf, sizeof(buf), "gauge %d %% · voltage estimate n/a "
                                   "(high current)", b->soc_gauge);
    set_text(b->adv_soc, buf);
    snprintf(buf, sizeof(buf), "%d", b->batt_id);
    set_text(b->adv_battid, buf);
    snprintf(buf, sizeof(buf), "00 %02x · 03 %02x · 04 %02x · 05 %02x · "
                               "06 %02x · 07 %02x · 09 %02x · 0b %02x",
             b->reg00, b->reg03, b->reg04, b->reg05, b->reg06, b->reg07,
             b->reg09, b->reg0b);
    set_text(b->adv_regs, buf);

    cfg_widgets_from_snapshot(b, h);

    if (kv_int(h, "i2c", 0))
        set_text(b->status_label, "Live · I2C ok");
    else
        set_text(b->status_label, "Live · sysfs only");
    set_class(b->status_label, "bat-ok", 1);
    set_class(b->status_label, "bat-err", 0);
    {
        time_t t = time(NULL);
        struct tm tm;
        char ts[32];
        localtime_r(&t, &tm);
        strftime(ts, sizeof(ts), "%H:%M:%S", &tm);
        snprintf(buf, sizeof(buf), "Updated %s", ts);
        set_text(b->updated_label, buf);
    }

    gtk_widget_queue_draw(b->draw_battery);
    gtk_widget_queue_draw(b->draw_flow);
}

void studio_battery_refresh(StudioBattery *b)
{
    if (!b || b->busy)
        return;
    const char *args[] = { "snapshot", NULL };
    run_helper(b, NULL, 1, 0, args);
}

/* ------------------------------------------------------------- drawing */

static void set_rgb(cairo_t *cr, int dark, int r_d, int g_d, int b_d,
                    int r_l, int g_l, int b_l)
{
    if (dark)
        cairo_set_source_rgb(cr, r_d / 255.0, g_d / 255.0, b_d / 255.0);
    else
        cairo_set_source_rgb(cr, r_l / 255.0, g_l / 255.0, b_l / 255.0);
}

static void set_rgba(cairo_t *cr, int dark, int r_d, int g_d, int b_d,
                     int r_l, int g_l, int b_l, double a)
{
    if (dark)
        cairo_set_source_rgba(cr, r_d / 255.0, g_d / 255.0, b_d / 255.0, a);
    else
        cairo_set_source_rgba(cr, r_l / 255.0, g_l / 255.0, b_l / 255.0, a);
}

static void draw_text(cairo_t *cr, double x, double y, const char *s,
                      double size, int bold, int dark, int muted)
{
    cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL,
                           bold ? CAIRO_FONT_WEIGHT_BOLD
                                : CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, size);
    if (muted)
        set_rgb(cr, dark, 154, 144, 131, 110, 102, 92);
    else
        set_rgb(cr, dark, 241, 234, 224, 36, 31, 25);
    cairo_move_to(cr, x, y);
    cairo_show_text(cr, s);
}

static void round_rect(cairo_t *cr, double x, double y, double w, double h,
                       double r)
{
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
    cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI);
    cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2);
    cairo_close_path(cr);
}

static void battery_color(StudioBattery *b, double *r, double *g, double *bl)
{
    if (b->current_ma > 20) {
        *r = 124 / 255.0; *g = 196 / 255.0; *bl = 142 / 255.0;
    } else if (b->soc <= 15) {
        *r = 229 / 255.0; *g = 131 / 255.0; *bl = 117 / 255.0;
    } else if (b->soc <= 30) {
        *r = 224 / 255.0; *g = 164 / 255.0; *bl = 90 / 255.0;
    } else {
        *r = 138 / 255.0; *g = 168 / 255.0; *bl = 232 / 255.0;
    }
}

static void draw_battery(GtkDrawingArea *area, cairo_t *cr, int w, int h,
                         gpointer data)
{
    (void)area;
    StudioBattery *b = data;
    double bx = 12, by = h * 0.16, bw = w - 58, bh = h * 0.68;
    double rad = 14;

    /* body outline */
    round_rect(cr, bx, by, bw, bh, rad);
    cairo_set_line_width(cr, 1.5);
    set_rgb(cr, b->dark, 67, 59, 49, 199, 190, 177);
    cairo_stroke(cr);

    /* terminal */
    round_rect(cr, bx + bw + 5, by + bh * 0.34, 9, bh * 0.32, 3);
    set_rgb(cr, b->dark, 67, 59, 49, 199, 190, 177);
    cairo_fill(cr);

    if (!b->present) {
        draw_text(cr, bx + 22, by + bh / 2 + 8, "No battery", 18, 1, b->dark,
                  1);
        return;
    }

    double pct = b->soc < 0 ? 0 : b->soc > 100 ? 100 : b->soc;
    double inset = 6;
    double fill_w = (bw - 2 * inset) * pct / 100.0;
    if (fill_w > 0.5) {
        cairo_save(cr);
        round_rect(cr, bx + inset, by + inset, bw - 2 * inset,
                   bh - 2 * inset, rad - 5);
        cairo_clip(cr);
        double r, g, bl;
        battery_color(b, &r, &g, &bl);
        cairo_set_source_rgba(cr, r, g, bl, 0.85);
        cairo_rectangle(cr, bx + inset, by + inset, fill_w,
                        bh - 2 * inset);
        cairo_fill(cr);
        cairo_restore(cr);
    }

    /* No ticks or in-cell labels: the figure below the cell is the one place
     * the state-of-charge is read, so the cell itself stays a clean object. */
}

/* Sankey-style ribbons, after the reference panel: solid streams whose width
 * follows the power they carry, with a rounded cap at both ends.  There are
 * deliberately no dashes and no halo; a dotted line reads as an error state
 * and the reference uses continuous ribbons throughout. */
static void ribbon(cairo_t *cr, StudioBattery *b, double x1, double y1,
                   double x2, double y2, double width, double r, double g,
                   double bl, double alpha)
{
    double dx = (x2 - x1) * 0.55;
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    if (b->dark)
        cairo_set_source_rgba(cr, r / 255.0, g / 255.0, bl / 255.0, alpha);
    else
        cairo_set_source_rgba(cr, r * 0.7 / 255.0, g * 0.7 / 255.0,
                              bl * 0.7 / 255.0, fmin(1.0, alpha + 0.05));
    cairo_set_line_width(cr, width);
    cairo_move_to(cr, x1, y1);
    cairo_curve_to(cr, x1 + dx, y1, x2 - dx, y2, x2, y2);
    cairo_stroke(cr);
}

static void draw_text_rgb(cairo_t *cr, double x, double y, const char *s,
                          double size, double r, double g, double bl)
{
    cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL,
                           CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, size);
    cairo_set_source_rgb(cr, r, g, bl);
    cairo_move_to(cr, x, y);
    cairo_show_text(cr, s);
}

static void draw_text_mid(cairo_t *cr, double cx, double y, const char *s,
                          double size, int dark, int muted)
{
    cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL,
                           CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, size);
    cairo_text_extents_t ext;
    cairo_text_extents(cr, s, &ext);
    draw_text(cr, cx - ext.width / 2, y, s, size, 0, dark, muted);
}

/* A translucent chip carries the figure at one end of a stream, as in the
 * reference: tinted surface, role label, value, and a short note. */
static void flow_chip(cairo_t *cr, StudioBattery *b, double x, double y,
                      double w, double h, const char *title,
                      const char *value, const char *note, int accent,
                      double ar, double ag, double ab)
{
    round_rect(cr, x, y, w, h, 14);
    if (accent) {
        cairo_set_source_rgba(cr, ar / 255.0, ag / 255.0, ab / 255.0,
                              b->dark ? 0.14 : 0.13);
        cairo_fill_preserve(cr);
        cairo_set_source_rgba(cr, ar / 255.0, ag / 255.0, ab / 255.0,
                              b->dark ? 0.30 : 0.26);
    } else {
        set_rgba(cr, b->dark, 233, 226, 214, 36, 31, 25, 0.07);
        cairo_fill_preserve(cr);
        set_rgba(cr, b->dark, 233, 226, 214, 36, 31, 25, 0.16);
    }
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);

    draw_text(cr, x + 12, y + 18, title, 9.5, 0, b->dark, 1);
    if (accent) {
        double k = b->dark ? 1.0 : 0.7;
        draw_text_rgb(cr, x + 12, y + 41, value, 16, ar * k / 255.0,
                      ag * k / 255.0, ab * k / 255.0);
    } else {
        draw_text(cr, x + 12, y + 41, value, 16, 0, b->dark, 0);
    }
    if (note && note[0])
        draw_text(cr, x + 12, y + 57, note, 10, 0, b->dark, 1);
}

static void draw_flow(GtkDrawingArea *area, cairo_t *cr, int w, int h,
                      gpointer data)
{
    (void)area;
    StudioBattery *b = data;

    int charging = b->current_ma > 20 && b->online;
    int discharging = !b->online && b->current_ma < -20;
    double battery_w = fabs(b->power_mw) / 1000.0;
    /* The limit is an input-current ceiling; the input voltage is the
     * measured VBUS (12 V Type-C supply here), never an assumed 5 V. */
    double input_v = b->vbus_mv > 0 ? b->vbus_mv / 1000.0 : 5.0;
    double input_w = b->input_limit_ma / 1000.0 * input_v;
    double scale = 25.0;
    double bw_in = b->online ? 5 + 11 * fmin(input_w / scale, 1.0) : 2;
    double bw_batt = 4 + 11 * fmin(battery_w / scale, 1.0);
    /* SYS current is not measurable, so the system branch keeps a fixed
     * width — clearly thinner than the input, but not a hairline, so the
     * split still reads as one stream dividing in two. */
    double bw_load = 7;

    double in_w = 96, in_h = 64, in_x = 4;
    double in_y = (h - in_h) / 2;
    double out_w = 116, out_x = w - out_w - 4;
    double bat_y = 8, load_y = h - 64 - 8;
    double split_x = 158;
    double in_cy = in_y + in_h / 2;
    double bat_cy = bat_y + 32;
    double load_cy = load_y + 32;

    char val[96], note[96];

    /* Input trunk (neutral) splits into the coloured outputs, the way the
     * reference draws one charger ribbon dividing into battery and system. */
    if (b->online) {
        ribbon(cr, b, in_x + in_w, in_cy, split_x, in_cy, bw_in,
               154, 144, 131, 0.65);
        ribbon(cr, b, split_x, in_cy, out_x, bat_cy,
               charging ? bw_batt : 2, 124, 196, 142,
               charging ? 0.95 : 0.30);
        ribbon(cr, b, split_x, in_cy, out_x, load_cy, bw_load,
               138, 168, 232, 0.9);

        if (charging) {
            snprintf(val, sizeof(val), "%.2f W", battery_w);
            draw_text_mid(cr, (split_x + out_x) / 2,
                          (in_cy + bat_cy) / 2 - 10, val, 10, b->dark, 0);
        }
    } else if (discharging) {
        /* Battery feeds the system through the BATFET: one vertical ribbon. */
        ribbon(cr, b, out_x + out_w / 2, bat_y + 64, out_x + out_w / 2,
               load_y, bw_batt, 176, 160, 224, 0.9);
        snprintf(val, sizeof(val), "%.2f W", battery_w);
        draw_text(cr, out_x + out_w / 2 + 8, (bat_y + 64 + load_y) / 2,
                  val, 10, 0, b->dark, 0);
    }

    /* chips */
    if (b->online) {
        snprintf(val, sizeof(val), "≤%.0f W", input_w);
        snprintf(note, sizeof(note), "%s",
                 b->vbus_mv ? "12 V input" : "VBUS present");
    } else {
        snprintf(val, sizeof(val), "%s", "—");
        snprintf(note, sizeof(note), "%s", "no VBUS");
    }
    flow_chip(cr, b, in_x, in_y, in_w, in_h, "USB-C input", val, note, 0,
              0, 0, 0);

    snprintf(val, sizeof(val), "%d%%", b->soc);
    snprintf(note, sizeof(note), "%.2f V · %s", b->voltage_mv / 1000.0,
             charging ? "charging" : discharging ? "supplying" : "idle");
    flow_chip(cr, b, out_x, bat_y, out_w, 64, "Battery", val, note,
              b->present, 124, 196, 142);

    if (discharging) {
        snprintf(val, sizeof(val), "%.2f W", battery_w);
        snprintf(note, sizeof(note), "%s", "battery measured");
    } else if (b->vsys_mv >= 3000) {
        /* The BQ25895 exposes the SYS rail voltage, but no SYS current.
         * With no adapter REG0F reads a 2304 mV baseline, not a real rail. */
        snprintf(val, sizeof(val), "%.2f V", b->vsys_mv / 1000.0);
        snprintf(note, sizeof(note), "%s", "SYS rail");
    } else {
        snprintf(val, sizeof(val), "%s", "—");
        snprintf(note, sizeof(note), "%s", "not measurable");
    }
    flow_chip(cr, b, out_x, load_y, out_w, 64, "System load", val, note,
              discharging, 176, 160, 224);
}

/* ------------------------------------------------------------- widgets */

static GtkWidget *vbox(int spacing)
{
    GtkWidget *b = gtk_box_new(GTK_ORIENTATION_VERTICAL, spacing);
    return b;
}

static GtkWidget *hbox(int spacing)
{
    return gtk_box_new(GTK_ORIENTATION_HORIZONTAL, spacing);
}

static GtkWidget *title_label(const char *text, const char *css)
{
    GtkWidget *l = gtk_label_new(text);
    gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
    gtk_widget_set_halign(l, GTK_ALIGN_START);
    gtk_widget_add_css_class(l, css);
    return l;
}

static GtkWidget *card_begin(const char *title, GtkWidget **out_body)
{
    GtkWidget *card = vbox(8);
    gtk_widget_add_css_class(card, "bat-card");
    gtk_widget_set_hexpand(card, TRUE);
    GtkWidget *t = gtk_label_new(title);
    gtk_label_set_xalign(GTK_LABEL(t), 0.0f);
    gtk_widget_add_css_class(t, "bat-card-title");
    gtk_box_append(GTK_BOX(card), t);
    GtkWidget *body = vbox(6);
    gtk_box_append(GTK_BOX(card), body);
    if (out_body)
        *out_body = body;
    return card;
}

static GtkWidget *value_label(const char *text, const char *css)
{
    GtkWidget *l = gtk_label_new(text);
    gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
    gtk_widget_set_halign(l, GTK_ALIGN_START);
    if (css)
        gtk_widget_add_css_class(l, css);
    return l;
}

/* Proxy note: wraps so its natural width cannot force the window wider than
 * the 1280 px desktop layout. */
static GtkWidget *note_label(const char *text)
{
    GtkWidget *l = value_label(text, "bat-note");
    gtk_label_set_wrap(GTK_LABEL(l), TRUE);
    gtk_label_set_wrap_mode(GTK_LABEL(l), PANGO_WRAP_WORD_CHAR);
    gtk_widget_set_hexpand(l, TRUE);
    return l;
}

static void add_kv_row(GtkGrid *grid, int row, const char *key,
                       GtkWidget **out_value)
{
    GtkWidget *k = value_label(key, "bat-key");
    GtkWidget *v = value_label("—", "bat-val");
    gtk_widget_set_hexpand(v, TRUE);
    gtk_widget_set_halign(v, GTK_ALIGN_END);
    gtk_grid_attach(grid, k, 0, row, 1, 1);
    gtk_grid_attach(grid, v, 1, row, 1, 1);
    if (out_value)
        *out_value = v;
}

/* A settings row: name and hint on the left, one control of fixed width on
 * the right.  The control must not expand: a form that stretches its fields
 * across a wide window is what forced the whole page to 1600 px wide. */
static void add_form_row(GtkGrid *grid, int row, const char *label,
                         GtkWidget *field, const char *hint)
{
    GtkWidget *key = vbox(2);
    GtkWidget *l = value_label(label, "bat-key");
    gtk_box_append(GTK_BOX(key), l);
    if (hint) {
        GtkWidget *h = value_label(hint, "bat-note");
        gtk_label_set_wrap(GTK_LABEL(h), TRUE);
        gtk_box_append(GTK_BOX(key), h);
    }
    gtk_widget_set_hexpand(key, TRUE);
    gtk_grid_attach(grid, key, 0, row, 1, 1);

    /* Switches keep their own natural size; a width request stretches the
     * gtk switch into a giant pill. */
    if (GTK_IS_SWITCH(field)) {
        gtk_widget_set_hexpand(field, FALSE);
        gtk_widget_set_halign(field, GTK_ALIGN_END);
    } else if (GTK_IS_DROP_DOWN(field)) {
        gtk_widget_set_size_request(field, 180, -1);
        gtk_widget_set_hexpand(field, FALSE);
        gtk_widget_set_halign(field, GTK_ALIGN_END);
    } else if (GTK_IS_SPIN_BUTTON(field)) {
        gtk_widget_set_size_request(field, 150, -1);
        gtk_widget_set_hexpand(field, FALSE);
        gtk_widget_set_halign(field, GTK_ALIGN_END);
    } else {
        gtk_widget_set_size_request(field, 170, -1);
        gtk_widget_set_hexpand(field, FALSE);
        gtk_widget_set_halign(field, GTK_ALIGN_END);
    }
    gtk_grid_attach(grid, field, 1, row, 1, 1);
}

static GtkWidget *spin_new(int min, int max, int step, int value)
{
    GtkWidget *s = gtk_spin_button_new_with_range(min, max, step);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(s), value);
    gtk_spin_button_set_numeric(GTK_SPIN_BUTTON(s), TRUE);
    gtk_widget_set_hexpand(s, FALSE);
    gtk_widget_set_size_request(s, 150, -1);
    return s;
}

static GtkWidget *button_new(const char *text, const char *css)
{
    GtkWidget *b = gtk_button_new_with_label(text);
    if (css)
        gtk_widget_add_css_class(b, css);
    return b;
}

/* ------------------------------------------------------------- actions */

static void gauge_apply_clicked(GtkButton *btn, gpointer data)
{
    (void)btn;
    StudioBattery *b = data;
    if (b->updating || b->busy)
        return;
    char cap[32], volt[32], prof[32];
    g_snprintf(cap, sizeof(cap), "design_capacity_mah=%d",
               gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(
                   b->gauge_cap)));
    g_snprintf(volt, sizeof(volt), "design_voltage_mv=%d",
               gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(
                   b->gauge_volt)));
    g_snprintf(prof, sizeof(prof), "cedv_profile=%d",
               gtk_drop_down_get_selected(GTK_DROP_DOWN(b->gauge_profile)));
    static const char *chems[] = { "li-ion", "li-po", "lifepo4", "lto",
                                   "other" };
    char chem[64];
    guint sel = gtk_drop_down_get_selected(GTK_DROP_DOWN(b->gauge_chem));
    g_snprintf(chem, sizeof(chem), "chemistry=%s",
               chems[sel < 5 ? sel : 0]);
    const char *args[] = { "set", cap, volt, chem, prof, "--gauge", NULL };
    b->cfg_loaded = 0;
    run_helper(b, "Battery gauge written and verified", 0, 1, args);
}

static void charger_apply_clicked(GtkButton *btn, gpointer data)
{
    (void)btn;
    StudioBattery *b = data;
    if (b->updating || b->busy)
        return;
    char en[48], cur[48], vol[48], term[48], pre[48], iin[48];
    g_snprintf(en, sizeof(en), "charger_enabled=%d",
               gtk_switch_get_active(GTK_SWITCH(b->chg_enable)) ? 1 : 0);
    g_snprintf(cur, sizeof(cur), "charge_current_ma=%d",
               gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(
                   b->chg_current)));
    g_snprintf(vol, sizeof(vol), "charge_voltage_mv=%d",
               gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(
                   b->chg_voltage)));
    g_snprintf(term, sizeof(term), "termination_current_ma=%d",
               gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(b->chg_term)));
    g_snprintf(pre, sizeof(pre), "precharge_current_ma=%d",
               gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(
                   b->chg_prechg)));
    g_snprintf(iin, sizeof(iin), "input_current_limit_ma=%d",
               gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(
                   b->chg_iinlim)));
    const char *args[] = { "set", en, cur, vol, term, pre, iin, "--apply",
                           NULL };
    b->cfg_loaded = 0;
    run_helper(b, "Charger settings applied and read back", 0, 1, args);
}

static void ship_switch_changed(GObject *obj, GParamSpec *pspec, gpointer data)
{
    (void)pspec;
    StudioBattery *b = data;
    if (b->updating || b->busy)
        return;
    int on = gtk_switch_get_active(GTK_SWITCH(obj)) ? 1 : 0;
    char val[48];
    g_snprintf(val, sizeof(val), "ship_on_shutdown=%d", on);
    const char *args[] = { "set", val, NULL };
    b->cfg_loaded = 0;
    run_helper(b, on ? "Ship mode on shutdown enabled"
                     : "Ship mode on shutdown disabled",
               0, 1, args);
}

static GtkWidget *dialog_new(StudioBattery *b, const char *title)
{
    GtkWidget *d = gtk_dialog_new();
    gtk_window_set_title(GTK_WINDOW(d), title);
    GtkRoot *root = gtk_widget_get_root(b->page);
    if (GTK_IS_WINDOW(root))
        gtk_window_set_transient_for(GTK_WINDOW(d), GTK_WINDOW(root));
    gtk_window_set_modal(GTK_WINDOW(d), TRUE);
    gtk_window_set_default_size(GTK_WINDOW(d), 460, -1);
    g_object_set_data(G_OBJECT(d), "studio-battery", b);
    return d;
}

/* Text inside dialogs wraps: an unwrapped sentence makes the dialog wider
 * than the screen, which hides the buttons. */
static GtkWidget *dialog_label(const char *text)
{
    GtkWidget *l = gtk_label_new(text);
    gtk_label_set_wrap(GTK_LABEL(l), TRUE);
    gtk_label_set_wrap_mode(GTK_LABEL(l), PANGO_WRAP_WORD_CHAR);
    gtk_label_set_max_width_chars(GTK_LABEL(l), 46);
    gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
    gtk_label_set_yalign(GTK_LABEL(l), 0.0f);
    return l;
}

static void dialog_add_body(GtkWidget *d, GtkWidget *body)
{
    GtkWidget *area = gtk_dialog_get_content_area(GTK_DIALOG(d));
    gtk_widget_set_margin_start(area, 18);
    gtk_widget_set_margin_end(area, 18);
    gtk_widget_set_margin_top(area, 14);
    gtk_widget_set_margin_bottom(area, 10);
    gtk_box_append(GTK_BOX(area), body);
}

static void offsets_go(GtkDialog *d, int response, gpointer data)
{
    StudioBattery *b = data;
    gtk_window_destroy(GTK_WINDOW(d));
    if (response != GTK_RESPONSE_OK)
        return;
    const char *args[] = { "calibrate", "offsets", NULL };
    run_helper(b, "Board and CC offsets computed", 0, 1, args);
}

static void offsets_clicked(GtkButton *btn, gpointer data)
{
    (void)btn;
    StudioBattery *b = data;
    GtkWidget *d = dialog_new(b, "Compute CC and board offset");
    GtkWidget *box = vbox(10);
    gtk_box_append(GTK_BOX(box), dialog_label(
        "The gauge will momentarily stop counting charge while it computes "
        "both offsets. This takes up to about 15 seconds. The battery stays "
        "connected and the system keeps running."));
    dialog_add_body(d, box);
    gtk_dialog_add_button(GTK_DIALOG(d), "Cancel", GTK_RESPONSE_CANCEL);
    gtk_dialog_add_button(GTK_DIALOG(d), "Compute offsets", GTK_RESPONSE_OK);
    g_signal_connect(d, "response", G_CALLBACK(offsets_go), b);
    gtk_window_present(GTK_WINDOW(d));
}

typedef struct {
    StudioBattery *b;
    GtkWidget *spin;
} ValuePrompt;

static void current_prompt_go(GtkDialog *d, int response, gpointer data)
{
    ValuePrompt *p = data;
    int v = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(p->spin));
    StudioBattery *b = p->b;
    gtk_window_destroy(GTK_WINDOW(d));
    if (response == GTK_RESPONSE_OK) {
        char val[48];
        g_snprintf(val, sizeof(val), "%d", v);
        const char *args[] = { "calibrate", "current", val, NULL };
        run_helper(b, "Current calibration written and verified", 0, 1,
                   args);
    }
    g_free(p);
}

static void current_prompt_clicked(GtkButton *btn, gpointer data)
{
    (void)btn;
    StudioBattery *b = data;
    GtkWidget *d = dialog_new(b, "Calibrate current");
    GtkWidget *box = vbox(10);
    gtk_box_append(GTK_BOX(box), dialog_label(
        "Apply a stable, known discharge load and enter the current you "
        "measured with a clamp meter. The gauge samples the raw current and "
        "writes CC Gain and CC Delta; it does not invent a value."));
    GtkWidget *row = hbox(8);
    gtk_box_append(GTK_BOX(row), gtk_label_new("Known current (mA):"));
    GtkWidget *spin = spin_new(100, 5000, 50, 1000);
    gtk_widget_set_hexpand(spin, TRUE);
    gtk_box_append(GTK_BOX(row), spin);
    gtk_box_append(GTK_BOX(box), row);
    dialog_add_body(d, box);
    gtk_dialog_add_button(GTK_DIALOG(d), "Cancel", GTK_RESPONSE_CANCEL);
    gtk_dialog_add_button(GTK_DIALOG(d), "Calibrate", GTK_RESPONSE_OK);
    ValuePrompt *p = g_new0(ValuePrompt, 1);
    p->b = b;
    p->spin = spin;
    g_signal_connect(d, "response", G_CALLBACK(current_prompt_go), p);
    gtk_window_present(GTK_WINDOW(d));
}

static void voltage_prompt_go(GtkDialog *d, int response, gpointer data)
{
    ValuePrompt *p = data;
    int v = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(p->spin));
    StudioBattery *b = p->b;
    gtk_window_destroy(GTK_WINDOW(d));
    if (response == GTK_RESPONSE_OK) {
        char val[48];
        g_snprintf(val, sizeof(val), "%d", v);
        const char *args[] = { "calibrate", "voltage", val, NULL };
        run_helper(b, "Voltage offset written and verified", 0, 1, args);
    }
    g_free(p);
}

static void voltage_prompt_clicked(GtkButton *btn, gpointer data)
{
    (void)btn;
    StudioBattery *b = data;
    GtkWidget *d = dialog_new(b, "Calibrate pack voltage");
    GtkWidget *box = vbox(10);
    gtk_box_append(GTK_BOX(box), dialog_label(
        "Measure the pack voltage at the battery terminals and enter it in "
        "millivolts. The gauge stores the difference as a ±127 mV offset."));
    GtkWidget *row = hbox(8);
    gtk_box_append(GTK_BOX(row), gtk_label_new("Measured voltage (mV):"));
    GtkWidget *spin = spin_new(2500, 4400, 10, 3700);
    gtk_widget_set_hexpand(spin, TRUE);
    gtk_box_append(GTK_BOX(row), spin);
    gtk_box_append(GTK_BOX(box), row);
    dialog_add_body(d, box);
    gtk_dialog_add_button(GTK_DIALOG(d), "Cancel", GTK_RESPONSE_CANCEL);
    gtk_dialog_add_button(GTK_DIALOG(d), "Calibrate", GTK_RESPONSE_OK);
    ValuePrompt *p = g_new0(ValuePrompt, 1);
    p->b = b;
    p->spin = spin;
    g_signal_connect(d, "response", G_CALLBACK(voltage_prompt_go), p);
    gtk_window_present(GTK_WINDOW(d));
}

static void cal_read_clicked(GtkButton *btn, gpointer data)
{
    (void)btn;
    StudioBattery *b = data;
    const char *args[] = { "calibrate", "snapshot", NULL };
    run_helper(b, "Calibration values read", 0, 0, args);
}

static void learning_start_go(GtkDialog *d, int response, gpointer data)
{
    StudioBattery *b = data;
    gtk_window_destroy(GTK_WINDOW(d));
    if (response != GTK_RESPONSE_OK)
        return;
    const char *args[] = { "learn", "start", NULL };
    run_helper(b, "Learning session started", 0, 1, args);
}

static void learning_start_clicked(GtkButton *btn, gpointer data)
{
    (void)btn;
    StudioBattery *b = data;
    GtkWidget *d = dialog_new(b, "Start capacity learning");
    GtkWidget *box = vbox(10);
    gtk_box_append(GTK_BOX(box), dialog_label(
        "Capacity learning is performed by the gauge during a real cycle: "
        "charge to full, then discharge to empty. This records the starting "
        "Full Charge Capacity and the session markers; it does not change "
        "the gauge's configuration."));
    dialog_add_body(d, box);
    gtk_dialog_add_button(GTK_DIALOG(d), "Cancel", GTK_RESPONSE_CANCEL);
    gtk_dialog_add_button(GTK_DIALOG(d), "Start session", GTK_RESPONSE_OK);
    g_signal_connect(d, "response", G_CALLBACK(learning_start_go), b);
    gtk_window_present(GTK_WINDOW(d));
}

static void learning_finish_go(GtkDialog *d, int response, gpointer data)
{
    (void)d;
    StudioBattery *b = data;
    if (response != GTK_RESPONSE_OK)
        return;
    const char *args[] = { "learn", "finish", NULL };
    run_helper(b, "Learning session closed", 0, 1, args);
}

static void learning_finish_clicked(GtkButton *btn, gpointer data)
{
    (void)btn;
    StudioBattery *b = data;
    GtkWidget *d = dialog_new(b, "Finish capacity learning");
    GtkWidget *box = vbox(10);
    gtk_box_append(GTK_BOX(box), dialog_label(
        "Finish closes the session record. It does not write the gauge, does "
        "not change FCC or Remaining charge, and does not power off the "
        "device. A system power-off at a low battery level comes from the "
        "OS power policy, not from this button."));
    if (!(b->learn_seen_full && b->learn_seen_empty))
        gtk_box_append(GTK_BOX(box), dialog_label(
            "This session did not observe both a full and an empty state, so "
            "it will be recorded as incomplete and cannot be used as a "
            "learning result."));
    dialog_add_body(d, box);
    gtk_dialog_add_button(GTK_DIALOG(d), "Cancel", GTK_RESPONSE_CANCEL);
    gtk_dialog_add_button(GTK_DIALOG(d), "Finish session", GTK_RESPONSE_OK);
    g_signal_connect(d, "response", G_CALLBACK(learning_finish_go), b);
    gtk_window_present(GTK_WINDOW(d));
}

static void learning_abort_clicked(GtkButton *btn, gpointer data)
{
    (void)btn;
    StudioBattery *b = data;
    const char *args[] = { "learn", "abort", NULL };
    run_helper(b, "Learning session aborted", 0, 1, args);
}

typedef struct {
    StudioBattery *b;
    GtkWidget *confirm;
} ShipPrompt;

static void ship_go(GtkDialog *d, int response, gpointer data)
{
    ShipPrompt *p = data;
    StudioBattery *b = p->b;
    gtk_window_destroy(GTK_WINDOW(d));
    if (response == GTK_RESPONSE_OK) {
        const char *args[] = { "ship-now", "--confirm", NULL };
        run_helper(b, "Ship mode entered — device powering off", 0, 0, args);
    }
    g_free(p);
}

static void ship_check_toggled(GtkCheckButton *c, gpointer data)
{
    GtkWidget *confirm = data;
    gtk_widget_set_sensitive(confirm,
                             gtk_check_button_get_active(c));
}

static void ship_now_clicked(GtkButton *btn, gpointer data)
{
    (void)btn;
    StudioBattery *b = data;
    GtkWidget *d = dialog_new(b, "Enter ship mode now");
    GtkWidget *box = vbox(10);
    gtk_box_append(GTK_BOX(box), dialog_label(
        "This immediately disables the BATFET and removes battery power from "
        "the board. The device will power off and will not start until it is "
        "connected to USB power. Unsaved work will be lost."));
    GtkWidget *check = gtk_check_button_new_with_label(
        "I understand and want to cut battery power now");
    gtk_box_append(GTK_BOX(box), check);
    dialog_add_body(d, box);
    gtk_dialog_add_button(GTK_DIALOG(d), "Cancel", GTK_RESPONSE_CANCEL);
    GtkWidget *go = gtk_dialog_add_button(GTK_DIALOG(d), "Enter ship mode",
                                          GTK_RESPONSE_OK);
    gtk_widget_add_css_class(go, "destructive-action");
    gtk_widget_set_sensitive(go, FALSE);
    g_signal_connect(check, "toggled", G_CALLBACK(ship_check_toggled), go);
    ShipPrompt *p = g_new0(ShipPrompt, 1);
    p->b = b;
    p->confirm = go;
    g_signal_connect(d, "response", G_CALLBACK(ship_go), p);
    gtk_window_present(GTK_WINDOW(d));
}

static void defaults_go(GtkDialog *d, int response, gpointer data)
{
    StudioBattery *b = data;
    gtk_window_destroy(GTK_WINDOW(d));
    if (response != GTK_RESPONSE_OK)
        return;
    b->cfg_loaded = 0;
    const char *args[] = { "reset-defaults", NULL };
    run_helper(b, "Default configuration restored and applied", 0, 1, args);
}

static void defaults_clicked(GtkButton *btn, gpointer data)
{
    (void)btn;
    StudioBattery *b = data;
    GtkWidget *d = dialog_new(b, "Restore default battery settings");
    GtkWidget *box = vbox(10);
    gtk_box_append(GTK_BOX(box), dialog_label(
        "This replaces the saved configuration with the built-in defaults "
        "(3000 mAh, 3.7 V, 1472 mA charge, 4192 mV, ship mode on) and applies "
        "them to both chips. Existing calibration values are not erased."));
    dialog_add_body(d, box);
    gtk_dialog_add_button(GTK_DIALOG(d), "Cancel", GTK_RESPONSE_CANCEL);
    gtk_dialog_add_button(GTK_DIALOG(d), "Restore defaults",
                          GTK_RESPONSE_OK);
    g_signal_connect(d, "response", G_CALLBACK(defaults_go), b);
    gtk_window_present(GTK_WINDOW(d));
}

/* --------------------------------------------------------------- build */

static GtkWidget *build_overview(StudioBattery *b)
{
    GtkWidget *body;
    GtkWidget *card = card_begin("Battery overview", &body);
    gtk_widget_set_size_request(card, 300, -1);

    b->draw_battery = gtk_drawing_area_new();
    gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(b->draw_battery),
                                       270);
    gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(b->draw_battery),
                                        132);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(b->draw_battery),
                                   draw_battery, b, NULL);
    gtk_box_append(GTK_BOX(body), b->draw_battery);

    GtkWidget *soc_row = hbox(4);
    b->ov_soc = value_label("—", "bat-big");
    gtk_box_append(GTK_BOX(soc_row), b->ov_soc);
    GtkWidget *pct = value_label("%", "bat-unit");
    gtk_widget_set_valign(pct, GTK_ALIGN_END);
    gtk_widget_set_margin_bottom(pct, 10);
    gtk_box_append(GTK_BOX(soc_row), pct);
    GtkWidget *sp = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_hexpand(sp, TRUE);
    gtk_box_append(GTK_BOX(soc_row), sp);
    b->ov_state = value_label("—", "bat-val");
    gtk_widget_set_valign(b->ov_state, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(soc_row), b->ov_state);
    gtk_box_append(GTK_BOX(body), soc_row);

    b->ov_cap = value_label("—", "bat-note");
    gtk_label_set_wrap(GTK_LABEL(b->ov_cap), TRUE);
    gtk_label_set_wrap_mode(GTK_LABEL(b->ov_cap), PANGO_WRAP_WORD_CHAR);
    gtk_box_append(GTK_BOX(body), b->ov_cap);

    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(grid), 16);
    gtk_grid_set_row_spacing(GTK_GRID(grid), 4);
    add_kv_row(GTK_GRID(grid), 0, "Voltage", &b->ov_voltage);
    add_kv_row(GTK_GRID(grid), 1, "Current", &b->ov_current);
    add_kv_row(GTK_GRID(grid), 2, "Temperature", &b->ov_temp);
    add_kv_row(GTK_GRID(grid), 3, "Health", &b->ov_health);
    gtk_box_append(GTK_BOX(body), grid);
    return card;
}

static GtkWidget *build_power_flow(StudioBattery *b)
{
    GtkWidget *body;
    GtkWidget *card = card_begin("Power flow", &body);
    gtk_widget_set_hexpand(card, TRUE);

    b->draw_flow = gtk_drawing_area_new();
    gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(b->draw_flow), 430);
    gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(b->draw_flow), 200);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(b->draw_flow), draw_flow,
                                   b, NULL);
    gtk_widget_set_hexpand(b->draw_flow, TRUE);
    gtk_widget_set_vexpand(b->draw_flow, TRUE);
    gtk_box_append(GTK_BOX(body), b->draw_flow);

    b->flow_caption = value_label(
        "Battery power is measured (V × I). USB input power is a ceiling: "
        "measured VBUS × configured input limit. The BQ25895 exposes VSYS "
        "voltage but no SYS current, so system load power is shown only "
        "while discharging (battery measured); otherwise the node shows the "
        "measured SYS rail voltage.", "bat-note");
    gtk_label_set_wrap(GTK_LABEL(b->flow_caption), TRUE);
    gtk_box_append(GTK_BOX(body), b->flow_caption);
    return card;
}

/* C — Gauge status.  Three columns, because "what was asked for", "what the
 * chip read back" and "what the gauge learned" are different facts and used
 * to be shown as one. */
static GtkWidget *build_gauge_status(StudioBattery *b)
{
    GtkWidget *body;
    GtkWidget *card = card_begin("Gauge status · BQ27220", &body);

    GtkWidget *cols = hbox(24);
    GtkWidget *desired = vbox(6), *applied = vbox(6), *learned = vbox(6);
    gtk_widget_set_hexpand(desired, TRUE);
    gtk_widget_set_hexpand(applied, TRUE);
    gtk_widget_set_hexpand(learned, TRUE);

    gtk_box_append(GTK_BOX(desired), value_label("Desired", "bat-key"));
    GtkWidget *dgrid = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(dgrid), 12);
    gtk_grid_set_row_spacing(GTK_GRID(dgrid), 4);
    add_kv_row(GTK_GRID(dgrid), 0, "Design capacity", &b->gs_des_cap);
    add_kv_row(GTK_GRID(dgrid), 1, "Design voltage", &b->gs_des_volt);
    gtk_box_append(GTK_BOX(desired), dgrid);
    b->gs_prof = value_label("—", "bat-note");
    gtk_label_set_wrap(GTK_LABEL(b->gs_prof), TRUE);
    gtk_box_append(GTK_BOX(desired), b->gs_prof);

    gtk_box_append(GTK_BOX(applied), value_label("Applied (readback)", "bat-key"));
    GtkWidget *agrid = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(agrid), 12);
    gtk_grid_set_row_spacing(GTK_GRID(agrid), 4);
    add_kv_row(GTK_GRID(agrid), 0, "Design capacity", &b->gs_app_cap);
    add_kv_row(GTK_GRID(agrid), 1, "Gauge security", &b->gs_sec);
    gtk_box_append(GTK_BOX(applied), agrid);
    b->gs_match = value_label("—", "bat-note");
    gtk_label_set_wrap(GTK_LABEL(b->gs_match), TRUE);
    gtk_box_append(GTK_BOX(applied), b->gs_match);

    gtk_box_append(GTK_BOX(learned), value_label("Learned (gauge)", "bat-key"));
    GtkWidget *lgrid = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(lgrid), 12);
    gtk_grid_set_row_spacing(GTK_GRID(lgrid), 4);
    add_kv_row(GTK_GRID(lgrid), 0, "Full charge capacity", &b->gs_fcc);
    add_kv_row(GTK_GRID(lgrid), 1, "Remaining charge", &b->gs_rm);
    add_kv_row(GTK_GRID(lgrid), 2, "Cycle count", &b->gs_cycles);
    add_kv_row(GTK_GRID(lgrid), 3, "State of health", &b->gs_soh);
    gtk_box_append(GTK_BOX(learned), lgrid);

    gtk_box_append(GTK_BOX(cols), desired);
    gtk_box_append(GTK_BOX(cols), applied);
    gtk_box_append(GTK_BOX(cols), learned);
    gtk_box_append(GTK_BOX(body), cols);
    gtk_box_append(GTK_BOX(body), note_label(
        "FCC is learned by the gauge; it is not set by Design capacity. "
        "A CEDV profile selection is sent to the chip and cannot be read "
        "back, so it is reported as sent, never as active."));
    return card;
}

/* D1 — Battery profile: the only writable capacity settings. */
static GtkWidget *build_profile_card(StudioBattery *b)
{
    GtkWidget *body;
    GtkWidget *card = card_begin("Battery profile · BQ27220", &body);
    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(grid), 10);
    gtk_grid_set_row_spacing(GTK_GRID(grid), 8);

    b->gauge_cap = spin_new(100, 32767, 50, 2300);
    b->gauge_volt = spin_new(2500, 4400, 50, 3600);
    const char *chems[] = { "li-ion", "li-po", "lifepo4", "lto", "other",
                            NULL };
    b->gauge_chem = gtk_drop_down_new_from_strings(chems);
    const char *profiles[] = { "0 · unchanged", "1", "2", "3", "4", "5",
                               "6", NULL };
    b->gauge_profile = gtk_drop_down_new_from_strings(profiles);

    add_form_row(GTK_GRID(grid), 0, "Design capacity", b->gauge_cap, "mAh");
    add_form_row(GTK_GRID(grid), 1, "Design voltage", b->gauge_volt, "mV");
    add_form_row(GTK_GRID(grid), 2, "Chemistry", b->gauge_chem,
                 "metadata only");
    add_form_row(GTK_GRID(grid), 3, "CEDV profile", b->gauge_profile,
                 "0 = leave chip unchanged");
    gtk_box_append(GTK_BOX(body), grid);
    gtk_box_append(GTK_BOX(body), note_label(
        "Writes the gauge's data memory: unseal, CONFIG UPDATE, write, "
        "read back, seal. FCC and Remaining charge are not written."));

    GtkWidget *apply = button_new("Write to gauge", "suggested-action");
    gtk_widget_set_halign(apply, GTK_ALIGN_END);
    g_signal_connect(apply, "clicked", G_CALLBACK(gauge_apply_clicked), b);
    register_action(b, apply);
    gtk_box_append(GTK_BOX(body), apply);
    return card;
}

static GtkWidget *build_charger_card(StudioBattery *b)
{
    GtkWidget *body;
    GtkWidget *card = card_begin("Charger management · BQ25895", &body);
    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(grid), 10);
    gtk_grid_set_row_spacing(GTK_GRID(grid), 8);

    b->chg_enable = gtk_switch_new();
    gtk_widget_set_halign(b->chg_enable, GTK_ALIGN_START);
    b->chg_current = spin_new(0, 5056, 64, 1472);
    b->chg_voltage = spin_new(3840, 4608, 16, 4192);
    b->chg_term = spin_new(64, 1024, 64, 64);
    b->chg_prechg = spin_new(64, 1024, 64, 320);
    b->chg_iinlim = spin_new(100, 3250, 50, 1500);

    add_form_row(GTK_GRID(grid), 0, "Charging", b->chg_enable, "CHG_CONFIG");
    add_form_row(GTK_GRID(grid), 1, "Charge current", b->chg_current,
                 "64 mA steps");
    add_form_row(GTK_GRID(grid), 2, "Charge voltage", b->chg_voltage,
                 "16 mV steps");
    add_form_row(GTK_GRID(grid), 3, "Termination current", b->chg_term,
                 "ITERM");
    add_form_row(GTK_GRID(grid), 4, "Precharge current", b->chg_prechg,
                 "IPRECHG");
    add_form_row(GTK_GRID(grid), 5, "Input current limit", b->chg_iinlim,
                 "IINLIM");
    gtk_box_append(GTK_BOX(body), grid);

    b->chg_readback = value_label("Hardware readback: —", "bat-note");
    gtk_label_set_wrap(GTK_LABEL(b->chg_readback), TRUE);
    gtk_box_append(GTK_BOX(body), b->chg_readback);

    GtkWidget *apply = button_new("Apply charger settings",
                                  "suggested-action");
    gtk_widget_set_halign(apply, GTK_ALIGN_END);
    g_signal_connect(apply, "clicked", G_CALLBACK(charger_apply_clicked), b);
    register_action(b, apply);
    gtk_box_append(GTK_BOX(body), apply);
    return card;
}

static GtkWidget *build_calibration_card(StudioBattery *b)
{
    GtkWidget *body;
    GtkWidget *card = card_begin("Calibration", &body);
    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(grid), 14);
    gtk_grid_set_row_spacing(GTK_GRID(grid), 4);
    add_kv_row(GTK_GRID(grid), 0, "CC offset", &b->cal_cc);
    add_kv_row(GTK_GRID(grid), 1, "Board offset", &b->cal_board);
    add_kv_row(GTK_GRID(grid), 2, "CC gain", &b->cal_gain);
    add_kv_row(GTK_GRID(grid), 3, "CC delta", &b->cal_delta);
    add_kv_row(GTK_GRID(grid), 4, "Pack voltage offset", &b->cal_voff);
    gtk_box_append(GTK_BOX(body), grid);

    GtkWidget *row = hbox(6);
    GtkWidget *read = button_new("Read values", NULL);
    GtkWidget *off = button_new("Offsets", NULL);
    GtkWidget *cur = button_new("Current…", NULL);
    GtkWidget *volt = button_new("Voltage…", NULL);
    g_signal_connect(read, "clicked", G_CALLBACK(cal_read_clicked), b);
    g_signal_connect(off, "clicked", G_CALLBACK(offsets_clicked), b);
    g_signal_connect(cur, "clicked", G_CALLBACK(current_prompt_clicked), b);
    g_signal_connect(volt, "clicked", G_CALLBACK(voltage_prompt_clicked), b);
    register_action(b, read);
    register_action(b, off);
    register_action(b, cur);
    register_action(b, volt);
    gtk_box_append(GTK_BOX(row), read);
    gtk_box_append(GTK_BOX(row), off);
    gtk_box_append(GTK_BOX(row), cur);
    gtk_box_append(GTK_BOX(row), volt);
    gtk_box_append(GTK_BOX(body), row);

    b->cal_result = note_label(
        "Calibration values are read inside CONFIG UPDATE and verified after "
        "writing.");
    gtk_box_append(GTK_BOX(body), b->cal_result);
    return card;
}

static GtkWidget *build_learning_card(StudioBattery *b)
{
    GtkWidget *body;
    GtkWidget *card = card_begin("Capacity learning", &body);
    b->learn_phase_w = value_label("idle", "bat-mid");
    gtk_box_append(GTK_BOX(body), b->learn_phase_w);

    b->learn_session = value_label("No session", "bat-note");
    gtk_label_set_wrap(GTK_LABEL(b->learn_session), TRUE);
    gtk_box_append(GTK_BOX(body), b->learn_session);

    b->learn_samples = value_label("—", "bat-note");
    gtk_label_set_wrap(GTK_LABEL(b->learn_samples), TRUE);
    gtk_box_append(GTK_BOX(body), b->learn_samples);

    b->learn_detail = value_label("No learning session recorded", "bat-note");
    gtk_label_set_wrap(GTK_LABEL(b->learn_detail), TRUE);
    gtk_box_append(GTK_BOX(body), b->learn_detail);

    gtk_box_append(GTK_BOX(body), note_label(
        "Records a real charge/discharge cycle. It writes only the session "
        "log; it never changes FCC, Remaining charge or the gauge "
        "configuration. Finish ends the record only — it does not power off "
        "the device."));

    GtkWidget *row = hbox(6);
    GtkWidget *start = button_new("Start session", NULL);
    GtkWidget *abort = button_new("Abort", NULL);
    GtkWidget *finish = button_new("Finish session", NULL);
    g_signal_connect(start, "clicked", G_CALLBACK(learning_start_clicked), b);
    g_signal_connect(abort, "clicked", G_CALLBACK(learning_abort_clicked), b);
    g_signal_connect(finish, "clicked", G_CALLBACK(learning_finish_clicked),
                     b);
    register_action(b, start);
    register_action(b, abort);
    register_action(b, finish);
    gtk_box_append(GTK_BOX(row), start);
    gtk_box_append(GTK_BOX(row), abort);
    gtk_box_append(GTK_BOX(row), finish);
    gtk_box_append(GTK_BOX(body), row);
    return card;
}

static GtkWidget *build_shutdown_card(StudioBattery *b)
{
    GtkWidget *body;
    GtkWidget *card = card_begin("Shutdown & BATFET", &body);

    GtkWidget *row = hbox(8);
    gtk_box_append(GTK_BOX(row), value_label("Enter ship mode on poweroff",
                                             "bat-key"));
    GtkWidget *sp = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_hexpand(sp, TRUE);
    gtk_box_append(GTK_BOX(row), sp);
    b->ship_switch = gtk_switch_new();
    gtk_widget_set_valign(b->ship_switch, GTK_ALIGN_CENTER);
    g_signal_connect(b->ship_switch, "notify::active",
                     G_CALLBACK(ship_switch_changed), b);
    gtk_box_append(GTK_BOX(row), b->ship_switch);
    gtk_box_append(GTK_BOX(body), row);
    gtk_box_append(GTK_BOX(body), note_label(
        "Applies to poweroff, halt and the power button. A reboot never "
        "enters ship mode. The systemd hook runs this helper directly, so it "
        "also works with echodashd stopped."));

    b->ship_batfet = value_label("BATFET status: —", "bat-val");
    gtk_box_append(GTK_BOX(body), b->ship_batfet);
    b->ship_last = value_label("Last action: —", "bat-val");
    gtk_label_set_wrap(GTK_LABEL(b->ship_last), TRUE);
    gtk_box_append(GTK_BOX(body), b->ship_last);
    b->ship_detail = value_label("No recorded action", "bat-note");
    gtk_label_set_wrap(GTK_LABEL(b->ship_detail), TRUE);
    gtk_box_append(GTK_BOX(body), b->ship_detail);

    GtkWidget *ship = button_new("Enter ship mode now…",
                                 "destructive-action");
    gtk_widget_set_halign(ship, GTK_ALIGN_END);
    g_signal_connect(ship, "clicked", G_CALLBACK(ship_now_clicked), b);
    register_action(b, ship);
    gtk_box_append(GTK_BOX(body), ship);
    return card;
}

static GtkWidget *build_advanced(StudioBattery *b)
{
    GtkWidget *exp = gtk_expander_new("Advanced information");
    GtkWidget *body = vbox(6);
    gtk_widget_set_margin_start(body, 8);
    gtk_widget_set_margin_top(body, 8);
    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(grid), 16);
    gtk_grid_set_row_spacing(GTK_GRID(grid), 4);
    add_kv_row(GTK_GRID(grid), 0, "Raw current register", &b->adv_current);
    add_kv_row(GTK_GRID(grid), 1, "Voltage / raw voltage", &b->adv_voltage);
    add_kv_row(GTK_GRID(grid), 2, "Gauge security state", &b->adv_security);
    add_kv_row(GTK_GRID(grid), 3, "Battery ID strap", &b->adv_battid);
    add_kv_row(GTK_GRID(grid), 4, "Charger registers", &b->adv_regs);
    add_kv_row(GTK_GRID(grid), 5, "State of charge", &b->adv_soc);
    add_kv_row(GTK_GRID(grid), 6, "Configuration updated", &b->adv_updated);
    /* Long register dumps wrap instead of overflowing the card. */
    GtkWidget *adv_values[] = { b->adv_current, b->adv_voltage,
                                b->adv_security, b->adv_battid, b->adv_regs,
                                b->adv_soc, b->adv_updated };
    for (guint i = 0; i < G_N_ELEMENTS(adv_values); i++) {
        gtk_label_set_wrap(GTK_LABEL(adv_values[i]), TRUE);
        gtk_label_set_wrap_mode(GTK_LABEL(adv_values[i]),
                                PANGO_WRAP_WORD_CHAR);
        gtk_label_set_justify(GTK_LABEL(adv_values[i]), GTK_JUSTIFY_RIGHT);
        gtk_label_set_xalign(GTK_LABEL(adv_values[i]), 1.0f);
    }
    gtk_box_append(GTK_BOX(body), grid);

    b->adv_path = value_label("", "bat-mono");
    gtk_label_set_text(GTK_LABEL(b->adv_path),
                       "/etc/echo-nano/battery.conf · helper: "
                       "/usr/lib/echo-nano/echobattery-helper");
    gtk_label_set_wrap(GTK_LABEL(b->adv_path), TRUE);
    gtk_label_set_wrap_mode(GTK_LABEL(b->adv_path), PANGO_WRAP_WORD_CHAR);
    gtk_box_append(GTK_BOX(body), b->adv_path);

    GtkWidget *reset = button_new("Restore defaults…", NULL);
    gtk_widget_set_halign(reset, GTK_ALIGN_END);
    g_signal_connect(reset, "clicked", G_CALLBACK(defaults_clicked), b);
    register_action(b, reset);
    gtk_box_append(GTK_BOX(body), reset);

    gtk_expander_set_child(GTK_EXPANDER(exp), body);
    /* Screenshot/acceptance hook only; the page never expands it by itself. */
    if (g_getenv("ECHO_STUDIO_BATTERY_ADVANCED"))
        gtk_expander_set_expanded(GTK_EXPANDER(exp), TRUE);
    return exp;
}

static GtkWidget *build_header(StudioBattery *b)
{
    GtkWidget *row = hbox(14);
    GtkWidget *titles = vbox(2);
    GtkWidget *t = title_label("Battery", "bat-title");
    gtk_box_append(GTK_BOX(titles), t);
    GtkWidget *sub = value_label(
        "BQ27220 gauge · BQ25895 charger · configuration applied through the "
        "battery helper", "bat-sub");
    /* Ellipsised so a narrow window shortens the caption instead of pushing
     * the Refresh button off the right edge. */
    gtk_label_set_ellipsize(GTK_LABEL(sub), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars(GTK_LABEL(sub), 48);
    gtk_widget_set_hexpand(sub, TRUE);
    gtk_box_append(GTK_BOX(titles), sub);
    gtk_box_append(GTK_BOX(row), titles);

    GtkWidget *sp = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_hexpand(sp, TRUE);
    gtk_box_append(GTK_BOX(row), sp);

    GtkWidget *live = vbox(2);
    gtk_widget_set_valign(live, GTK_ALIGN_CENTER);
    b->status_label = value_label("Connecting…", "bat-val");
    gtk_widget_set_halign(b->status_label, GTK_ALIGN_END);
    b->updated_label = value_label("—", "bat-note");
    gtk_widget_set_halign(b->updated_label, GTK_ALIGN_END);
    gtk_box_append(GTK_BOX(live), b->status_label);
    gtk_box_append(GTK_BOX(live), b->updated_label);
    gtk_box_append(GTK_BOX(row), live);

    GtkWidget *refresh = button_new("Refresh", NULL);
    gtk_widget_set_valign(refresh, GTK_ALIGN_CENTER);
    g_signal_connect_swapped(refresh, "clicked",
                             G_CALLBACK(studio_battery_refresh), b);
    gtk_box_append(GTK_BOX(row), refresh);
    return row;
}

/* ---------------------------------------------------------------- css */

/* Battery page: one continuous warm sheet with quiet cards.  Figures are set
 * in the mono face so they hold their width while the page refreshes. */
static const char *css_dark =
    ".battery-page { background:#0f0e0c; }"
    ".battery-page .bat-sheet { background:#171512; border:1px solid #26221d;"
    "  border-radius:20px; }"
    ".battery-page .bat-title { font-size:28px; font-weight:600;"
    "  color:#f1eae0; }"
    ".battery-page .bat-sub { color:#948b7f; font-size:14px; }"
    ".battery-page .bat-card { background:#1b1814; border:1px solid #2b2620;"
    "  border-radius:16px; padding:18px; }"
    ".battery-page .bat-card-title { font-size:14px; font-weight:600;"
    "  color:#b3a99b; }"
    ".battery-page .bat-big { font-family:'DejaVu Sans Mono'; font-size:52px;"
    "  font-weight:600; color:#f1eae0; }"
    ".battery-page .bat-unit { font-size:18px; font-weight:500;"
    "  color:#948b7f; }"
    ".battery-page .bat-mid { font-size:24px; font-weight:600;"
    "  color:#e5ddd1; }"
    ".battery-page .bat-key { color:#948b7f; font-size:14px; }"
    ".battery-page .bat-val { color:#e9e2d7; font-size:15px;"
    "  font-weight:500; }"
    ".battery-page .bat-ok { color:#7cc48e; }"
    ".battery-page .bat-warn { color:#e0a45a; }"
    ".battery-page .bat-err { color:#e58375; }"
    ".battery-page .bat-note { color:#7d7468; font-size:14px; }"
    ".battery-page .bat-mono { font-family:'DejaVu Sans Mono'; font-size:13px;"
    "  color:#9a9083; }"
    ".battery-page entry, .battery-page spinbutton, .battery-page dropdown"
    "  { background-color:#12100e; color:#e9e2d7; }"
    ".battery-page checkbutton { color:#d7cec1; }"
    /* One control metric for the whole page: entries, spin buttons, drop
     * downs and buttons share height and padding so nothing looks stretched
     * or mismatched. */
    ".battery-page button { padding:6px 14px; }"
    ".battery-page spinbutton, .battery-page entry, .battery-page dropdown"
    "  { min-height:30px; padding:2px 8px; }"
    ".battery-page dropdown > button { padding:2px 8px; }";

static const char *css_light =
    ".battery-page { background:#f2eee7; }"
    ".battery-page .bat-sheet { background:#fbf8f2; border:1px solid #ddd5c8;"
    "  border-radius:20px; }"
    ".battery-page .bat-title { font-size:28px; font-weight:600;"
    "  color:#1d1914; }"
    ".battery-page .bat-sub { color:#6e6458; font-size:14px; }"
    ".battery-page .bat-card { background:#fffdf8; border:1px solid #e2dbcf;"
    "  border-radius:16px; padding:18px; }"
    ".battery-page .bat-card-title { font-size:14px; font-weight:600;"
    "  color:#6e6458; }"
    ".battery-page .bat-big { font-family:'DejaVu Sans Mono'; font-size:52px;"
    "  font-weight:600; color:#1d1914; }"
    ".battery-page .bat-unit { font-size:18px; font-weight:500;"
    "  color:#6e6458; }"
    ".battery-page .bat-mid { font-size:24px; font-weight:600;"
    "  color:#332d25; }"
    ".battery-page .bat-key { color:#6e6458; font-size:14px; }"
    ".battery-page .bat-val { color:#241f19; font-size:15px;"
    "  font-weight:500; }"
    ".battery-page .bat-ok { color:#2f7d4a; }"
    ".battery-page .bat-warn { color:#a05f0c; }"
    ".battery-page .bat-err { color:#b03a2e; }"
    ".battery-page .bat-note { color:#857b6e; font-size:14px; }"
    ".battery-page .bat-mono { font-family:'DejaVu Sans Mono'; font-size:13px;"
    "  color:#6e6458; }"
    ".battery-page entry, .battery-page spinbutton, .battery-page dropdown"
    "  { background-color:#fffdf8; color:#241f19; }"
    ".battery-page checkbutton { color:#241f19; }"
    ".battery-page button { padding:6px 14px; }"
    ".battery-page spinbutton, .battery-page entry, .battery-page dropdown"
    "  { min-height:30px; padding:2px 8px; }"
    ".battery-page dropdown > button { padding:2px 8px; }";

static GtkCssProvider *battery_css;

void studio_battery_set_dark(StudioBattery *b, int dark)
{
    if (!b)
        return;
    b->dark = dark ? 1 : 0;
    if (!battery_css) {
        battery_css = gtk_css_provider_new();
        gtk_style_context_add_provider_for_display(
            gdk_display_get_default(), GTK_STYLE_PROVIDER(battery_css),
            GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    }
    gtk_css_provider_load_from_data(battery_css,
                                    b->dark ? css_dark : css_light, -1);
    if (b->page)
        gtk_widget_add_css_class(b->page, "battery-page");
    gtk_widget_queue_draw(b->draw_battery);
    gtk_widget_queue_draw(b->draw_flow);
}

/* -------------------------------------------------------------- timers */

/* The charger IRQ updates the `online` attribute immediately; watching this
 * one small file lets a plug/unplug appear on the page in well under a
 * second instead of waiting for the 2 s snapshot.  The full snapshot only
 * runs when the value actually changes. */
static gboolean online_watch_cb(gpointer data)
{
    StudioBattery *b = data;
    char *text = NULL;
    int on = -1;

    if (g_file_get_contents("/sys/class/power_supply/bq25890-charger-0/online",
                            &text, NULL, NULL)) {
        on = text[0] == '1';
        g_free(text);
    }
    if (on >= 0) {
        if (b->online_seen >= 0 && on != b->online_seen)
            studio_battery_refresh(b);
        b->online_seen = on;
    }
    return G_SOURCE_CONTINUE;
}

static gboolean poll_cb(gpointer data)
{
    StudioBattery *b = data;
    studio_battery_refresh(b);
    return G_SOURCE_CONTINUE;
}

static void page_mapped(GtkWidget *w, gpointer data)
{
    (void)w;
    StudioBattery *b = data;
    if (!b->timer)
        b->timer = g_timeout_add_seconds(2, poll_cb, b);
    if (!b->online_timer)
        b->online_timer = g_timeout_add(250, online_watch_cb, b);
    b->online_seen = -1;
    studio_battery_refresh(b);
}

static void page_unmapped(GtkWidget *w, gpointer data)
{
    (void)w;
    StudioBattery *b = data;
    if (b->timer) {
        g_source_remove(b->timer);
        b->timer = 0;
    }
    if (b->online_timer) {
        g_source_remove(b->online_timer);
        b->online_timer = 0;
    }
}

StudioBattery *studio_battery_new(void)
{
    StudioBattery *b = g_new0(StudioBattery, 1);
    b->actions = g_ptr_array_new();
    b->soh = -1;
    b->tte_min = -1;
    b->ttf_min = -1;
    b->online_seen = -1;

    b->page = gtk_scrolled_window_new();
    gtk_widget_add_css_class(b->page, "battery-page");
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(b->page),
                                   GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);

    /* The page is one rounded sheet inset from the window edge, like a panel
     * lifted off a warm desk; the cards inside it stay quiet. */
    GtkWidget *sheet = vbox(0);
    gtk_widget_add_css_class(sheet, "bat-sheet");
    gtk_widget_set_margin_start(sheet, 16);
    gtk_widget_set_margin_end(sheet, 16);
    gtk_widget_set_margin_top(sheet, 16);
    gtk_widget_set_margin_bottom(sheet, 16);

    b->content = vbox(16);
    gtk_widget_set_margin_start(b->content, 24);
    gtk_widget_set_margin_end(b->content, 24);
    gtk_widget_set_margin_top(b->content, 24);
    gtk_widget_set_margin_bottom(b->content, 24);
    gtk_box_append(GTK_BOX(sheet), b->content);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(b->page), sheet);

    gtk_box_append(GTK_BOX(b->content), build_header(b));

    GtkWidget *command_row = hbox(8);
    b->command_label = value_label("Ready", "bat-warn");
    gtk_box_append(GTK_BOX(command_row), b->command_label);
    gtk_box_append(GTK_BOX(b->content), command_row);

    GtkWidget *top = hbox(14);
    gtk_box_append(GTK_BOX(top), build_overview(b));
    gtk_box_append(GTK_BOX(top), build_power_flow(b));
    gtk_box_append(GTK_BOX(b->content), top);

    gtk_box_append(GTK_BOX(b->content), build_gauge_status(b));

    GtkWidget *config_title = title_label("Configuration", "bat-card-title");
    gtk_widget_set_margin_top(config_title, 6);
    gtk_box_append(GTK_BOX(b->content), config_title);

    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(grid), 14);
    gtk_grid_set_row_spacing(GTK_GRID(grid), 14);
    gtk_grid_set_column_homogeneous(GTK_GRID(grid), TRUE);
    gtk_grid_attach(GTK_GRID(grid), build_profile_card(b), 0, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), build_charger_card(b), 1, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), build_calibration_card(b), 0, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), build_learning_card(b), 1, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), build_shutdown_card(b), 0, 2, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), build_advanced(b), 1, 2, 1, 1);
    gtk_box_append(GTK_BOX(b->content), grid);

    g_signal_connect(b->page, "map", G_CALLBACK(page_mapped), b);
    g_signal_connect(b->page, "unmap", G_CALLBACK(page_unmapped), b);

    studio_battery_set_dark(b, 0);

    /* First snapshot; the helper may not be installed yet, in which case the
     * page says so instead of showing invented values. */
    studio_battery_refresh(b);
    return b;
}

GtkWidget *studio_battery_widget(StudioBattery *b)
{
    return b ? b->page : NULL;
}
