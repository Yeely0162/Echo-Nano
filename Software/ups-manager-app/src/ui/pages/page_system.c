/* System Info app: device identity, resources and power. */
#include <stdio.h>
#include <string.h>

#include "ui/core/ui_page.h"
#include "ui/core/ui_theme.h"
#include "ui/core/ui_tokens.h"
#include "ui/components/ui_components.h"
#include "ui/fonts/ui_fonts.h"

typedef struct {
    lv_obj_t *screen;
    lv_obj_t *version, *uptime, *renderer, *page;
    lv_obj_t *cpu_value, *ram_value, *mem_text;
    UiBar cpu_bar, ram_bar;
    lv_obj_t *batt_pct, *batt_voltage, *batt_state, *batt_tte;
    UiBar batt_bar;
} SystemPage;

static SystemPage s_page;
static EchoUiInfo s_info;
static DashboardSnapshot s_snap;
static int s_have_info, s_have_snap;
static void system_update(const DashboardSnapshot *s);
static void system_update_info(const EchoUiInfo *info);

static void build(lv_obj_t *scr)
{
    const EchoUiTheme *t = ui_theme();
    lv_obj_clean(scr);
    lv_obj_set_style_bg_color(scr, lv_color_hex(t->bg), 0);

    ui_label_create(scr, 6, 3, 130, "SYSTEM", t->text, UI_FONT_TITLE,
                    LV_TEXT_ALIGN_LEFT);
    ui_divider_create(scr, 0, 23, UI_SCREEN_W);

    ui_label_create(scr, 6, 30, 130, "DEVICE", t->text_muted, UI_FONT_LABEL,
                    LV_TEXT_ALIGN_LEFT);
    s_page.version = ui_kv_create(scr, 6, 46, 130, 64, "Version");
    s_page.uptime = ui_kv_create(scr, 6, 66, 130, 64, "Uptime");
    s_page.renderer = ui_kv_create(scr, 6, 86, 130, 64, "Renderer");
    s_page.page = ui_kv_create(scr, 6, 106, 130, 64, "Page");

    ui_label_create(scr, 6, 132, 130, "RESOURCES", t->text_muted,
                    UI_FONT_LABEL, LV_TEXT_ALIGN_LEFT);
    ui_label_create(scr, 6, 150, 28, "CPU", t->text_secondary, UI_FONT_LABEL,
                    LV_TEXT_ALIGN_LEFT);
    ui_bar_create(&s_page.cpu_bar, scr, 36, 155, 66, 4);
    s_page.cpu_value = ui_label_create(scr, 104, 150, 26, "--", t->text,
                                       UI_FONT_LABEL, LV_TEXT_ALIGN_RIGHT);
    ui_label_create(scr, 6, 170, 28, "RAM", t->text_secondary, UI_FONT_LABEL,
                    LV_TEXT_ALIGN_LEFT);
    ui_bar_create(&s_page.ram_bar, scr, 36, 175, 66, 4);
    s_page.ram_value = ui_label_create(scr, 104, 170, 26, "--", t->text,
                                       UI_FONT_LABEL, LV_TEXT_ALIGN_RIGHT);
    s_page.mem_text = ui_label_create(scr, 6, 188, 128, "--", t->text_muted,
                                      UI_FONT_LABEL, LV_TEXT_ALIGN_LEFT);

    ui_label_create(scr, 6, 212, 130, "POWER", t->text_muted, UI_FONT_LABEL,
                    LV_TEXT_ALIGN_LEFT);
    s_page.batt_pct = ui_label_create(scr, 6, 226, 74, "--%", t->text,
                                      UI_FONT_DISPLAY, LV_TEXT_ALIGN_LEFT);
    s_page.batt_voltage = ui_label_create(scr, 82, 232, 54, "--", t->text,
                                          UI_FONT_LABEL, LV_TEXT_ALIGN_RIGHT);
    s_page.batt_state = ui_label_create(scr, 82, 250, 54, "--", t->text_muted,
                                        UI_FONT_LABEL, LV_TEXT_ALIGN_RIGHT);
    s_page.batt_tte = ui_label_create(scr, 82, 268, 54, "--", t->text_muted,
                                      UI_FONT_LABEL, LV_TEXT_ALIGN_RIGHT);
    ui_bar_create(&s_page.batt_bar, scr, 6, 286, 130, 4);

    ui_divider_create(scr, 6, 316, 130);
    ui_label_create(scr, 6, 324, 130, "Echo Nano 2.0", t->text_muted,
                    UI_FONT_LABEL, LV_TEXT_ALIGN_LEFT);
    ui_label_create(scr, 6, 342, 130, "LVGL 9.3.0 / NV3007", t->text_muted,
                    UI_FONT_LABEL, LV_TEXT_ALIGN_LEFT);

    lv_obj_invalidate(scr);
}

static lv_obj_t *system_create(void)
{
    s_page.screen = ui_screen_create();
    build(s_page.screen);
    return s_page.screen;
}

static void system_theme_changed(void)
{
    if (!s_page.screen)
        return;
    build(s_page.screen);
    if (s_have_snap)
        system_update(&s_snap);
    if (s_have_info)
        system_update_info(&s_info);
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

static void apply_power(const DashboardSnapshot *s)
{
    const EchoUiTheme *t = ui_theme();
    char buf[48];
    if (s->battery_valid) {
        int pct = s->battery.capacity;
        uint32_t color = pct < 15 ? t->error : pct < 30 ? t->warn : t->ok;
        snprintf(buf, sizeof(buf), "%d%%", pct);
        ui_label_set(s_page.batt_pct, buf);
        ui_label_set_color(s_page.batt_pct, color);
        snprintf(buf, sizeof(buf), "%.2fV", s->battery.voltage_uv / 1e6);
        ui_label_set(s_page.batt_voltage, buf);
        ui_label_set(s_page.batt_state,
                     s->battery.supply[0] ? s->battery.supply : s->battery.status);
        if (s->battery.tte_seconds > 0) {
            long long h = s->battery.tte_seconds / 3600;
            long long m = (s->battery.tte_seconds % 3600) / 60;
            snprintf(buf, sizeof(buf), "%lldh%02lldm", h, m);
            ui_label_set(s_page.batt_tte, buf);
        } else {
            ui_label_set(s_page.batt_tte, "--");
        }
        ui_bar_set(&s_page.batt_bar, pct, color);
    } else {
        ui_label_set(s_page.batt_pct, "--%");
        ui_label_set_color(s_page.batt_pct, t->text_muted);
        ui_label_set(s_page.batt_voltage, "--");
        ui_label_set(s_page.batt_state, "NO DATA");
        ui_label_set(s_page.batt_tte, "--");
        ui_bar_set(&s_page.batt_bar, 0, t->disabled);
    }
}

static void system_update(const DashboardSnapshot *s)
{
    if (!s_page.screen || !s)
        return;
    s_snap = *s;
    s_have_snap = 1;
    static uint32_t last_ms;
    uint32_t now = lv_tick_get();
    if (last_ms && now - last_ms < 400)
        return;
    last_ms = now;
    const EchoUiTheme *t = ui_theme();
    char buf[48];

    if (s->cpu_valid) {
        snprintf(buf, sizeof(buf), "%d%%", (int)(s->cpu_percent + 0.5));
        ui_label_set(s_page.cpu_value, buf);
        ui_label_set_color(s_page.cpu_value, t->text);
        ui_bar_set(&s_page.cpu_bar, (int)(s->cpu_percent + 0.5),
                   s->cpu_percent > 80 ? t->warn : t->accent);
    } else {
        ui_label_set(s_page.cpu_value, "--");
        ui_bar_set(&s_page.cpu_bar, 0, t->disabled);
    }
    if (s->ram_valid) {
        snprintf(buf, sizeof(buf), "%d%%", s->ram_percent);
        ui_label_set(s_page.ram_value, buf);
        ui_label_set_color(s_page.ram_value, t->text);
        ui_bar_set(&s_page.ram_bar, s->ram_percent,
                   s->ram_percent > 85 ? t->warn : t->accent);
        snprintf(buf, sizeof(buf), "%s / %s", s->ram_used, s->ram_total);
        ui_label_set(s_page.mem_text, buf);
    } else {
        ui_label_set(s_page.ram_value, "--");
        ui_label_set(s_page.mem_text, "NO DATA");
        ui_bar_set(&s_page.ram_bar, 0, t->disabled);
    }
    apply_power(s);
}

static void system_update_info(const EchoUiInfo *info)
{
    if (!info)
        return;
    s_info = *info;
    s_have_info = 1;
    if (!s_page.screen)
        return;
    static uint32_t last_ms;
    uint32_t now = lv_tick_get();
    if (last_ms && now - last_ms < 1000)
        return;
    last_ms = now;
    const EchoUiTheme *t = ui_theme();
    char buf[48];
    ui_label_set(s_page.version, info->version[0] ? info->version : "--");
    ui_label_set(s_page.uptime, cap_uptime(info->uptime_s, buf, sizeof(buf)));
    ui_label_set(s_page.renderer, info->renderer[0] ? info->renderer : "LVGL");
    ui_label_set_color(s_page.renderer, t->ok);
    ui_label_set(s_page.page, !strcmp(info->page, "system") ? "System" : (info->page[0] ? info->page : "--"));
    if (s_have_snap)
        apply_power(&s_snap);
}

static const UiPage s_system_page = {
    .id = "system",
    .create = system_create,
    .update = system_update,
    .update_info = system_update_info,
    .theme_changed = system_theme_changed,
};

__attribute__((constructor)) static void system_page_register(void)
{
    ui_page_register(&s_system_page);
}
