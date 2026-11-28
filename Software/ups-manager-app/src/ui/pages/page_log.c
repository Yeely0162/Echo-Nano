/* Log / Debug page: the service's real journal window and error counters.
 *
 * The daemon reads the systemd journal itself (it is in the
 * systemd-journal group).  No line on this page is sample text; when the
 * journal cannot be read the page reports that fact instead.
 */
#include <stdio.h>
#include <string.h>

#include "ui/components/ui_components.h"
#include "ui/core/ui_page.h"
#include "ui/core/ui_theme.h"
#include "ui/core/ui_tokens.h"
#include "ui/fonts/ui_fonts.h"

typedef struct {
    lv_obj_t *screen;
    lv_obj_t *source, *errors, *imu_fail, *te_miss, *uptime;
    lv_obj_t *lines[ECHO_LOG_LINES];
    lv_obj_t *note;
    char uptime_text[24];
} LogPage;

static LogPage s_page;

static void build(lv_obj_t *scr)
{
    const EchoUiTheme *t = ui_theme();
    lv_obj_clean(scr);
    lv_obj_set_style_bg_color(scr, lv_color_hex(t->bg), 0);

    ui_label_create(scr, 6, 3, 90, "LOG", t->text, UI_FONT_TITLE,
                    LV_TEXT_ALIGN_LEFT);
    ui_label_create(scr, 76, 6, 60, "DEBUG", t->text_muted, UI_FONT_LABEL,
                    LV_TEXT_ALIGN_RIGHT);
    s_page.source = ui_label_create(scr, 6, 25, 130, "Reading journal…",
                                    t->text_muted, UI_FONT_LABEL,
                                    LV_TEXT_ALIGN_LEFT);


    s_page.errors = ui_kv_create(scr, 6, 46, 130, 60, "Errors");
    s_page.imu_fail = ui_kv_create(scr, 6, 66, 130, 60, "IMU fail");
    s_page.te_miss = ui_kv_create(scr, 6, 86, 130, 60, "TE miss");
    s_page.uptime = ui_kv_create(scr, 6, 106, 130, 60, "Uptime");

    ui_divider_create(scr, 6, 128, 130);
    ui_label_create(scr, 6, 134, 130, "RECENT", t->text_muted, UI_FONT_LABEL,
                    LV_TEXT_ALIGN_LEFT);

    for (int i = 0; i < ECHO_LOG_LINES; i++) {
        s_page.lines[i] = ui_label_create(scr, 6, 150 + i * 26, 130, "",
                                          t->text_secondary, UI_FONT_LABEL,
                                          LV_TEXT_ALIGN_LEFT);
        /* CLIP: one journal line per row. */
    }

    ui_divider_create(scr, 6, 390, 130);
    s_page.note = ui_label_create(scr, 6, 398, 130,
                                  "Source: journald", t->text_muted,
                                  UI_FONT_LABEL, LV_TEXT_ALIGN_LEFT);

    lv_obj_invalidate(scr);
}

static lv_obj_t *log_create(void)
{
    s_page.screen = ui_screen_create();
    build(s_page.screen);
    return s_page.screen;
}

static void log_theme_changed(void)
{
    if (s_page.screen)
        build(s_page.screen);
}

static void format_uptime(uint64_t sec, char *buf, size_t n)
{
    unsigned long long d = sec / 86400, h = (sec % 86400) / 3600,
                        m = (sec % 3600) / 60;
    if (d)
        snprintf(buf, n, "%llud %02lluh", d, h);
    else if (h)
        snprintf(buf, n, "%lluh %02llum", h, m);
    else
        snprintf(buf, n, "%llum", m);
}

static void log_update_info(const EchoUiInfo *info)
{
    if (!info)
        return;
    format_uptime(info->uptime_s, s_page.uptime_text,
                  sizeof(s_page.uptime_text));
    if (s_page.uptime)
        ui_label_set(s_page.uptime, s_page.uptime_text);
}

static void log_update(const DashboardSnapshot *s)
{
    if (!s_page.screen || !s)
        return;
    static uint32_t last_ms;
    uint32_t now = lv_tick_get();
    if (last_ms && now - last_ms < 500)
        return;
    last_ms = now;

    const EchoUiTheme *t = ui_theme();
    const EchoLogInfo *l = &s->log_info;

    if (l->valid) {
        char src[40];
        snprintf(src, sizeof(src), "journald - %d line%s", l->window,
                 l->window == 1 ? "" : "s");
        ui_label_set(s_page.source, src);
        ui_label_set_color(s_page.source, t->ok);
        char buf[24];
        snprintf(buf, sizeof(buf), "%d", l->errors);
        ui_label_set(s_page.errors, buf);
        ui_label_set_color(s_page.errors, l->errors ? t->danger : t->ok);
    } else {
        ui_label_set(s_page.source, "NO JOURNAL ACCESS");
        ui_label_set_color(s_page.source, t->error);
        ui_label_set(s_page.errors, "--");
        ui_label_set_color(s_page.errors, t->text_muted);
    }

    char buf[24];
    snprintf(buf, sizeof(buf), "%llu", (unsigned long long)s->imu_reads_failed);
    ui_label_set(s_page.imu_fail, buf);
    ui_label_set_color(s_page.imu_fail,
                       s->imu_reads_failed ? t->warn : t->ok);

    if (l->te_valid) {
        snprintf(buf, sizeof(buf), "%llu", (unsigned long long)l->te_misses);
        ui_label_set(s_page.te_miss, buf);
        ui_label_set_color(s_page.te_miss, l->te_misses ? t->error : t->ok);
    } else {
        ui_label_set(s_page.te_miss, "--");
        ui_label_set_color(s_page.te_miss, t->text_muted);
    }

    ui_label_set(s_page.uptime,
                 s_page.uptime_text[0] ? s_page.uptime_text : "--");

    for (int i = 0; i < ECHO_LOG_LINES; i++) {
        if (l->valid && i < l->lines)
            ui_label_set(s_page.lines[i], l->line[i]);
        else
            ui_label_set(s_page.lines[i], "");
    }
    if (!l->valid && l->note[0]) {
        ui_label_set(s_page.lines[0], l->note);
        ui_label_set_color(s_page.lines[0], t->error);
    }

    ui_label_set(s_page.note, l->note[0] ? l->note : "Source: journald");
    ui_label_set_color(s_page.note, l->valid ? t->text_muted : t->warn);
}

static const UiPage s_log_page = {
    .id = "log",
    .create = log_create,
    .update = log_update,
    .update_info = log_update_info,
    .theme_changed = log_theme_changed,
};

__attribute__((constructor)) static void log_page_register(void)
{
    ui_page_register(&s_log_page);
}
