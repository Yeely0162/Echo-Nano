/* Settings: read-only local information grouped by function.
 *
 * Sections follow the Echo Nano 2.0 settings model: GENERAL, DISPLAY,
 * LOCATION, WEATHER, SYSTEM and ABOUT.  Everything describes this device;
 * there are deliberately no remote host, user, port or SSH fields.  There is
 * no confirmed panel input yet, so rows show current values and reserve
 * their structure for a future input handler.  Changes are made from
 * Echo Nano Studio on the device.
 */
#include <stdio.h>
#include <string.h>

#include "ui/core/ui_page.h"
#include "ui/core/ui_theme.h"
#include "ui/core/ui_tokens.h"
#include "ui/components/ui_components.h"
#include "ui/fonts/ui_fonts.h"

typedef struct {
    lv_obj_t *screen;
    lv_obj_t *theme, *page;
    lv_obj_t *rotation, *renderer;
    lv_obj_t *timefmt, *datefmt;
    lv_obj_t *refresh, *units;
    lv_obj_t *place, *source;
    lv_obj_t *weather_state, *weather_updated;
    lv_obj_t *version, *uptime;
} SettingsPage;

static SettingsPage s_page;
static EchoUiInfo s_info;
static int s_have_info;
static void settings_update_info(const EchoUiInfo *info);

static lv_obj_t *settings_row(lv_obj_t *scr, int y, const char *label)
{
    lv_obj_t *v = ui_kv_create(scr, 6, y, 130, 72, label);
    lv_label_set_long_mode(v, LV_LABEL_LONG_MODE_DOTS);
    return v;
}

static void build(lv_obj_t *scr)
{
    const EchoUiTheme *t = ui_theme();
    lv_obj_clean(scr);
    lv_obj_set_style_bg_color(scr, lv_color_hex(t->bg), 0);

    ui_label_create(scr, 6, 3, 130, "SETTINGS", t->text, UI_FONT_TITLE,
                    LV_TEXT_ALIGN_LEFT);
    ui_divider_create(scr, 0, 23, UI_SCREEN_W);

    int y = 28;
    const char *heads[7] = { "GENERAL", "DISPLAY", "TIME", "LOCAL",
                             "LOCATION", "WEATHER", "SYSTEM" };
    lv_obj_t **vals[14] = {
        &s_page.theme, &s_page.page,
        &s_page.rotation, &s_page.renderer,
        &s_page.timefmt, &s_page.datefmt,
        &s_page.refresh, &s_page.units,
        &s_page.place, &s_page.source,
        &s_page.weather_state, &s_page.weather_updated,
        &s_page.version, &s_page.uptime,
    };
    const char *labels[14] = {
        "Theme", "Default",
        "Rotation", "Renderer",
        "Time", "Date",
        "Refresh", "Units",
        "Place", "Source",
        "Weather", "Updated",
        "Version", "Uptime",
    };
    for (int g = 0; g < 7; g++) {
        ui_label_create(scr, 6, y, 130, heads[g], t->text_muted,
                        UI_FONT_LABEL, LV_TEXT_ALIGN_LEFT);
        y += 13;
        for (int r = 0; r < 2; r++) {
            int i = g * 2 + r;
            *vals[i] = settings_row(scr, y, labels[i]);
            y += 17;
        }
        y += 4;
    }

    ui_label_create(scr, 6, y + 1, 130, "Edit in Studio",
                    t->text_muted, UI_FONT_LABEL, LV_TEXT_ALIGN_LEFT);
    lv_obj_invalidate(scr);
}

static lv_obj_t *settings_create(void)
{
    s_page.screen = ui_screen_create();
    build(s_page.screen);
    return s_page.screen;
}

static void settings_theme_changed(void)
{
    if (!s_page.screen)
        return;
    build(s_page.screen);
    if (s_have_info)
        settings_update_info(&s_info);
}

static const char *cap_page(const char *page)
{
    if (!strcmp(page, "dashboard")) return "Dashboard";
    if (!strcmp(page, "apps")) return "Apps";
    if (!strcmp(page, "settings")) return "Settings";
    if (!strcmp(page, "imu")) return "IMU Monitor";
    if (!strcmp(page, "system")) return "System Info";
    if (!strcmp(page, "network")) return "Network";
    if (!strcmp(page, "weather")) return "Weather";
    if (!strcmp(page, "clock")) return "Clock";
    if (!strcmp(page, "calendar")) return "Calendar";
    if (!strcmp(page, "todo")) return "Todo";
    if (!strcmp(page, "log")) return "Log / Debug";
    if (!strcmp(page, "font")) return "Font Test";
    if (!strcmp(page, "classic")) return "Classic";
    return page && page[0] ? page : "--";
}

static const char *cap_uptime(uint64_t sec, char *buf, size_t n)
{
    unsigned long long h = sec / 3600, m = (sec % 3600) / 60;
    if (h > 0)
        snprintf(buf, n, "%lluh%02llum", h, m);
    else
        snprintf(buf, n, "%llum", m);
    return buf;
}

static void settings_update_info(const EchoUiInfo *info)
{
    if (!info)
        return;
    s_info = *info;
    s_have_info = 1;
    if (!s_page.screen)
        return;
    static uint32_t last_ms;
    uint32_t now = lv_tick_get();
    if (last_ms && now - last_ms < 500)
        return;
    last_ms = now;
    const EchoUiTheme *t = ui_theme();
    char buf[48];

    ui_label_set(s_page.theme, info->dark_mode ? "Dark" : "Light");
    ui_label_set_color(s_page.theme, t->text);
    ui_label_set(s_page.page,
                 info->default_page[0] ? cap_page(info->default_page)
                                       : "Last page");
    snprintf(buf, sizeof(buf), "%d\xC2\xB0", info->rotation);
    ui_label_set(s_page.rotation, buf);
    ui_label_set(s_page.renderer, info->renderer[0] ? info->renderer : "LVGL");
    ui_label_set_color(s_page.renderer, t->ok);

    ui_label_set(s_page.timefmt,
                 !strcmp(info->time_format, "12h") ? "12-hour" : "24-hour");
    ui_label_set(s_page.datefmt,
                 !strcmp(info->date_format, "dmy") ? "D/M/Y"
                 : !strcmp(info->date_format, "mdy") ? "M/D/Y"
                                                     : "Y-M-D");
    if (info->refresh_seconds >= 3600)
        snprintf(buf, sizeof(buf), "%d h", info->refresh_seconds / 3600);
    else
        snprintf(buf, sizeof(buf), "%d min", info->refresh_seconds / 60);
    ui_label_set(s_page.refresh, buf);
    ui_label_set(s_page.units,
                 !strcmp(info->units, "imperial") ? "Imperial" : "Metric");
    ui_label_set_color(s_page.units, t->text);

    ui_label_set(s_page.place,
                 info->weather_place[0] ? info->weather_place : "--");
    ui_label_set(s_page.source,
                 !strcmp(info->weather_mode, "manual") ? "Manual" : "Auto");
    ui_label_set(s_page.weather_state,
                 info->weather_state[0] ? info->weather_state : "--");
    ui_label_set_color(s_page.weather_state,
                       !strcmp(info->weather_state, "LIVE") ? t->ok
                       : !strcmp(info->weather_state, "STALE") ? t->warn
                                                                : t->error);
    ui_label_set(s_page.weather_updated,
                 info->weather_updated[0] ? info->weather_updated : "--");

    ui_label_set(s_page.version, info->version[0] ? info->version : "--");
    ui_label_set(s_page.uptime, cap_uptime(info->uptime_s, buf, sizeof(buf)));
}

static const UiPage s_settings_page = {
    .id = "settings",
    .create = settings_create,
    .update_info = settings_update_info,
    .theme_changed = settings_theme_changed,
};

__attribute__((constructor)) static void settings_page_register(void)
{
    ui_page_register(&s_settings_page);
}
