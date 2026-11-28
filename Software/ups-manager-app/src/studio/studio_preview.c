#define _GNU_SOURCE
#include "studio/studio_preview.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lvgl.h"
#include "lvgl_port.h"
#include "lvgl_ui.h"
#include "panel_geom.h"
#include "ui/core/ui_info.h"
#include "ui/core/ui_runtime.h"
#include "ui/core/ui_theme.h"
#include "ui/components/ui_components.h"
#include "ui/screen/screen_render.h"

#define PREVIEW_W 142
#define PREVIEW_H 428

struct StudioPreview {
    uint16_t fb[PREVIEW_W * PREVIEW_H];
    uint8_t rgba[PREVIEW_W * PREVIEW_H * 4];
    int dirty;
    int converted_dirty;
    int page_mode;
    int screen_mode;
    lv_obj_t *screen;
    ScreenRender *render;
    ScreenDoc screen_doc;
    int dark;
    int rotation;
    char template_name[64];
    char page[24];
    DashboardSnapshot snap;
    EchoUiInfo info;
};

static void fake_snapshot(DashboardSnapshot *s)
{
    memset(s, 0, sizeof(*s));
    s->seq = 1;
    s->cpu_valid = 1;
    s->cpu_percent = 38;
    s->ram_valid = 1;
    s->ram_percent = 62;
    strcpy(s->ram_used, "1.2G");
    strcpy(s->ram_total, "2.0G");
    s->battery_valid = 1;
    s->battery.capacity = 81;
    s->battery.voltage_uv = 4020000;
    s->battery.temp_tenths = 287;
    s->battery.charge_uah = 2430000;
    s->battery.full_uah = 3000000;
    s->battery.design_uah = 3200000;
    s->battery.cycle_count = 42;
    s->battery.tte_seconds = 7200;
    strcpy(s->battery.status, "Discharging");
    strcpy(s->battery.supply, "BATTERY");
    s->imu_valid = 1;
    s->pose_valid = 1;
    s->accel_mps2[0] = 0.12;
    s->accel_mps2[1] = -0.34;
    s->accel_mps2[2] = 9.81;
    s->gyro_rps[0] = 0.002;
    s->gyro_rps[1] = -0.001;
    s->gyro_rps[2] = 0.003;
    s->temperature_c = 31.5;
    s->roll_deg = -1.8;
    s->pitch_deg = 2.4;
    s->yaw_deg = 13.2;
    s->imu_age_ms = 90;
    s->imu_rate_hz = 50;
    s->imu_cal_gyro = 1;
    s->imu_cal_accel = 1;
    strcpy(s->imu_status, "ready");
    s->module_valid = 1;
    strcpy(s->module_name, "stocks");
    strcpy(s->module_text, "ECHO 42.10 +1.2%");
    /* Representative provider readings so the built-in Weather and Network
     * page previews show their live state instead of a permanent ERROR. */
    s->net.valid = 1;
    s->net.connected = 1;
    strcpy(s->net.ifname, "wlan0");
    strcpy(s->net.ssid, "EchoNet");
    strcpy(s->net.ip, "192.168.0.35");
    strcpy(s->net.gateway, "192.168.0.1");
    strcpy(s->net.dns, "192.168.0.1");
    s->net.signal_dbm = -52;
    s->net.signal_pct = 82;
    strcpy(s->net.rx_rate, "12.4 kB/s");
    strcpy(s->net.tx_rate, "3.1 kB/s");
    s->net.uptime_s = 3612;
    strcpy(s->net.state, "Connected");
    s->weather.valid = 1;
    strcpy(s->weather.mode, "auto");
    strcpy(s->weather.place, "Shanghai");
    strcpy(s->weather.temperature, "16.6 \xC2\xB0" "C");
    strcpy(s->weather.description, "Partly cloudy");
    strcpy(s->weather.humidity, "89 %");
    strcpy(s->weather.wind, "13.7 km/h");
    strcpy(s->weather.updated, "00:15");
    strcpy(s->weather.state, "LIVE");
    strcpy(s->weather.provider, "Open-Meteo");
    strcpy(s->weather.skycon, "WMO 2");
    strcpy(s->weather.pressure, "1013 hPa");
    strcpy(s->weather.last_success, "2026-11-05 09:30");
    strcpy(s->weather.temp_hero, "17\xC2\xB0");
    strcpy(s->weather.feels, "FEELS 15\xC2\xB0");
    strcpy(s->weather.rain, "0.0 mm");
    strcpy(s->weather.pop, "20 %");
    strcpy(s->weather.high, "19\xC2\xB0");
    strcpy(s->weather.low, "12\xC2\xB0");
    strcpy(s->weather.uv, "3");
    strcpy(s->weather.uv_label, "MODERATE");
    strcpy(s->weather.aqi, "42");
    strcpy(s->weather.aqi_label, "GOOD");
    s->weather.forecast_count = 4;
    strcpy(s->weather.forecast[0].day, "THU");
    strcpy(s->weather.forecast[0].desc, "Partly cloudy");
    strcpy(s->weather.forecast[0].tmax, "19\xC2\xB0");
    strcpy(s->weather.forecast[0].tmin, "12\xC2\xB0");
    strcpy(s->weather.forecast[1].day, "FRI");
    strcpy(s->weather.forecast[1].desc, "Rain");
    strcpy(s->weather.forecast[1].tmax, "17\xC2\xB0");
    strcpy(s->weather.forecast[1].tmin, "11\xC2\xB0");
    strcpy(s->weather.forecast[2].day, "SAT");
    strcpy(s->weather.forecast[2].desc, "Clear");
    strcpy(s->weather.forecast[2].tmax, "21\xC2\xB0");
    strcpy(s->weather.forecast[2].tmin, "13\xC2\xB0");
    strcpy(s->weather.forecast[3].day, "SUN");
    strcpy(s->weather.forecast[3].desc, "Cloudy");
    strcpy(s->weather.forecast[3].tmax, "18\xC2\xB0");
    strcpy(s->weather.forecast[3].tmin, "10\xC2\xB0");
    strcpy(s->clock_hm, "09:41");
    strcpy(s->clock_hms, "09:41:07");
    strcpy(s->date, "2026-11-05");
    strcpy(s->weekday, "Wed");
    strcpy(s->weekday_long, "WEDNESDAY");
    strcpy(s->date_long, "NOVEMBER 05, 2026");
    strcpy(s->month_title, "NOVEMBER 2026");
    s->date_year = 2026;
    s->date_month = 11;
    s->date_day = 5;
    s->calendar.present = 1;
    s->calendar.count = 3;
    s->calendar.today_count = 3;
    strcpy(s->calendar.updated, "11-05 09:30");
    strcpy(s->calendar.today_time[0], "09:00");
    strcpy(s->calendar.today_title[0], "Standup");
    strcpy(s->calendar.today_time[1], "13:30");
    strcpy(s->calendar.today_title[1], "Design review");
    strcpy(s->calendar.today_time[2], "18:00");
    strcpy(s->calendar.today_title[2], "Gym");
    s->calendar.day_events[5] = 3;
    s->calendar.day_events[12] = 1;
    s->calendar.day_events[18] = 2;
    s->calendar.day_events[26] = 1;
    s->calendar.view_year = 2026;
    s->calendar.view_month = 11;
    s->calendar.selected_day = 5;
    s->calendar.selected_is_today = 1;
    strcpy(s->calendar.view_month_label, "NOVEMBER 2026");
    strcpy(s->calendar.selected_label, "WED, NOV 05");
    s->calendar.selected_count = 3;
    strcpy(s->calendar.selected[0].time, "09:00");
    strcpy(s->calendar.selected[0].title, "Standup");
    strcpy(s->calendar.selected[1].time, "13:30");
    strcpy(s->calendar.selected[1].title, "Design review");
    strcpy(s->calendar.selected[1].note, "Room 2 | bring mocks");
    strcpy(s->calendar.selected[2].time, "18:00");
    strcpy(s->calendar.selected[2].title, "Gym");
    s->calendar.day_agenda_count[5] = 3;
    strcpy(s->calendar.day_agenda[5][0].time, "09:00");
    strcpy(s->calendar.day_agenda[5][0].title, "Standup");
    strcpy(s->calendar.day_agenda[5][1].time, "13:30");
    strcpy(s->calendar.day_agenda[5][1].title, "Design review");
    strcpy(s->calendar.day_agenda[5][1].note, "Room 2 | bring mocks");
    strcpy(s->calendar.day_agenda[5][2].time, "18:00");
    strcpy(s->calendar.day_agenda[5][2].title, "Gym");
    s->calendar.day_agenda_count[12] = 1;
    strcpy(s->calendar.day_agenda[12][0].time, "10:00");
    strcpy(s->calendar.day_agenda[12][0].title, "Dentist");
    s->calendar.day_agenda_count[18] = 2;
    strcpy(s->calendar.day_agenda[18][0].time, "09:30");
    strcpy(s->calendar.day_agenda[18][0].title, "Release");
    strcpy(s->calendar.day_agenda[18][1].time, "15:00");
    strcpy(s->calendar.day_agenda[18][1].title, "Retro");
    s->calendar.day_agenda_count[26] = 1;
    strcpy(s->calendar.day_agenda[26][0].time, "11:00");
    strcpy(s->calendar.day_agenda[26][0].title, "Order HAT");
    s->todo.present = 1;
    s->todo.count = 6;
    s->todo.open = 3;
    strcpy(s->todo.text[0], "Ship weather page");
    strcpy(s->todo.text[1], "Review dashboard layout");
    strcpy(s->todo.text[2], "Order NV3007 spare");
    strcpy(s->todo.text[3], "Write release notes");
    strcpy(s->todo.text[4], "Update calibration");
    strcpy(s->todo.text[5], "Clean desk");
    s->todo.priority[0] = 0;
    s->todo.priority[1] = 1;
    s->todo.priority[2] = 2;
    s->todo.priority[3] = 1;
    s->todo.priority[4] = 2;
    s->todo.priority[5] = 2;
    strcpy(s->todo.due[0], "12:00");
    strcpy(s->todo.due[1], "15:00");
    s->todo.done[3] = 1;
    s->todo.done[4] = 1;
    s->todo.done[5] = 1;
}

static void fake_info(EchoUiInfo *info, const char *page)
{
    memset(info, 0, sizeof(*info));
    info->dark_mode = 1;
    info->rotation = 0;
    info->refresh_seconds = 600;
    strcpy(info->time_format, "24h");
    strcpy(info->date_format, "ymd");
    strcpy(info->units, "metric");
    snprintf(info->page, sizeof(info->page), "%s", page ? page : "dashboard");
    strcpy(info->renderer, "LVGL");
    strcpy(info->version, "studio");
    strcpy(info->build, "studio");
    info->uptime_s = 3723;
    info->imu_cal_gyro = 1;
    info->imu_cal_accel = 1;
    info->imu_rate_hz = 50;
    info->module_count = 2;
    strcpy(info->modules[0].id, "imu_monitor");
    strcpy(info->modules[0].name, "IMU Monitor");
    strcpy(info->modules[0].version, "1.0");
    strcpy(info->modules[0].icon, "imu");
    strcpy(info->modules[0].description, "Attitude & motion");
    strcpy(info->modules[0].ui_page, "imu");
    info->modules[0].state = 2;
    strcpy(info->modules[1].id, "system_info");
    strcpy(info->modules[1].name, "System Info");
    strcpy(info->modules[1].version, "1.0");
    strcpy(info->modules[1].icon, "sys");
    strcpy(info->modules[1].description, "Status & power");
    strcpy(info->modules[1].ui_page, "system");
    info->modules[1].state = 2;
    strcpy(info->net_state, "Connected");
    strcpy(info->net_ifname, "wlan0");
    strcpy(info->net_ssid, "EchoNet");
    strcpy(info->net_ip, "192.168.0.35");
    strcpy(info->weather_place, "Shanghai");
    strcpy(info->weather_state, "LIVE");
    strcpy(info->weather_temp, "16.6 \xC2\xB0" "C");
    strcpy(info->weather_updated, "00:15");
    strcpy(info->weather_mode, "auto");
}

static int preview_flush(int x, int y, int w, int h, const uint16_t *pixels,
                         int sync_te, void *ctx)
{
    (void)sync_te;
    StudioPreview *p = ctx;
    if (!p || w <= 0 || h <= 0)
        return -1;
    for (int j = 0; j < h; j++) {
        int dy = y + j;
        if (dy < 0 || dy >= PREVIEW_H)
            continue;
        for (int i = 0; i < w; i++) {
            int dx = x + i;
            if (dx < 0 || dx >= PREVIEW_W)
                continue;
            p->fb[dy * PREVIEW_W + dx] = pixels[j * w + i];
        }
    }
    p->dirty = 1;
    return 0;
}

StudioPreview *studio_preview_create(const char *template_dir)
{
    StudioPreview *p = calloc(1, sizeof(*p));
    if (!p)
        return NULL;
    fake_snapshot(&p->snap);
    fake_info(&p->info, "dashboard");
    p->dark = 1;
    if (lvgl_port_init(preview_flush, p) != 0) {
        free(p);
        return NULL;
    }
    ui_theme_set(1);
    lvgl_ui_set_template_dir(template_dir);
    lvgl_ui_init();
    ui_runtime_init();
    ui_runtime_set_info(&p->info);
    p->dirty = 1;
    return p;
}

void studio_preview_destroy(StudioPreview *p)
{
    if (!p)
        return;
    screen_render_destroy(p->render);
    free(p);
}

int studio_preview_show_template(StudioPreview *p, const char *name)
{
    if (!p || !name)
        return -1;
    p->page_mode = 0;
    p->screen_mode = 0;
    snprintf(p->template_name, sizeof(p->template_name), "%s", name);
    lv_obj_t *scr = lvgl_ui_screen();
    if (scr)
        lv_screen_load(scr);
    lvgl_ui_reload(name);
    lvgl_ui_update(&p->snap);
    lvgl_port_invalidate();
    p->dirty = 1;
    return 0;
}

int studio_preview_show_page(StudioPreview *p, const char *page)
{
    if (!p || !page)
        return -1;
    p->page_mode = 1;
    p->screen_mode = 0;
    snprintf(p->page, sizeof(p->page), "%s", page);
    snprintf(p->info.page, sizeof(p->info.page), "%s", page);
    ui_runtime_set_info(&p->info);
    if (ui_runtime_show(page) != 0)
        return -1;
    ui_runtime_update(&p->snap);
    p->dirty = 1;
    return 0;
}

void studio_preview_get_snapshot(const StudioPreview *p, DashboardSnapshot *out)
{
    if (!p || !out)
        return;
    *out = p->snap;
}

void studio_preview_set_snapshot(StudioPreview *p,
                                 const DashboardSnapshot *snapshot)
{
    if (!p || !snapshot)
        return;
    p->snap = *snapshot;
    if (p->render) {
        screen_render_update(p->render, &p->snap);
        lv_refr_now(NULL);
        p->dirty = 1;
    }
}

int studio_preview_show_screen(StudioPreview *p, const ScreenDoc *doc)
{
    if (!p || !doc || doc->count <= 0)
        return -1;
    p->page_mode = 0;
    p->screen_mode = 1;
    p->screen_doc = *doc;
    if (!p->screen)
        p->screen = ui_screen_create();
    if (!p->render)
        p->render = screen_render_create_on(p->screen, &p->screen_doc);
    else
        screen_render_rebuild(p->render, &p->screen_doc);
    if (!p->render)
        return -1;
    lv_screen_load(p->screen);
    screen_render_update(p->render, &p->snap);
    lv_obj_invalidate(p->screen);
    /* Studio edits and repaints outside LVGL's timer cadence; force one
     * synchronous refresh so the GTK canvas never shows a stale document. */
    lv_refr_now(NULL);
    p->dirty = 1;
    return 0;
}

void studio_preview_set_theme(StudioPreview *p, int dark)
{
    if (!p)
        return;
    p->dark = dark ? 1 : 0;
    ui_theme_set(p->dark);
    if (p->screen_mode) {
        if (p->render)
            screen_render_rebuild(p->render, &p->screen_doc);
        if (p->screen)
            lv_screen_load(p->screen);
        if (p->render)
            screen_render_update(p->render, &p->snap);
        lvgl_port_invalidate();
        lv_refr_now(NULL);
    } else if (p->page_mode) {
        ui_runtime_set_theme(p->dark);
        ui_runtime_update(&p->snap);
    } else {
        lvgl_ui_set_theme(p->dark);
        lvgl_ui_reload(p->template_name);
        lvgl_ui_update(&p->snap);
        lvgl_port_invalidate();
    }
    p->dirty = 1;
}

void studio_preview_set_rotation(StudioPreview *p, int rotation)
{
    if (p)
        p->rotation = rotation ? 180 : 0;
}

int studio_preview_rotation(const StudioPreview *p)
{
    return p ? p->rotation : 0;
}

int studio_preview_is_page_mode(const StudioPreview *p)
{
    return p ? p->page_mode : 0;
}

static void convert(StudioPreview *p)
{
    for (int i = 0; i < PREVIEW_W * PREVIEW_H; i++) {
        uint16_t c = p->fb[i];
        unsigned r5 = (c >> 11) & 0x1F;
        unsigned g6 = (c >> 5) & 0x3F;
        unsigned b5 = c & 0x1F;
        /* Cairo ARGB32 on little-endian is byte order B,G,R,A. */
        p->rgba[i * 4 + 0] = (uint8_t)((b5 * 255u + 15u) / 31u);
        p->rgba[i * 4 + 1] = (uint8_t)((g6 * 255u + 31u) / 63u);
        p->rgba[i * 4 + 2] = (uint8_t)((r5 * 255u + 15u) / 31u);
        p->rgba[i * 4 + 3] = 255;
    }
}

int studio_preview_tick(StudioPreview *p)
{
    if (!p)
        return 0;
    lvgl_port_timer_handler();
    if (!p->dirty)
        return 0;
    p->dirty = 0;
    convert(p);
    p->converted_dirty = 1;
    return 1;
}

const uint8_t *studio_preview_pixels(const StudioPreview *p)
{
    return p ? p->rgba : NULL;
}
