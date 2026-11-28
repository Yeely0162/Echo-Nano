#include "ui/screen/screen_render.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "ui/components/ui_components.h"
#include "ui/core/ui_theme.h"
#include "ui/fonts/ui_fonts.h"

#define MAX_SEGS 16

typedef struct {
    int idx;
    int type;
    lv_obj_t *root;
    lv_obj_t *title;
    lv_obj_t *cap[4];
    lv_obj_t *val[4];
    lv_obj_t *note;
    UiStatus status;
    UiHorizon horizon;
    UiBar bar;
    UiWeatherIcon icon;
    UiAttitude attitude;
    UiAnalogClock analog;
    /* Multi-part widgets (calendar grid, todo rows, axis rows) keep their
     * child objects here in a fixed creation order.  Nothing is created
     * during an update, so a 5 Hz refresh never rebuilds the widget tree. */
    lv_obj_t *extra[256];
    int nextra;
    UiWeatherIcon icons[4];
    int nicons;
    uint64_t last_sig;
    int w, h;
    int rows;
    int grid_dots;          /* event dots per calendar cell (1 or 3) */
    int grid_header;        /* weekday rows drawn inside the grid */
    /* Segbar child segments (unchanged legacy widget). */
    int nsegs;
    int bar_w;
    int last_pct;
    uint32_t last_color;
    lv_obj_t *segs[MAX_SEGS];
    char binding[SCREEN_BINDING_MAX];
    char caption[SCREEN_CAPTION_MAX];
    int color_role;
    /* E4 data configuration copied from the document.  Timing state is
     * per-view so two widgets bound to the same field can use different
     * refresh/stale settings. */
    int source;
    int refresh_s;
    int precision;
    char unit[SCREEN_UNIT_MAX];
    int warn_at;
    int error_at;
    int stale_s;
    char offline[SCREEN_OFFLINE_MAX];
    uint64_t last_seq;
    uint32_t last_seq_tick;
    uint32_t last_update_tick;
    int seen_seq;
} ScreenView;

struct ScreenRender {
    lv_obj_t *screen;
    ScreenView views[SCREEN_MAX_WIDGETS];
    int count;
};

static uint32_t role_color(int role, uint32_t fallback)
{
    const EchoUiTheme *t = ui_theme();
    switch (role) {
    case SCREEN_COLOR_TEXT: return t->text;
    case SCREEN_COLOR_MUTED: return t->text_muted;
    case SCREEN_COLOR_ACCENT: return t->accent;
    case SCREEN_COLOR_OK: return t->ok;
    case SCREEN_COLOR_WARN: return t->warn;
    case SCREEN_COLOR_ERROR: return t->error;
    default: return fallback;
    }
}

static uint32_t level_color(int pct)
{
    const EchoUiTheme *t = ui_theme();
    if (pct >= 90)
        return t->danger;
    if (pct >= 75)
        return t->warn_soft;
    return t->accent;
}

static int clampi(int v, int lo, int hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

static lv_obj_t *transparent_root(lv_obj_t *parent, int x, int y, int w, int h)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(o, 0, 0);
    lv_obj_set_style_pad_all(o, 0, 0);
    return o;
}

static void segbar_create(ScreenView *v, lv_obj_t *parent, int x, int y,
                          int w, int h)
{
    const EchoUiTheme *t = ui_theme();
    lv_obj_t *track = transparent_root(parent, x, y, w, h);
    int n = clampi(w / 6, 6, MAX_SEGS);
    int gap = 1;
    int seg_w = (w - (n - 1) * gap) / n;
    int extra = (w - (n - 1) * gap) - seg_w * n;
    if (seg_w < 2) {
        n = 4;
        seg_w = (w - (n - 1) * gap) / n;
        extra = (w - (n - 1) * gap) - seg_w * n;
    }
    v->nsegs = n;
    v->bar_w = w;
    v->last_pct = -1;
    v->last_color = 0xFFFFFFFFu;
    int px = 0;
    for (int i = 0; i < n; i++) {
        int sw = seg_w + (i < extra ? 1 : 0);
        lv_obj_t *s = lv_obj_create(track);
        lv_obj_remove_flag(s, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_pos(s, px, 0);
        lv_obj_set_size(s, sw, h);
        lv_obj_set_style_radius(s, 1, 0);
        lv_obj_set_style_border_width(s, 0, 0);
        lv_obj_set_style_pad_all(s, 0, 0);
        lv_obj_set_style_bg_opa(s, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(s, lv_color_hex(t->border), 0);
        v->segs[i] = s;
        px += sw + gap;
    }
}

static void segbar_set(ScreenView *v, int pct, uint32_t active)
{
    if (!v->nsegs)
        return;
    pct = clampi(pct, 0, 100);
    if (v->last_pct == pct && v->last_color == active)
        return;
    v->last_pct = pct;
    v->last_color = active;
    const EchoUiTheme *t = ui_theme();
    int filled = (pct * v->nsegs + 50) / 100;
    if (pct > 0 && filled < 1)
        filled = 1;
    for (int i = 0; i < v->nsegs; i++) {
        uint32_t c = i < filled ? active : t->border;
        lv_obj_set_style_bg_color(v->segs[i], lv_color_hex(c), 0);
    }
}

static void upper_copy(char *dst, size_t n, const char *src)
{
    size_t i = 0;
    for (; src && src[i] && i + 1 < n; i++)
        dst[i] = (char)toupper((unsigned char)src[i]);
    dst[i] = 0;
}

static const char *fmt_tte(long long sec, char *buf, size_t n)
{
    if (sec <= 0) {
        snprintf(buf, n, "--");
        return buf;
    }
    long long h = sec / 3600, m = (sec % 3600) / 60;
    if (h > 99)
        h = 99;
    snprintf(buf, n, "%lldh%02lldm", h, m);
    return buf;
}

static void resolve_text(const char *binding, const DashboardSnapshot *s,
                         char *buf, size_t n)
{
    buf[0] = 0;
    if (!binding || !binding[0]) {
        snprintf(buf, n, "--");
        return;
    }
    if (!strcmp(binding, "cpu"))
        snprintf(buf, n, s->cpu_valid ? "%.0f%%" : "--", s->cpu_percent);
    else if (!strcmp(binding, "ram"))
        snprintf(buf, n, s->ram_valid ? "%d%%" : "--", s->ram_percent);
    else if (!strcmp(binding, "mem"))
        snprintf(buf, n, s->ram_valid ? "%s / %s" : "NO DATA", s->ram_used,
                 s->ram_total[0] ? s->ram_total : "?");
    else if (!strcmp(binding, "battery"))
        snprintf(buf, n, s->battery_valid ? "%d%%" : "--",
                 s->battery.capacity);
    else if (!strcmp(binding, "voltage"))
        snprintf(buf, n, s->battery_valid ? "%.2fV" : "--",
                 s->battery.voltage_uv / 1000000.0);
    else if (!strcmp(binding, "state") || !strcmp(binding, "battery_status"))
        snprintf(buf, n, "%s",
                 s->battery_valid ? (s->battery.supply[0] ? s->battery.supply
                                                          : s->battery.status)
                                  : "NO DATA");
    else if (!strcmp(binding, "tte"))
        fmt_tte(s->battery_valid ? s->battery.tte_seconds : 0, buf, n);
    else if (!strcmp(binding, "clock"))
        snprintf(buf, n, "%s", s->clock_hm[0] ? s->clock_hm : "--:--");
    else if (!strcmp(binding, "clock_s") || !strcmp(binding, "clock_hms"))
        snprintf(buf, n, "%s", s->clock_hms[0] ? s->clock_hms : "--:--:--");
    else if (!strcmp(binding, "date"))
        snprintf(buf, n, "%s", s->date[0] ? s->date : "--");
    else if (!strcmp(binding, "date_long"))
        snprintf(buf, n, "%s", s->date_long[0] ? s->date_long : "--");
    else if (!strcmp(binding, "weekday"))
        snprintf(buf, n, "%s", s->weekday[0] ? s->weekday : "---");
    else if (!strcmp(binding, "weekday_long"))
        snprintf(buf, n, "%s", s->weekday_long[0] ? s->weekday_long : "---");
    else if (!strcmp(binding, "month_title"))
        snprintf(buf, n, "%s", s->month_title[0] ? s->month_title : "--");
    else if (!strcmp(binding, "roll"))
        snprintf(buf, n, s->imu_valid ? "%.1f\xC2\xB0" : "--", s->roll_deg);
    else if (!strcmp(binding, "pitch"))
        snprintf(buf, n, s->imu_valid ? "%.1f\xC2\xB0" : "--", s->pitch_deg);
    else if (!strcmp(binding, "yrel") || !strcmp(binding, "yaw"))
        snprintf(buf, n, s->imu_valid ? "%.1f\xC2\xB0" : "--", s->yaw_deg);
    else if (!strcmp(binding, "temp") || !strcmp(binding, "temperature"))
        snprintf(buf, n, s->imu_valid ? "%.1f\xC2\xB0" "C" : "--",
                 s->temperature_c);
    else if (!strcmp(binding, "module") || !strcmp(binding, "module_name"))
        snprintf(buf, n, "%s", s->module_name[0] ? s->module_name
                                                  : "NO MODULE");
    else if (!strcmp(binding, "module_text"))
        snprintf(buf, n, "%s", s->module_valid ? s->module_text : "NO DATA");
    else if (!strcmp(binding, "imu"))
        snprintf(buf, n, "%s", s->imu_valid ? "LIVE" : "OFF");
    else if (!strcmp(binding, "imu_model"))
        snprintf(buf, n, "MPU6500");
    else if (!strcmp(binding, "imu_rate"))
        snprintf(buf, n, s->imu_valid ? "%u Hz" : "--", s->imu_rate_hz);
    else if (!strcmp(binding, "imu_age")) {
        if (!s->imu_valid)
            snprintf(buf, n, "--");
        else if (s->imu_age_ms < 1000)
            snprintf(buf, n, "%llu ms", (unsigned long long)s->imu_age_ms);
        else
            snprintf(buf, n, "%.1f s", (double)s->imu_age_ms / 1000.0);
    }
    else if (!strcmp(binding, "weather_state")) {
        const char *st = s->weather.state[0] ? s->weather.state : "ERROR";
        /* 46 px fit: UNCONFIGURED is spelled out in the status footer, the
         * badge keeps a word that fits. */
        snprintf(buf, n, "%s", !strcmp(st, "UNCONFIGURED") ? "NO KEY" : st);
    }
    else if (!strcmp(binding, "weather"))
        snprintf(buf, n, "%s", s->weather.temperature[0] ? s->weather.temperature
                                                         : "--");
    else if (!strcmp(binding, "weather_place"))
        snprintf(buf, n, "%s",
                 s->weather.place[0] ? s->weather.place : "NO LOCATION");
    else if (!strcmp(binding, "weather_desc"))
        snprintf(buf, n, "%s",
                 s->weather.description[0] ? s->weather.description : "--");
    else if (!strcmp(binding, "weather_hum") ||
             !strcmp(binding, "weather_humidity"))
        snprintf(buf, n, "%s", s->weather.humidity[0] ? s->weather.humidity
                                                      : "--");
    else if (!strcmp(binding, "weather_wind"))
        snprintf(buf, n, "%s", s->weather.wind[0] ? s->weather.wind : "--");
    else if (!strcmp(binding, "weather_updated"))
        snprintf(buf, n, "%s", s->weather.updated[0] ? s->weather.updated
                                                     : "--:--");
    else if (!strcmp(binding, "weather_credit"))
        snprintf(buf, n, "Weather data by Open-Meteo");
    else if (!strcmp(binding, "weather_high"))
        snprintf(buf, n, "%s", s->weather.high[0] ? s->weather.high : "--");
    else if (!strcmp(binding, "weather_low"))
        snprintf(buf, n, "%s", s->weather.low[0] ? s->weather.low : "--");
    else if (!strcmp(binding, "weather_pop"))
        snprintf(buf, n, "%s", s->weather.pop[0] ? s->weather.pop : "--");
    else if (!strcmp(binding, "weather_highlow"))
        snprintf(buf, n, "H %s  L %s",
                 s->weather.high[0] ? s->weather.high : "--",
                 s->weather.low[0] ? s->weather.low : "--");
    else if (!strcmp(binding, "weather_temp_hero"))
        snprintf(buf, n, "%s", s->weather.temp_hero[0] ? s->weather.temp_hero
                                                        : "--");
    else if (!strcmp(binding, "weather_feels"))
        snprintf(buf, n, "%s", s->weather.feels[0] ? s->weather.feels : "--");
    else if (!strcmp(binding, "weather_rain"))
        snprintf(buf, n, "%s", s->weather.rain[0] ? s->weather.rain : "--");
    else if (!strcmp(binding, "weather_uv"))
        snprintf(buf, n, "%s", s->weather.uv[0] ? s->weather.uv : "--");
    else if (!strcmp(binding, "weather_uv_label"))
        snprintf(buf, n, "%s", s->weather.uv_label);
    else if (!strcmp(binding, "weather_pressure"))
        snprintf(buf, n, "%s", s->weather.pressure[0] ? s->weather.pressure
                                                       : "--");
    else if (!strcmp(binding, "weather_skycon"))
        snprintf(buf, n, "%s", s->weather.skycon[0] ? s->weather.skycon : "--");
    else if (!strcmp(binding, "weather_status")) {
        const EchoWeatherInfo *wx = &s->weather;
        if (wx->valid)
            snprintf(buf, n, "%.18s / %s / %s",
                     wx->place[0] ? wx->place : "LOCATION",
                     wx->updated[0] ? wx->updated : "--:--",
                     wx->state[0] ? wx->state : "ERROR");
        else
            snprintf(buf, n, "%s", wx->state[0] ? wx->state : "NO DATA");
    }
    else if (!strcmp(binding, "weather_aqi"))
        snprintf(buf, n, "%s", s->weather.aqi[0] ? s->weather.aqi : "--");
    else if (!strcmp(binding, "weather_aqi_label"))
        snprintf(buf, n, "%s", s->weather.aqi_label);
    else if (!strcmp(binding, "calendar_month"))
        snprintf(buf, n, "%s",
                 s->calendar.view_month_label[0]
                     ? s->calendar.view_month_label
                     : s->month_title);
    else if (!strcmp(binding, "calendar_selected_label"))
        snprintf(buf, n, "%s", s->calendar.selected_label[0]
                                   ? s->calendar.selected_label : "--");
    else if (!strcmp(binding, "calendar_selected"))
        snprintf(buf, n, "%d", s->calendar.selected_day);
    else if (!strcmp(binding, "calendar_empty"))
        snprintf(buf, n, "%s", s->calendar.selected_count ? "" :
                                   "NO EVENTS TODAY");
    else if (!strncmp(binding, "calendar_event", 14)) {
        int idx = atoi(binding + 14) - 1;
        if (idx >= 0 && idx < s->calendar.selected_count)
            snprintf(buf, n, "%s %s", s->calendar.selected[idx].time,
                     s->calendar.selected[idx].title);
        else
            snprintf(buf, n, "--");
    }
    else if (!strcmp(binding, "calendar_today")) {
        if (s->calendar.today_count)
            snprintf(buf, n, "%d EVENTS", s->calendar.today_count);
        else
            snprintf(buf, n, "NO EVENTS");
    }
    else if (!strcmp(binding, "weather_error"))
        snprintf(buf, n, "%s", s->weather.error[0] ? s->weather.error : "");
    else if (!strcmp(binding, "net") || !strcmp(binding, "net_state"))
        snprintf(buf, n, "%s", s->net.state[0] ? s->net.state : "NO DATA");
    else if (!strcmp(binding, "net_if") || !strcmp(binding, "net_ifname"))
        snprintf(buf, n, "%s", s->net.ifname[0] ? s->net.ifname : "--");
    else if (!strcmp(binding, "net_ssid"))
        snprintf(buf, n, "%s", s->net.ssid[0] ? s->net.ssid : "--");
    else if (!strcmp(binding, "net_ip"))
        snprintf(buf, n, "%s", s->net.ip[0] ? s->net.ip : "--");
    else if (!strcmp(binding, "net_gw") || !strcmp(binding, "net_gateway"))
        snprintf(buf, n, "%s", s->net.gateway[0] ? s->net.gateway : "--");
    else if (!strcmp(binding, "net_dns"))
        snprintf(buf, n, "%s", s->net.dns[0] ? s->net.dns : "--");
    else if (!strcmp(binding, "net_rx"))
        snprintf(buf, n, "%s", s->net.rx_rate[0] ? s->net.rx_rate : "--");
    else if (!strcmp(binding, "net_tx"))
        snprintf(buf, n, "%s", s->net.tx_rate[0] ? s->net.tx_rate : "--");
    else
        snprintf(buf, n, "--");
}

static int imu_live(const DashboardSnapshot *s, int *stale)
{
    int offline = !s->imu_valid &&
                  (!s->imu_status[0] || !strcmp(s->imu_status, "offline"));
    int error = !s->imu_valid && !offline;
    int live = s->imu_valid && s->pose_valid &&
               strcmp(s->imu_status, "stale") != 0 && s->imu_age_ms < 1000;
    *stale = s->imu_valid && !live;
    if (*stale)
        return 2;
    if (live)
        return 1;
    return error ? 3 : 0;
}

/* --------------------------------------------------- data configuration */

typedef struct {
    double value;
    int valid;              /* the snapshot field currently has data */
    const char *unit;       /* unit implied by the binding */
} ScreenMeasure;

static const char *effective_binding(const ScreenView *v)
{
    if (v->binding[0])
        return v->binding;
    return screen_source_binding(v->source);
}

/* Numeric bindings are formatted through the E4 precision/unit settings.
 * String bindings (clock, state, module text) keep the old resolve_text
 * path, which is where their own phrasing lives. */
static int resolve_measure(const char *b, const DashboardSnapshot *s,
                           ScreenMeasure *m)
{
    memset(m, 0, sizeof(*m));
    if (!b || !b[0])
        return 0;
    if (!strcmp(b, "cpu")) {
        m->value = s->cpu_percent;
        m->valid = s->cpu_valid;
        m->unit = "%";
    } else if (!strcmp(b, "ram")) {
        m->value = s->ram_percent;
        m->valid = s->ram_valid;
        m->unit = "%";
    } else if (!strcmp(b, "battery")) {
        m->value = s->battery.capacity;
        m->valid = s->battery_valid;
        m->unit = "%";
    } else if (!strcmp(b, "voltage")) {
        m->value = s->battery.voltage_uv / 1000000.0;
        m->valid = s->battery_valid;
        m->unit = "V";
    } else if (!strcmp(b, "roll")) {
        m->value = s->roll_deg;
        m->valid = s->imu_valid;
        m->unit = "\xC2\xB0";
    } else if (!strcmp(b, "pitch")) {
        m->value = s->pitch_deg;
        m->valid = s->imu_valid;
        m->unit = "\xC2\xB0";
    } else if (!strcmp(b, "yrel") || !strcmp(b, "yaw")) {
        m->value = s->yaw_deg;
        m->valid = s->imu_valid;
        m->unit = "\xC2\xB0";
    } else if (!strcmp(b, "temp") || !strcmp(b, "temperature")) {
        m->value = s->temperature_c;
        m->valid = s->imu_valid;
        m->unit = "\xC2\xB0" "C";
    } else if (!strcmp(b, "weather_temp")) {
        /* Open-Meteo returns a formatted string such as "16.6 °C".  Read
         * the number so precision, unit conversion and thresholds work,
         * and take the implied unit from the string itself. */
        char *end = NULL;
        double v = strtod(s->weather.temperature, &end);
        m->value = v;
        m->valid = s->weather.valid && end != s->weather.temperature;
        m->unit = strchr(s->weather.temperature, 'F')
                      ? "\xC2\xB0" "F" : "\xC2\xB0" "C";
    } else {
        return 0;
    }
    return 1;
}

static int binding_has_data(const char *b, const DashboardSnapshot *s)
{
    if (!b || !b[0])
        return 0;
    if (!strcmp(b, "cpu")) return s->cpu_valid;
    if (!strcmp(b, "ram")) return s->ram_valid;
    if (!strcmp(b, "mem")) return s->ram_valid;
    if (!strcmp(b, "battery")) return s->battery_valid;
    if (!strcmp(b, "voltage")) return s->battery_valid;
    if (!strcmp(b, "state") || !strcmp(b, "battery_status"))
        return s->battery_valid;
    if (!strcmp(b, "tte")) return s->battery_valid;
    if (!strcmp(b, "roll") || !strcmp(b, "pitch") || !strcmp(b, "yrel") ||
        !strcmp(b, "yaw") || !strcmp(b, "temp") || !strcmp(b, "temperature"))
        return s->imu_valid;
    if (!strcmp(b, "imu")) return s->imu_valid;
    if (!strcmp(b, "imu_model")) return 1;
    if (!strcmp(b, "imu_rate")) return s->imu_valid;
    if (!strcmp(b, "imu_age")) return s->imu_valid;
    if (!strcmp(b, "module") || !strcmp(b, "module_name"))
        return s->module_name[0] != 0;
    if (!strcmp(b, "module_text")) return s->module_valid;
    if (!strcmp(b, "clock") || !strcmp(b, "clock_s") ||
        !strcmp(b, "clock_hms") || !strcmp(b, "date") ||
        !strcmp(b, "date_long") || !strcmp(b, "weekday") ||
        !strcmp(b, "weekday_long") || !strcmp(b, "month_title"))
        return 1;
    if (!strncmp(b, "calendar", 8))
        return s->calendar.present;
    if (!strcmp(b, "weather_credit"))
        return 1;
    if (!strncmp(b, "weather", 7))
        return s->weather.valid;
    if (!strncmp(b, "net", 3))
        return s->net.valid;
    return 0;
}

static int default_precision(const char *b)
{
    if (!b)
        return 0;
    if (!strcmp(b, "voltage"))
        return 2;
    if (!strcmp(b, "roll") || !strcmp(b, "pitch") || !strcmp(b, "yrel") ||
        !strcmp(b, "yaw") || !strcmp(b, "temp") || !strcmp(b, "temperature"))
        return 1;
    if (!strcmp(b, "weather_temp"))
        return 1;
    return 0;
}

/* Applies the per-widget unit override and returns the value actually shown,
 * so thresholds are compared with the same number the user reads. */
static double convert_measure(const ScreenMeasure *m, const ScreenView *v,
                              char *unit, size_t n)
{
    double value = m->value;
    snprintf(unit, n, "%s", m->unit ? m->unit : "");
    if (!v->unit[0] || !strcasecmp(v->unit, "auto"))
        return value;
    if (!strcmp(m->unit, "\xC2\xB0" "C") &&
        (!strcasecmp(v->unit, "F") || !strcmp(v->unit, "\xC2\xB0" "F"))) {
        value = value * 9.0 / 5.0 + 32.0;
        snprintf(unit, n, "\xC2\xB0" "F");
    } else if (!strcmp(m->unit, "V") && !strcasecmp(v->unit, "mV")) {
        value *= 1000.0;
        snprintf(unit, n, "mV");
    } else {
        snprintf(unit, n, "%s", v->unit);
    }
    return value;
}

static uint32_t data_color(const ScreenView *v, int valid, double value,
                           int stale, uint32_t fallback)
{
    const EchoUiTheme *t = ui_theme();
    if (!valid)
        return t->offline;
    if (stale)
        return t->warn;
    if (v->color_role != SCREEN_COLOR_AUTO)
        return role_color(v->color_role, fallback);
    if (v->error_at != SCREEN_NO_THRESHOLD && value >= (double)v->error_at)
        return t->error;
    if (v->warn_at != SCREEN_NO_THRESHOLD && value >= (double)v->warn_at)
        return t->warn;
    return fallback;
}

static const char *offline_text(const ScreenView *v)
{
    return v->offline[0] ? v->offline : "--";
}

/* Small accent dot used by the calendar grid and the agenda timeline. */
static lv_obj_t *make_dot(lv_obj_t *parent, uint32_t color, int size)
{
    lv_obj_t *d = lv_obj_create(parent);
    lv_obj_remove_flag(d, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(d, size, size);
    lv_obj_set_style_radius(d, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(d, 0, 0);
    lv_obj_set_style_pad_all(d, 0, 0);
    lv_obj_set_style_bg_opa(d, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(d, lv_color_hex(color), 0);
    lv_obj_add_flag(d, LV_OBJ_FLAG_HIDDEN);
    return d;
}

static ScreenView *make_widget(ScreenRender *r, const ScreenWidget *w)
{
    const EchoUiTheme *t = ui_theme();
    ScreenView *v = &r->views[r->count++];
    memset(v, 0, sizeof(*v));
    v->idx = r->count - 1;
    v->type = w->type;
    snprintf(v->binding, sizeof(v->binding), "%s", w->binding);
    snprintf(v->caption, sizeof(v->caption), "%s", w->caption);
    v->color_role = w->color;
    v->source = w->source;
    v->refresh_s = w->refresh_s;
    v->precision = w->precision;
    snprintf(v->unit, sizeof(v->unit), "%s", w->unit);
    v->warn_at = w->warn_at;
    v->error_at = w->error_at;
    v->stale_s = w->stale_s;
    snprintf(v->offline, sizeof(v->offline), "%s", w->offline);
    v->w = w->w;
    v->h = w->h;
    switch (w->type) {
    case SCREEN_CLOCK:
    case SCREEN_METRIC:
    case SCREEN_SEGBAR:
    case SCREEN_TEXT:
    case SCREEN_STATUS:
    case SCREEN_DIVIDER:
    case SCREEN_SPACER:
    case SCREEN_WEATHER:
    case SCREEN_DIGITAL_CLOCK:
    case SCREEN_ANALOG_CLOCK:
    case SCREEN_CENTERED_TEXT:
    case SCREEN_MONTH_GRID:
    case SCREEN_EVENT_LIST:
    case SCREEN_TODO_PROGRESS:
    case SCREEN_HORIZON:
    case SCREEN_EULER:
    case SCREEN_CAL_HEADER:
    case SCREEN_CAL_NAV:
    case SCREEN_CAL_WEEKDAYS:
    case SCREEN_CAL_GRID:
    case SCREEN_CAL_DATE_CELL:
    case SCREEN_CAL_SELECTED:
    case SCREEN_CAL_AGENDA:
    case SCREEN_CAL_EVENT:
    case SCREEN_CAL_EMPTY:
    case SCREEN_WEATHER_ICON:
    case SCREEN_TEMP_HERO:
    case SCREEN_FEELS:
    case SCREEN_WEATHER_STATUS:
        v->root = transparent_root(r->screen, w->x, w->y, w->w, w->h);
        break;
    default:
        v->root = ui_card_create(r->screen, w->x, w->y, w->w, w->h);
        break;
    }
    if (!w->visible)
        lv_obj_add_flag(v->root, LV_OBJ_FLAG_HIDDEN);
    const char *caption = w->caption;
    uint32_t cap_color = t->text_muted;
    if (w->type == SCREEN_CLOCK || w->type == SCREEN_METRIC ||
        w->type == SCREEN_SEGBAR || w->type == SCREEN_TEXT ||
        w->type == SCREEN_STATUS || w->type == SCREEN_WEATHER) {
        /* Metric and Segbar create their caption label in their own layout
         * case; creating one here too would leave a second, unmanaged label
         * on the screen (visible as a duplicated caption). */
        if (w->type == SCREEN_STATUS)
            v->cap[0] = ui_label_create(v->root, 0, 0, w->w, caption,
                                        cap_color, UI_FONT_LABEL,
                                        LV_TEXT_ALIGN_LEFT);
    } else if (w->type == SCREEN_SYSTEM || w->type == SCREEN_BATTERY ||
               w->type == SCREEN_ATTITUDE || w->type == SCREEN_MODULE ||
               w->type == SCREEN_FRAME) {
        if (caption[0] || w->type == SCREEN_MODULE)
            v->title = ui_label_create(v->root, 6, 4, w->w - 12, caption,
                                       cap_color, UI_FONT_LABEL,
                                       LV_TEXT_ALIGN_LEFT);
    }

    int pad = 6;
    switch (w->type) {
    case SCREEN_CLOCK:
        v->val[0] = ui_label_create(v->root, 4, 0, 86, "--:--", t->text,
                                    UI_FONT_DISPLAY, LV_TEXT_ALIGN_LEFT);
        v->val[1] = ui_label_create(v->root, w->w - 48, 4, 44, "--", t->text,
                                    UI_FONT_LABEL, LV_TEXT_ALIGN_RIGHT);
        v->val[2] = ui_label_create(v->root, w->w - 48, 20, 44, "---",
                                    t->accent, UI_FONT_LABEL,
                                    LV_TEXT_ALIGN_RIGHT);
        break;
    case SCREEN_SYSTEM: {
        int row1 = 20;
        int row2 = row1 + clampi((w->h - 40) / 2, 18, 24);
        v->cap[0] = ui_label_create(v->root, pad, row1, 28, "CPU",
                                    t->text_secondary, UI_FONT_LABEL,
                                    LV_TEXT_ALIGN_LEFT);
        v->val[0] = ui_label_create(v->root, w->w - 34, row1, 28, "--",
                                    t->text, UI_FONT_LABEL,
                                    LV_TEXT_ALIGN_RIGHT);
        segbar_create(v, v->root, 36, row1 + 2, w->w - 72, 10);
        /* SYSTEM has two independent meter rows.  The RAM row is a second
         * view over the same card so it can keep its own segment states. */
        ScreenView *ram = &r->views[r->count++];
        memset(ram, 0, sizeof(*ram));
        ram->idx = r->count - 1;
        ram->type = SCREEN_SYSTEM;
        ram->root = v->root;
        snprintf(ram->binding, sizeof(ram->binding), "ram");
        ram->cap[0] = ui_label_create(v->root, pad, row2, 28, "RAM",
                                      t->text_secondary, UI_FONT_LABEL,
                                      LV_TEXT_ALIGN_LEFT);
        ram->val[0] = ui_label_create(v->root, w->w - 34, row2, 28, "--",
                                      t->text, UI_FONT_LABEL,
                                      LV_TEXT_ALIGN_RIGHT);
        segbar_create(ram, v->root, 36, row2 + 2, w->w - 72, 10);
        ram->note = ui_label_create(v->root, pad, w->h - 16, w->w - 12, "--",
                                    t->text_muted, UI_FONT_LABEL,
                                    LV_TEXT_ALIGN_LEFT);
        break;
    }
    case SCREEN_BATTERY:
        v->val[0] = ui_label_create(v->root, pad, 16, 68, "--%", t->text,
                                    UI_FONT_DISPLAY, LV_TEXT_ALIGN_LEFT);
        /* The supply name in the third row ("BATTERY") is the widest right-
         * aligned string; 58 px keeps its first letter from being clipped. */
        v->val[1] = ui_label_create(v->root, w->w - 64, 18, 58, "--",
                                    t->text, UI_FONT_LABEL,
                                    LV_TEXT_ALIGN_RIGHT);
        v->val[2] = ui_label_create(v->root, w->w - 64, 34, 58, "--",
                                    t->text_muted, UI_FONT_LABEL,
                                    LV_TEXT_ALIGN_RIGHT);
        v->val[3] = ui_label_create(v->root, w->w - 64, 50, 58, "--",
                                    t->text_muted, UI_FONT_LABEL,
                                    LV_TEXT_ALIGN_RIGHT);
        ui_bar_create(&v->bar, v->root, pad, w->h - 16, w->w - 12, 6);
        break;
    case SCREEN_ATTITUDE: {
        int hs = clampi(w->h - 34, 40, 50);
        ui_status_create(&v->status, v->root, w->w - 56, 2, 50);
        /* Center the horizon on the four text rows beside it instead of
         * aligning it to their top edge. */
        int row0 = 22, row_step = 16, rows = 4;
        int text_h = (rows - 1) * row_step + UI_FONT_LABEL->line_height;
        int hy = row0 + (text_h - hs) / 2;
        if (hy < row0)
            hy = row0;
        ui_horizon_create(&v->horizon, v->root, pad, hy, hs, hs);
        const char *caps[4] = { "ROLL", "PITCH", "YREL", "TEMP" };
        int cx = pad + hs + 2;
        int vw = w->w - cx - pad;
        /* "PITCH" is the widest caption at 39 px in Montserrat 12. */
        int cap_w = vw > 67 ? 39 : vw / 2;
        int val_w = vw - cap_w - 2;
        for (int i = 0; i < rows; i++) {
            v->cap[i] = ui_label_create(v->root, cx, row0 + i * row_step,
                                        cap_w, caps[i], t->text_muted,
                                        UI_FONT_LABEL, LV_TEXT_ALIGN_LEFT);
            v->val[i] = ui_label_create(v->root, cx + cap_w + 2,
                                        row0 + i * row_step, val_w, "--",
                                        t->text, UI_FONT_LABEL,
                                        LV_TEXT_ALIGN_RIGHT);
        }
        /* YREL is gyro-integrated heading since the daemon started, not an
         * absolute compass bearing; say so on the card. */
        v->note = ui_label_create(v->root, pad, w->h - 13, w->w - pad * 2,
                                  "YAW RELATIVE", t->text_muted, UI_FONT_LABEL,
                                  LV_TEXT_ALIGN_LEFT);
        break;
    }
    case SCREEN_MODULE:
        ui_status_create(&v->status, v->root, w->w - 50, 2, 44);
        /* The card header carries the live module name, so the body only
         * shows the module's own message. */
        v->val[0] = ui_label_create(v->root, pad, 24, w->w - 12, "--",
                                    t->text, UI_FONT_BODY,
                                    LV_TEXT_ALIGN_LEFT);
        lv_label_set_long_mode(v->val[0], LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_height(v->val[0], w->h - 30);
        break;
    case SCREEN_METRIC:
        v->cap[0] = ui_label_create(v->root, 0, 0, w->w, caption,
                                    t->text_secondary, UI_FONT_LABEL,
                                    LV_TEXT_ALIGN_LEFT);
        v->val[0] = ui_label_create(v->root, 0, 14, w->w, "--", t->text,
                                    UI_FONT_LABEL, LV_TEXT_ALIGN_RIGHT);
        break;
    case SCREEN_SEGBAR: {
        int bh = clampi(w->h - 2, 8, 14);
        int by = (w->h - bh) / 2;
        v->cap[0] = ui_label_create(v->root, 0, by - 2, 28, caption,
                                    t->text_secondary, UI_FONT_LABEL,
                                    LV_TEXT_ALIGN_LEFT);
        v->val[0] = ui_label_create(v->root, w->w - 34, by - 2, 34, "--",
                                    t->text, UI_FONT_LABEL,
                                    LV_TEXT_ALIGN_RIGHT);
        segbar_create(v, v->root, 32, by, w->w - 70, bh);
        break;
    }
    case SCREEN_TEXT: {
        /* The attribution line is 22 characters; a 142 px line only holds it
         * at the 10 px caption size, so it is created smaller on purpose.
         * IMU header details (model/rate/age) are three short fields on one
         * 142 px line, so they use the micro font as well. */
        int credit = !strcmp(w->binding, "weather_credit");
        int imu_small = !strncmp(w->binding, "imu_", 4) && w->h <= 12;
        v->val[0] = ui_label_create(v->root, 0, 0, w->w,
                                    caption[0] ? caption : "--",
                                    role_color(w->color, t->text),
                                    (credit || imu_small) ? UI_FONT_MICRO
                                                          : UI_FONT_LABEL,
                                    LV_TEXT_ALIGN_LEFT);
        lv_label_set_long_mode(v->val[0], LV_LABEL_LONG_MODE_WRAP);
        break;
    }
    case SCREEN_STATUS:
        ui_status_create(&v->status, v->root, 0, (w->h - 12) / 2, w->w);
        break;
    case SCREEN_SECTION:
        break;
    case SCREEN_DIVIDER: {
        /* A one-pixel rule; the widget itself is the divider, so the line
         * sits in the middle of its own rectangle. */
        int y = w->h > 2 ? w->h / 2 : 0;
        ui_divider_create(v->root, 0, y, w->w);
        break;
    }
    case SCREEN_SPACER:
        /* Pure layout spacing: a transparent rectangle with no drawing. */
        break;
    case SCREEN_FRAME:
        /* The card root is the decoration (surface + border). */
        break;
    case SCREEN_WEATHER: {
        int top = 0;
        if (caption[0]) {
            v->cap[0] = ui_label_create(v->root, 0, 0, w->w, caption,
                                        t->text_muted, UI_FONT_MICRO,
                                        LV_TEXT_ALIGN_CENTER);
            top = 12;
        }
        int isz = clampi((w->h - top) / 3, 36, 52);
        ui_weather_icon_create(&v->icon, v->root, (w->w - isz) / 2, top,
                               isz);
        int ty = top + isz + 1;
        if (ty + UI_FONT_CLOCK->line_height > w->h - 44)
            ty = w->h - 44 - UI_FONT_CLOCK->line_height;
        if (ty < top)
            ty = top;
        v->val[0] = ui_label_create(v->root, 0, ty, w->w, "--\xC2\xB0",
                                    t->text, UI_FONT_CLOCK,
                                    LV_TEXT_ALIGN_CENTER);
        v->val[1] = ui_label_create(v->root, 4, ty + 58, w->w - 8, "--",
                                    t->text_secondary, UI_FONT_BODY,
                                    LV_TEXT_ALIGN_CENTER);
        lv_label_set_long_mode(v->val[1], LV_LABEL_LONG_MODE_DOTS);
        v->val[2] = ui_label_create(v->root, 4, ty + 74, w->w - 8, "",
                                    t->text_muted, UI_FONT_LABEL,
                                    LV_TEXT_ALIGN_CENTER);
        lv_label_set_long_mode(v->val[2], LV_LABEL_LONG_MODE_DOTS);
        v->val[3] = ui_label_create(v->root, 4, w->h - 12, w->w - 8, "",
                                    t->text_muted, UI_FONT_MICRO,
                                    LV_TEXT_ALIGN_CENTER);
        lv_label_set_long_mode(v->val[3], LV_LABEL_LONG_MODE_DOTS);
        break;
    }
    case SCREEN_DIGITAL_CLOCK: {
        int top = 0;
        if (caption[0]) {
            v->cap[0] = ui_label_create(v->root, 0, 0, w->w, caption,
                                        t->text_muted, UI_FONT_MICRO,
                                        LV_TEXT_ALIGN_CENTER);
            top = 12;
        }
        int has_sec = !strcmp(w->binding, "clock_s") ||
                      !strcmp(w->binding, "clock_hms");
        int avail = w->h - top - (has_sec ? 13 : 0);
        int ty = top + (avail - UI_FONT_CLOCK->line_height) / 2;
        if (ty < top)
            ty = top;
        v->val[0] = ui_label_create(v->root, 0, ty, w->w, "--:--", t->text,
                                    UI_FONT_CLOCK, LV_TEXT_ALIGN_CENTER);
        if (has_sec)
            v->val[1] = ui_label_create(v->root, 0, w->h - 13, w->w, "",
                                        t->accent, UI_FONT_MICRO,
                                        LV_TEXT_ALIGN_CENTER);
        break;
    }
    case SCREEN_ANALOG_CLOCK: {
        int size = w->w < w->h ? w->w : w->h;
        ui_analog_clock_create(&v->analog, v->root,
                               (w->w - size) / 2, (w->h - size) / 2, size);
        break;
    }
    case SCREEN_CENTERED_TEXT: {
        int is_title = caption[0] && !w->binding[0];
        v->val[0] = ui_label_create(v->root, 0, (w->h - 20) / 2, w->w,
                                    caption[0] ? caption : "--",
                                    t->text_secondary,
                                    is_title ? UI_FONT_H1 : UI_FONT_LABEL,
                                    LV_TEXT_ALIGN_CENTER);
        lv_obj_set_style_text_letter_space(v->val[0], 1, 0);
        break;
    }
    case SCREEN_WEATHER_CARD:
        v->cap[0] = ui_label_create(v->root, 0, 1, w->w, caption,
                                    t->text_muted, UI_FONT_MICRO,
                                    LV_TEXT_ALIGN_LEFT);
        v->val[0] = ui_label_create(v->root, 0, 11, w->w, "--", t->text,
                                    UI_FONT_TITLE, LV_TEXT_ALIGN_LEFT);
        v->val[1] = ui_label_create(v->root, 0, 28, w->w, "", t->text_muted,
                                    UI_FONT_MICRO, LV_TEXT_ALIGN_LEFT);
        ui_bar_create(&v->bar, v->root, 0, w->h - 4, w->w, 3);
        break;
    case SCREEN_FORECAST: {
        int top = caption[0] ? 12 : 0;
        if (caption[0])
            v->cap[0] = ui_label_create(v->root, 0, 0, w->w, caption,
                                        t->text_muted, UI_FONT_MICRO,
                                        LV_TEXT_ALIGN_LEFT);
        int block = 60;
        int y0 = top + (w->h - top - block) / 2;
        if (y0 < top)
            y0 = top;
        int cw = w->w / 4;
        for (int i = 0; i < 4; i++) {
            int x = i * cw;
            v->extra[v->nextra++] =
                ui_label_create(v->root, x, y0, cw, "--", t->text_secondary,
                                UI_FONT_MICRO, LV_TEXT_ALIGN_CENTER);
            ui_weather_icon_create(&v->icons[v->nicons++], v->root,
                                   x + (cw - 20) / 2, y0 + 12, 20);
            v->extra[v->nextra++] =
                ui_label_create(v->root, x, y0 + 34, cw, "--", t->text,
                                UI_FONT_LABEL, LV_TEXT_ALIGN_CENTER);
            v->extra[v->nextra++] =
                ui_label_create(v->root, x, y0 + 48, cw, "--", t->text_muted,
                                UI_FONT_MICRO, LV_TEXT_ALIGN_CENTER);
        }
        break;
    }
    case SCREEN_MONTH_GRID: {
        int cw = w->w / 7;
        int header_h = 12;
        int row_h = (w->h - header_h) / 6;
        if (row_h < 12)
            row_h = 12;
        static const char *const wd[7] = {"S", "M", "T", "W", "T", "F", "S"};
        for (int i = 0; i < 7; i++)
            v->extra[v->nextra++] =
                ui_label_create(v->root, i * cw, 0, cw, wd[i], t->text_muted,
                                UI_FONT_MICRO, LV_TEXT_ALIGN_CENTER);
        for (int i = 0; i < 42; i++) {
            int row = i / 7, col = i % 7;
            v->extra[v->nextra++] =
                ui_label_create(v->root, col * cw, header_h + row * row_h,
                                cw, "", t->text, UI_FONT_MICRO,
                                LV_TEXT_ALIGN_CENTER);
        }
        for (int i = 0; i < 42; i++) {
            int row = i / 7, col = i % 7;
            lv_obj_t *dot = lv_obj_create(v->root);
            lv_obj_remove_flag(dot, LV_OBJ_FLAG_SCROLLABLE);
            lv_obj_set_pos(dot, col * cw + cw / 2 - 1,
                           header_h + row * row_h + row_h - 3);
            lv_obj_set_size(dot, 2, 2);
            lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
            lv_obj_set_style_border_width(dot, 0, 0);
            lv_obj_set_style_pad_all(dot, 0, 0);
            lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
            lv_obj_set_style_bg_color(dot, lv_color_hex(t->accent), 0);
            lv_obj_add_flag(dot, LV_OBJ_FLAG_HIDDEN);
            v->extra[v->nextra++] = dot;
        }
        v->grid_dots = 1;
        v->grid_header = 12;
        break;
    }
    case SCREEN_EVENT_LIST: {
        int rows = 6;
        int row_h = 32;
        int body = (w->h - 14 - 12) / row_h;
        if (body < rows)
            rows = body;
        if (rows < 1)
            rows = 1;
        v->extra[v->nextra++] =
            ui_label_create(v->root, 0, 0, w->w, caption[0] ? caption : "TODAY",
                            t->text_muted, UI_FONT_MICRO, LV_TEXT_ALIGN_LEFT);
        for (int i = 0; i < rows; i++) {
            int y = 14 + i * row_h;
            lv_obj_t *mark = lv_obj_create(v->root);
            lv_obj_remove_flag(mark, LV_OBJ_FLAG_SCROLLABLE);
            lv_obj_set_pos(mark, 0, y + 6);
            lv_obj_set_size(mark, 2, 14);
            lv_obj_set_style_radius(mark, 1, 0);
            lv_obj_set_style_border_width(mark, 0, 0);
            lv_obj_set_style_pad_all(mark, 0, 0);
            lv_obj_set_style_bg_opa(mark, LV_OPA_COVER, 0);
            lv_obj_set_style_bg_color(mark, lv_color_hex(t->accent), 0);
            v->extra[v->nextra++] = mark;
            v->extra[v->nextra++] =
                ui_label_create(v->root, 7, y + 5, 38, "--:--",
                                t->text_secondary, UI_FONT_LABEL,
                                LV_TEXT_ALIGN_LEFT);
            v->extra[v->nextra++] =
                ui_label_create(v->root, 46, y + 5, w->w - 46, "--", t->text,
                                UI_FONT_LABEL, LV_TEXT_ALIGN_LEFT);
            lv_label_set_long_mode(v->extra[v->nextra - 1],
                                   LV_LABEL_LONG_MODE_DOTS);
            lv_obj_set_height(v->extra[v->nextra - 1], 16);
            lv_obj_t *div = lv_obj_create(v->root);
            lv_obj_remove_flag(div, LV_OBJ_FLAG_SCROLLABLE);
            lv_obj_set_pos(div, 0, y + row_h - 1);
            lv_obj_set_size(div, w->w, 1);
            lv_obj_set_style_bg_color(div, lv_color_hex(t->border), 0);
            lv_obj_set_style_bg_opa(div, LV_OPA_COVER, 0);
            lv_obj_set_style_border_width(div, 0, 0);
            lv_obj_set_style_pad_all(div, 0, 0);
            v->extra[v->nextra++] = div;
        }
        v->extra[v->nextra++] =
            ui_label_create(v->root, 0, 14 + (w->h - 26) / 2 - 14, w->w,
                            "NO EVENTS", t->text_secondary, UI_FONT_LABEL,
                            LV_TEXT_ALIGN_CENTER);
        v->extra[v->nextra++] =
            ui_label_create(v->root, 0, 14 + (w->h - 26) / 2 + 2, w->w,
                            "NOTHING SCHEDULED", t->text_muted,
                            UI_FONT_MICRO, LV_TEXT_ALIGN_CENTER);
        v->extra[v->nextra++] =
            ui_label_create(v->root, 0, 14 + rows * row_h, w->w, "",
                            t->text_muted, UI_FONT_MICRO, LV_TEXT_ALIGN_LEFT);
        v->rows = rows;
        break;
    }
    case SCREEN_TODO_PROGRESS:
        v->cap[0] = ui_label_create(v->root, 0, 0, w->w, "COMPLETED",
                                    t->text_muted, UI_FONT_MICRO,
                                    LV_TEXT_ALIGN_LEFT);
        v->val[0] = ui_label_create(v->root, 0, 9, w->w, "0 / 0", t->text,
                                    UI_FONT_TITLE, LV_TEXT_ALIGN_LEFT);
        v->val[1] = ui_label_create(v->root, 0, 12, w->w, "0%", t->accent,
                                    UI_FONT_LABEL, LV_TEXT_ALIGN_RIGHT);
        ui_bar_create(&v->bar, v->root, 0, w->h - 10, w->w, 6);
        break;
    case SCREEN_TODO_LIST: {
        int row_h = 46;
        int rows = w->h / row_h;
        if (rows > 6)
            rows = 6;
        if (rows < 1)
            rows = 1;
        for (int i = 0; i < rows; i++) {
            int y = i * row_h;
            lv_obj_t *mark = lv_obj_create(v->root);
            lv_obj_remove_flag(mark, LV_OBJ_FLAG_SCROLLABLE);
            lv_obj_set_pos(mark, 0, y + 9);
            lv_obj_set_size(mark, 2, 16);
            lv_obj_set_style_radius(mark, 1, 0);
            lv_obj_set_style_border_width(mark, 0, 0);
            lv_obj_set_style_pad_all(mark, 0, 0);
            lv_obj_set_style_bg_opa(mark, LV_OPA_COVER, 0);
            lv_obj_set_style_bg_color(mark, lv_color_hex(t->warn), 0);
            v->extra[v->nextra++] = mark;
            lv_obj_t *box = lv_obj_create(v->root);
            lv_obj_remove_flag(box, LV_OBJ_FLAG_SCROLLABLE);
            lv_obj_set_pos(box, 8, y + 9);
            lv_obj_set_size(box, 14, 14);
            lv_obj_set_style_radius(box, LV_RADIUS_CIRCLE, 0);
            lv_obj_set_style_bg_opa(box, LV_OPA_TRANSP, 0);
            lv_obj_set_style_border_width(box, 1, 0);
            lv_obj_set_style_border_color(box, lv_color_hex(t->text_muted), 0);
            lv_obj_set_style_pad_all(box, 0, 0);
            v->extra[v->nextra++] = box;
            v->extra[v->nextra++] =
                ui_label_create(v->root, 28, y + 5, w->w - 32, "--", t->text,
                                UI_FONT_LABEL, LV_TEXT_ALIGN_LEFT);
            lv_label_set_long_mode(v->extra[v->nextra - 1],
                                   LV_LABEL_LONG_MODE_DOTS);
            lv_obj_set_height(v->extra[v->nextra - 1], 16);
            v->extra[v->nextra++] =
                ui_label_create(v->root, 28, y + 24, 62, "", t->text_muted,
                                UI_FONT_MICRO, LV_TEXT_ALIGN_LEFT);
            v->extra[v->nextra++] =
                ui_label_create(v->root, w->w - 44, y + 24, 40, "", t->warn,
                                UI_FONT_MICRO, LV_TEXT_ALIGN_RIGHT);
            lv_obj_t *div = lv_obj_create(v->root);
            lv_obj_remove_flag(div, LV_OBJ_FLAG_SCROLLABLE);
            lv_obj_set_pos(div, 28, y + row_h - 1);
            lv_obj_set_size(div, w->w - 28, 1);
            lv_obj_set_style_bg_color(div, lv_color_hex(t->border), 0);
            lv_obj_set_style_bg_opa(div, LV_OPA_COVER, 0);
            lv_obj_set_style_border_width(div, 0, 0);
            lv_obj_set_style_pad_all(div, 0, 0);
            v->extra[v->nextra++] = div;
        }
        v->extra[v->nextra++] =
            ui_label_create(v->root, 0, w->h / 2 - 14, w->w, "NO TASKS",
                            t->text_secondary, UI_FONT_LABEL,
                            LV_TEXT_ALIGN_CENTER);
        v->extra[v->nextra++] =
            ui_label_create(v->root, 0, w->h / 2 + 3, w->w, "NOTHING TO DO",
                            t->text_muted, UI_FONT_MICRO,
                            LV_TEXT_ALIGN_CENTER);
        v->extra[v->nextra++] =
            ui_label_create(v->root, 0, rows * row_h, w->w, "",
                            t->text_muted, UI_FONT_MICRO, LV_TEXT_ALIGN_LEFT);
        v->rows = rows;
        break;
    }
    case SCREEN_HORIZON: {
        int size = w->w < w->h ? w->w : w->h;
        ui_attitude_create(&v->attitude, v->root, (w->w - size) / 2,
                           (w->h - size) / 2, size);
        break;
    }
    case SCREEN_EULER: {
        int top = caption[0] ? 12 : 0;
        if (caption[0])
            v->cap[0] = ui_label_create(v->root, 0, 0, w->w, caption,
                                        t->text_muted, UI_FONT_MICRO,
                                        LV_TEXT_ALIGN_LEFT);
        static const char *const names[3] = {"ROLL", "PITCH", "YAW REL"};
        int cw = w->w / 3;
        for (int i = 0; i < 3; i++) {
            v->extra[v->nextra++] =
                ui_label_create(v->root, i * cw, top + 3, cw, names[i],
                                t->text_muted, UI_FONT_MICRO,
                                LV_TEXT_ALIGN_CENTER);
            v->extra[v->nextra++] =
                ui_label_create(v->root, i * cw, top + 19, cw, "--",
                                t->text, UI_FONT_LABEL, LV_TEXT_ALIGN_CENTER);
        }
        break;
    }
    case SCREEN_SENSOR_AXES: {
        v->cap[0] = ui_label_create(v->root, 0, 2, w->w, "", t->text_muted,
                                    UI_FONT_MICRO, LV_TEXT_ALIGN_LEFT);
        static const char *const axis[3] = {"X", "Y", "Z"};
        for (int i = 0; i < 3; i++) {
            int y = 15 + i * 15;
            v->extra[v->nextra++] =
                ui_label_create(v->root, 4, y + 2, 16, axis[i],
                                t->text_muted, UI_FONT_MICRO,
                                LV_TEXT_ALIGN_LEFT);
            v->extra[v->nextra++] =
                ui_label_create(v->root, 26, y, w->w - 30, "--", t->text,
                                UI_FONT_LABEL, LV_TEXT_ALIGN_RIGHT);
        }
        break;
    }
    case SCREEN_IMU_STATUS: {
        int half = w->w / 2;
        v->extra[v->nextra++] =
            ui_label_create(v->root, 0, 2, half, "TEMP --", t->text,
                            UI_FONT_MICRO, LV_TEXT_ALIGN_LEFT);
        v->extra[v->nextra++] =
            ui_label_create(v->root, half, 2, w->w - half - 4, "RATE --",
                            t->text_secondary, UI_FONT_MICRO,
                            LV_TEXT_ALIGN_RIGHT);
        v->extra[v->nextra++] =
            ui_label_create(v->root, 0, 18, half, "CAL --",
                            t->text_muted, UI_FONT_MICRO, LV_TEXT_ALIGN_LEFT);
        v->extra[v->nextra++] =
            ui_label_create(v->root, half, 18, w->w - half - 4,
                            "AGE --", t->text_muted, UI_FONT_MICRO,
                            LV_TEXT_ALIGN_RIGHT);
        break;
    }
    /* ------------------------------------------------ calendar components */
    case SCREEN_CAL_HEADER: {
        /* Month and year are stacked: a 20 px month does not leave room for
         * the year on one 112 px line, and the panel has no font scaling. */
        int y = (w->h - 32) / 2;
        if (y < 0)
            y = 0;
        v->val[0] = ui_label_create(v->root, 0, y, w->w, "--", t->text,
                                    UI_FONT_TITLE, LV_TEXT_ALIGN_LEFT);
        lv_obj_set_style_text_letter_space(v->val[0], 1, 0);
        v->val[1] = ui_label_create(v->root, 0, y + 17, w->w, "--",
                                    t->text_muted, UI_FONT_MICRO,
                                    LV_TEXT_ALIGN_LEFT);
        break;
    }
    case SCREEN_CAL_NAV: {
        int bw = 16;
        v->val[0] = ui_label_create(v->root, 0, (w->h - 14) / 2, bw, "<",
                                    t->text_muted, UI_FONT_LABEL,
                                    LV_TEXT_ALIGN_CENTER);
        v->val[1] = ui_label_create(v->root, w->w - bw, (w->h - 14) / 2, bw,
                                    ">", t->accent, UI_FONT_LABEL,
                                    LV_TEXT_ALIGN_CENTER);
        break;
    }
    case SCREEN_CAL_WEEKDAYS: {
        static const char *const wd[7] = {"S", "M", "T", "W",
                                          "T", "F", "S"};
        int cw = w->w / 7;
        for (int i = 0; i < 7; i++)
            v->extra[v->nextra++] =
                ui_label_create(v->root, i * cw, 0, cw, wd[i], t->text_muted,
                                UI_FONT_MICRO, LV_TEXT_ALIGN_CENTER);
        break;
    }
    case SCREEN_CAL_GRID: {
        /* 42 day labels, each with three event dots underneath.  Nothing is
         * created or destroyed on update, so month switching stays cheap. */
        int cw = w->w / 7;
        int row_h = w->h / 6;
        if (row_h < 12)
            row_h = 12;
        for (int i = 0; i < 42; i++) {
            int row = i / 7, col = i % 7;
            v->extra[v->nextra++] =
                ui_label_create(v->root, col * cw, row * row_h, cw, "",
                                t->text, UI_FONT_MICRO,
                                LV_TEXT_ALIGN_CENTER);
        }
        for (int i = 0; i < 42; i++) {
            int row = i / 7, col = i % 7;
            for (int k = 0; k < 3; k++) {
                lv_obj_t *dot = make_dot(v->root, t->accent, 2);
                lv_obj_set_pos(dot, col * cw + cw / 2 - 4 + k * 3,
                               row * row_h + row_h - 5);
                v->extra[v->nextra++] = dot;
            }
        }
        v->grid_dots = 3;
        v->grid_header = 0;
        break;
    }
    case SCREEN_CAL_DATE_CELL: {
        v->val[0] = ui_label_create(v->root, 0, 0, w->w, "--", t->bg,
                                    UI_FONT_MICRO, LV_TEXT_ALIGN_CENTER);
        int base = v->nextra;
        for (int k = 0; k < 3; k++) {
            lv_obj_t *dot = make_dot(v->root, t->accent, 2);
            lv_obj_set_pos(dot, w->w / 2 - 4 + k * 3, w->h - 4);
            v->extra[v->nextra++] = dot;
        }
        v->rows = base;
        break;
    }
    case SCREEN_CAL_SELECTED:
        v->val[0] = ui_label_create(v->root, 0, (w->h - 12) / 2, w->w, "--",
                                    t->text_secondary, UI_FONT_MICRO,
                                    LV_TEXT_ALIGN_LEFT);
        lv_obj_set_style_text_letter_space(v->val[0], 1, 0);
        break;
    case SCREEN_CAL_AGENDA: {
        int rows = w->h / 52;
        if (rows > 5)
            rows = 5;
        if (rows < 1)
            rows = 1;
        for (int i = 0; i < rows; i++) {
            int y = i * 52;
            v->extra[v->nextra++] =
                ui_label_create(v->root, 0, y + 3, 36, "--:--",
                                t->text_secondary, UI_FONT_MICRO,
                                LV_TEXT_ALIGN_LEFT);
            lv_obj_t *line = lv_obj_create(v->root);
            lv_obj_remove_flag(line, LV_OBJ_FLAG_SCROLLABLE);
            lv_obj_set_pos(line, 40, y + 8);
            lv_obj_set_size(line, 1, 34);
            lv_obj_set_style_bg_color(line, lv_color_hex(t->border), 0);
            lv_obj_set_style_bg_opa(line, LV_OPA_COVER, 0);
            lv_obj_set_style_border_width(line, 0, 0);
            lv_obj_set_style_pad_all(line, 0, 0);
            v->extra[v->nextra++] = line;
            lv_obj_t *dot = make_dot(v->root, t->accent, 5);
            lv_obj_set_pos(dot, 38, y + 10);
            v->extra[v->nextra++] = dot;
            v->extra[v->nextra++] =
                ui_label_create(v->root, 48, y + 2, w->w - 50, "--", t->text,
                                UI_FONT_LABEL, LV_TEXT_ALIGN_LEFT);
            lv_label_set_long_mode(v->extra[v->nextra - 1],
                                   LV_LABEL_LONG_MODE_DOTS);
            lv_obj_set_height(v->extra[v->nextra - 1], 15);
            v->extra[v->nextra++] =
                ui_label_create(v->root, 48, y + 17, w->w - 50, "",
                                t->text_muted, UI_FONT_MICRO,
                                LV_TEXT_ALIGN_LEFT);
            lv_label_set_long_mode(v->extra[v->nextra - 1],
                                   LV_LABEL_LONG_MODE_DOTS);
        }
        v->rows = rows;
        break;
    }
    case SCREEN_CAL_EVENT: {
        v->extra[v->nextra++] =
            ui_label_create(v->root, 0, 2, 36, "--:--", t->text_secondary,
                            UI_FONT_MICRO, LV_TEXT_ALIGN_LEFT);
        lv_obj_t *dot = make_dot(v->root, t->accent, 5);
        lv_obj_set_pos(dot, 38, 3);
        v->extra[v->nextra++] = dot;
        v->extra[v->nextra++] =
            ui_label_create(v->root, 46, 1, w->w - 46, "--", t->text,
                            UI_FONT_LABEL, LV_TEXT_ALIGN_LEFT);
        lv_label_set_long_mode(v->extra[v->nextra - 1],
                               LV_LABEL_LONG_MODE_DOTS);
        lv_obj_set_height(v->extra[v->nextra - 1], 15);
        v->extra[v->nextra++] =
            ui_label_create(v->root, 46, 15, w->w - 46, "", t->text_muted,
                            UI_FONT_MICRO, LV_TEXT_ALIGN_LEFT);
        lv_label_set_long_mode(v->extra[v->nextra - 1],
                               LV_LABEL_LONG_MODE_DOTS);
        break;
    }
    case SCREEN_CAL_EMPTY: {
        int cx = w->w / 2;
        lv_obj_t *box = lv_obj_create(v->root);
        lv_obj_remove_flag(box, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_pos(box, cx - 9, 4);
        lv_obj_set_size(box, 18, 16);
        lv_obj_set_style_bg_opa(box, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(box, 1, 0);
        lv_obj_set_style_border_color(box, lv_color_hex(t->text_muted), 0);
        lv_obj_set_style_radius(box, 2, 0);
        lv_obj_set_style_pad_all(box, 0, 0);
        v->extra[v->nextra++] = box;
        for (int i = 0; i < 2; i++) {
            lv_obj_t *tick = lv_obj_create(v->root);
            lv_obj_remove_flag(tick, LV_OBJ_FLAG_SCROLLABLE);
            lv_obj_set_pos(tick, cx - 5 + i * 8, 2);
            lv_obj_set_size(tick, 2, 4);
            lv_obj_set_style_bg_color(tick, lv_color_hex(t->text_muted), 0);
            lv_obj_set_style_bg_opa(tick, LV_OPA_COVER, 0);
            lv_obj_set_style_border_width(tick, 0, 0);
            lv_obj_set_style_pad_all(tick, 0, 0);
            v->extra[v->nextra++] = tick;
        }
        v->val[0] = ui_label_create(v->root, 0, 26, w->w, "NO EVENTS TODAY",
                                    t->text_secondary, UI_FONT_MICRO,
                                    LV_TEXT_ALIGN_CENTER);
        v->val[1] = ui_label_create(v->root, 0, 40, w->w, "SELECTED DATE IS FREE",
                                    t->text_muted, UI_FONT_MICRO,
                                    LV_TEXT_ALIGN_CENTER);
        break;
    }
    /* ------------------------------------------------- weather components */
    case SCREEN_WEATHER_ICON: {
        int size = w->w < w->h ? w->w : w->h;
        ui_weather_icon_create(&v->icon, v->root, (w->w - size) / 2,
                               (w->h - size) / 2, size);
        break;
    }
    case SCREEN_TEMP_HERO: {
        v->val[0] = ui_label_create(v->root, 0, 0, w->w, "--\xC2\xB0",
                                    t->text, UI_FONT_CLOCK,
                                    LV_TEXT_ALIGN_CENTER);
        v->val[1] = ui_label_create(v->root, 0, w->h - 14, w->w, "--",
                                    t->text_secondary, UI_FONT_MICRO,
                                    LV_TEXT_ALIGN_CENTER);
        lv_label_set_long_mode(v->val[1], LV_LABEL_LONG_MODE_DOTS);
        break;
    }
    case SCREEN_FEELS:
        v->val[0] = ui_label_create(v->root, 0, 0, w->w, "FEELS LIKE --",
                                    t->text_muted, UI_FONT_MICRO,
                                    LV_TEXT_ALIGN_CENTER);
        lv_label_set_long_mode(v->val[0], LV_LABEL_LONG_MODE_DOTS);
        break;
    case SCREEN_WEATHER_STATUS:
        v->val[0] = ui_label_create(v->root, 0, 0, w->w, "--", t->text_muted,
                                    UI_FONT_MICRO, LV_TEXT_ALIGN_LEFT);
        lv_label_set_long_mode(v->val[0], LV_LABEL_LONG_MODE_DOTS);
        break;
    default:
        break;
    }
    if (w->type == SCREEN_TEXT && w->color != SCREEN_COLOR_AUTO)
        ui_label_set_color(v->val[0], role_color(w->color, t->text));
    return v;
}

static void populate(ScreenRender *r, const ScreenDoc *doc)
{
    /* The root screen survives rebuilds (the Studio reuses it when the theme
     * changes), so its background is re-applied from the current theme here
     * rather than only in ui_screen_create(). */
    const EchoUiTheme *th = ui_theme();
    lv_obj_set_style_bg_color(r->screen, lv_color_hex(th->bg), 0);
    lv_obj_set_style_bg_opa(r->screen, LV_OPA_COVER, 0);
    int order[SCREEN_MAX_WIDGETS];
    for (int i = 0; i < doc->count; i++)
        order[i] = i;
    for (int i = 0; i < doc->count; i++) {
        for (int j = i + 1; j < doc->count; j++) {
            const ScreenWidget *a = &doc->widgets[order[i]];
            const ScreenWidget *b = &doc->widgets[order[j]];
            if (b->z < a->z) {
                int tmp = order[i];
                order[i] = order[j];
                order[j] = tmp;
            }
        }
    }
    for (int i = 0; i < doc->count; i++)
        make_widget(r, &doc->widgets[order[i]]);
}

ScreenRender *screen_render_create_on(lv_obj_t *screen, const ScreenDoc *doc)
{
    if (!doc || doc->count <= 0)
        return NULL;
    ScreenRender *r = calloc(1, sizeof(*r));
    if (!r)
        return NULL;
    r->screen = screen ? screen : ui_screen_create();
    populate(r, doc);
    return r;
}

ScreenRender *screen_render_create(const ScreenDoc *doc)
{
    return screen_render_create_on(NULL, doc);
}

int screen_render_rebuild(ScreenRender *r, const ScreenDoc *doc)
{
    if (!r || !doc || doc->count <= 0)
        return -1;
    lv_obj_clean(r->screen);
    r->count = 0;
    memset(r->views, 0, sizeof(r->views));
    populate(r, doc);
    lv_obj_invalidate(r->screen);
    return 0;
}

void screen_render_destroy(ScreenRender *r)
{
    if (!r)
        return;
    if (r->screen)
        lv_obj_delete(r->screen);
    free(r);
}

lv_obj_t *screen_render_screen(const ScreenRender *r)
{
    return r ? r->screen : NULL;
}

static void update_system(ScreenView *v, const DashboardSnapshot *s,
                          const ScreenWidget *w, int is_ram)
{
    const EchoUiTheme *t = ui_theme();
    char buf[64];
    if (!is_ram) {
        int pct = s->cpu_valid ? (int)(s->cpu_percent + 0.5) : 0;
        if (s->cpu_valid) {
            snprintf(buf, sizeof(buf), "%d%%", pct);
            ui_label_set(v->val[0], buf);
            ui_label_set_color(v->val[0], t->text);
            segbar_set(v, pct, level_color(pct));
        } else {
            ui_label_set(v->val[0], "--");
            ui_label_set_color(v->val[0], t->text_muted);
            segbar_set(v, 0, t->disabled);
        }
    } else {
        if (s->ram_valid) {
            snprintf(buf, sizeof(buf), "%d%%", s->ram_percent);
            ui_label_set(v->val[0], buf);
            ui_label_set_color(v->val[0], t->text);
            segbar_set(v, s->ram_percent, level_color(s->ram_percent));
            snprintf(buf, sizeof(buf), "%s / %s", s->ram_used,
                     s->ram_total[0] ? s->ram_total : "?");
            ui_label_set(v->note, buf);
        } else {
            ui_label_set(v->val[0], "--");
            ui_label_set_color(v->val[0], t->text_muted);
            ui_label_set(v->note, "NO DATA");
            segbar_set(v, 0, t->disabled);
        }
    }
    (void)w;
}

static void update_metric(ScreenView *v, const DashboardSnapshot *s,
                          int stale)
{
    const EchoUiTheme *t = ui_theme();
    const char *binding = effective_binding(v);
    char buf[64];
    if (v->type == SCREEN_TEXT && !binding[0]) {
        /* A Text widget with no binding is static caption text, not a data
         * source with an offline state. */
        if (v->val[0]) {
            ui_label_set(v->val[0], v->caption[0] ? v->caption : "--");
            ui_label_set_color(v->val[0],
                               role_color(v->color_role, t->text));
        }
        return;
    }
    ScreenMeasure m;
    int numeric = resolve_measure(binding, s, &m);
    int valid = 0;
    double shown = 0.0;
    char unit[SCREEN_UNIT_MAX] = "";
    if (numeric) {
        valid = m.valid;
        shown = convert_measure(&m, v, unit, sizeof(unit));
        if (!valid) {
            snprintf(buf, sizeof(buf), "%s", offline_text(v));
        } else {
            int p = v->precision >= 0 ? v->precision
                                      : default_precision(binding);
            char tmp[48];
            snprintf(tmp, sizeof(tmp), "%.*f%s", p, shown, unit);
            snprintf(buf, sizeof(buf), stale ? "~%s" : "%s", tmp);
        }
    } else {
        resolve_text(binding, s, buf, sizeof(buf));
        valid = binding_has_data(binding, s);
        if (!valid) {
            snprintf(buf, sizeof(buf), "%s", offline_text(v));
        } else if (stale) {
            char tmp[64];
            snprintf(tmp, sizeof(tmp), "~%s", buf);
            snprintf(buf, sizeof(buf), "%s", tmp);
        }
    }
    if (v->val[0]) {
        ui_label_set(v->val[0], buf);
        ui_label_set_color(v->val[0],
                           data_color(v, valid, shown, stale, t->text));
    }
    if (v->type == SCREEN_SEGBAR) {
        int pct = 0;
        if (valid) {
            if (!strcmp(binding, "cpu"))
                pct = (int)(s->cpu_percent + 0.5);
            else if (!strcmp(binding, "ram"))
                pct = s->ram_percent;
            else if (!strcmp(binding, "battery"))
                pct = s->battery.capacity;
        }
        uint32_t c = data_color(v, valid, shown, stale, level_color(pct));
        if (!valid)
            c = t->disabled;
        segbar_set(v, pct, c);
    }
}

static void update_weather_hero(ScreenView *v, const DashboardSnapshot *s,
                                int stale)
{
    const EchoUiTheme *t = ui_theme();
    const EchoWeatherInfo *wx = &s->weather;
    int valid = wx->valid;
    char buf[48];

    if (valid && wx->temperature[0]) {
        char *end = NULL;
        double value = strtod(wx->temperature, &end);
        if (end != wx->temperature) {
            int source_f = strchr(wx->temperature, 'F') != NULL;
            int want_f = v->unit[0] &&
                         (v->unit[0] == 'F' || v->unit[0] == 'f');
            if (want_f && !source_f)
                value = value * 9.0 / 5.0 + 32.0;
            int p = v->precision >= 0 ? v->precision : 0;
            snprintf(buf, sizeof(buf), "%.*f\xC2\xB0", p, value);
        } else {
            snprintf(buf, sizeof(buf), "%s", wx->temperature);
        }
    } else {
        snprintf(buf, sizeof(buf), "%s", offline_text(v));
    }
    ui_label_set(v->val[0], buf);
    ui_label_set_color(v->val[0],
                       !valid ? t->offline : stale ? t->warn : t->text);

    if (valid && wx->description[0]) {
        size_t n = 0;
        for (const char *p = wx->description;
             *p && n < sizeof(buf) - 1; p++)
            buf[n++] = (char)(*p >= 'a' && *p <= 'z' ? *p - 32 : *p);
        buf[n] = 0;
    } else {
        snprintf(buf, sizeof(buf), "NO DATA");
    }
    ui_label_set(v->val[1], buf);
    ui_label_set_color(v->val[1], valid ? t->text_secondary : t->offline);

    if (v->val[2]) {
        ui_label_set(v->val[2], valid ? wx->feels : "");
        ui_label_set_color(v->val[2],
                           valid ? t->text_muted : t->offline);
    }
    if (v->val[3]) {
        /* The place is only meaningful alongside a valid reading; showing it
         * under a "--" hero would imply data we do not have. */
        ui_label_set(v->val[3], valid && wx->place[0] ? wx->place : "");
        ui_label_set_color(v->val[3], t->text_muted);
    }
    ui_weather_icon_set(&v->icon, wx->description, valid);
}

/* ------------------------------------------------- Phase 3 page widgets */

static void show_obj(lv_obj_t *o, int show)
{
    if (!o)
        return;
    if (show)
        lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
    else
        lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
}

static int parse_percent(const char *s)
{
    int v = 0;
    if (!s || sscanf(s, "%d", &v) != 1)
        return -1;
    return clampi(v, 0, 100);
}

static void fmt_angle(char *buf, size_t n, double v)
{
    if (fabs(v) >= 99.95)
        snprintf(buf, n, "%+.0f\xC2\xB0", v);
    else
        snprintf(buf, n, "%+.1f\xC2\xB0", v);
}

static int days_in_month(int year, int month)
{
    static const int days[12] = {31, 28, 31, 30, 31, 30,
                                 31, 31, 30, 31, 30, 31};
    if (month < 1 || month > 12)
        return 30;
    if (month == 2 && (year % 4 == 0) &&
        (year % 100 != 0 || year % 400 == 0))
        return 29;
    return days[month - 1];
}

/* 0 = Sunday.  Zeller's congruence works for the Gregorian dates the
 * device clock reports and needs no locale or timezone conversion. */
static int first_weekday(int year, int month)
{
    int y = year, m = month;
    if (m < 3) {
        m += 12;
        y--;
    }
    int k = y % 100, j = y / 100;
    int h = (1 + (13 * (m + 1)) / 5 + k + k / 4 + j / 4 + 5 * j) % 7;
    return (h + 6) % 7;
}

static void update_weather_card(ScreenView *v, const DashboardSnapshot *s,
                                int stale)
{
    const EchoUiTheme *t = ui_theme();
    const EchoWeatherInfo *wx = &s->weather;
    const char *b = effective_binding(v);
    const char *value = "--", *sub = "";
    int pct = -1;
    uint32_t color = t->text;
    int valid = wx->valid;
    char tmp[32];
    char wind_val[16] = "--";
    char wind_sub[24] = "";

    if (!strcmp(b, "weather_humidity") || !strcmp(b, "weather_hum")) {
        value = wx->humidity;
        pct = parse_percent(wx->humidity);
    } else if (!strcmp(b, "weather_rain")) {
        value = wx->rain;
        pct = parse_percent(wx->rain);
    } else if (!strcmp(b, "weather_uv")) {
        value = wx->uv;
        sub = wx->uv_label;
        double u = atof(wx->uv);
        if (u >= 8.0)
            color = t->error;
        else if (u >= 6.0)
            color = t->warn;
    } else if (!strcmp(b, "weather_aqi")) {
        value = wx->aqi;
        sub = wx->aqi_label;
        int a = atoi(wx->aqi);
        if (a > 100)
            color = t->error;
        else if (a > 50)
            color = t->warn;
    } else if (!strcmp(b, "weather_wind")) {
        /* A 65 px card cannot show "13.7 km/h NW" at 16 px: keep the
         * numeric speed on the value line and the unit/direction below. */
        const char *sp = strchr(wx->wind, ' ');
        if (sp && sp > wx->wind) {
            snprintf(wind_val, sizeof(wind_val), "%.*s",
                     (int)(sp - wx->wind), wx->wind);
            snprintf(wind_sub, sizeof(wind_sub), "%s", sp + 1);
            value = wind_val;
            sub = wind_sub;
        } else {
            value = wx->wind;
        }
    } else if (!strcmp(b, "weather_pressure")) {
        /* Same split as wind: "1013 hPa" does not fit one 65 px line. */
        const char *sp = strchr(wx->pressure, ' ');
        if (sp && sp > wx->pressure) {
            snprintf(wind_val, sizeof(wind_val), "%.*s",
                     (int)(sp - wx->pressure), wx->pressure);
            snprintf(wind_sub, sizeof(wind_sub), "%s", sp + 1);
            value = wind_val;
            sub = wind_sub;
        } else {
            value = wx->pressure;
        }
    } else if (!strcmp(b, "weather_pop")) {
        value = wx->pop;
        pct = parse_percent(wx->pop);
    } else if (!strcmp(b, "weather_high")) {
        value = wx->high;
    } else if (!strcmp(b, "weather_low")) {
        value = wx->low;
    } else if (!strcmp(b, "weather_temp_hero")) {
        value = wx->temp_hero;
    } else if (!strcmp(b, "weather_feels")) {
        value = wx->feels;
    } else {
        resolve_text(b, s, tmp, sizeof(tmp));
        value = tmp;
        valid = binding_has_data(b, s);
    }
    if (!valid) {
        value = offline_text(v);
        sub = "";
        pct = -1;
        color = t->offline;
    } else if (stale) {
        color = t->warn;
    } else if (v->color_role != SCREEN_COLOR_AUTO) {
        color = role_color(v->color_role, t->text);
    }
    ui_label_set(v->val[0], value);
    ui_label_set_color(v->val[0], color);
    ui_label_set(v->val[1], sub);
    ui_label_set_color(v->val[1],
                       color == t->text ? t->text_muted : color);
    if (v->h >= 20 && v->bar.track) {
        if (pct >= 0)
            ui_bar_set(&v->bar, pct, valid ? t->accent : t->disabled);
        else
            ui_bar_set(&v->bar, 0, t->disabled);
    }
}

static void update_forecast(ScreenView *v, const DashboardSnapshot *s)
{
    const EchoUiTheme *t = ui_theme();
    const EchoWeatherInfo *wx = &s->weather;
    int n = wx->valid ? wx->forecast_count : 0;
    if (n > 4)
        n = 4;
    for (int i = 0; i < 4; i++) {
        int idx = i * 3;
        int have = i < n;
        ui_label_set(v->extra[idx], have ? wx->forecast[i].day : "--");
        ui_label_set_color(v->extra[idx],
                           have ? t->text_secondary : t->offline);
        ui_label_set(v->extra[idx + 1], have ? wx->forecast[i].tmax : "--");
        ui_label_set_color(v->extra[idx + 1], have ? t->text : t->offline);
        ui_label_set(v->extra[idx + 2], have ? wx->forecast[i].tmin : "--");
        ui_label_set_color(v->extra[idx + 2],
                           have ? t->text_muted : t->offline);
        ui_weather_icon_set(&v->icons[i],
                            have ? wx->forecast[i].desc : "", have);
    }
}

/* Shared renderer for the legacy month grid (weekday header baked in) and
 * the Phase 4 Calendar Grid (weekday header is its own widget).  Both read
 * the month pinned in calendar.view, so switching months changes the grid
 * without touching the document. */
static void draw_month_grid(ScreenView *v, const DashboardSnapshot *s)
{
    const EchoUiTheme *t = ui_theme();
    int year = s->calendar.view_year ? s->calendar.view_year : s->date_year;
    int month = s->calendar.view_month ? s->calendar.view_month
                                       : s->date_month;
    int today = s->date_day;
    int sel = s->calendar.selected_day;
    if (year <= 0 || month < 1)
        return;
    uint64_t sig = (uint64_t)year * 10000ULL + (uint64_t)month * 100ULL +
                   (uint64_t)today;
    sig = sig * 131ULL + (uint64_t)sel;
    for (int d = 1; d <= 31; d++)
        sig = sig * 131ULL + s->calendar.day_events[d];
    if (v->last_sig == sig && v->nextra > 0)
        return;
    v->last_sig = sig;

    int dim = days_in_month(year, month);
    int prev_m = month == 1 ? 12 : month - 1;
    int prev_y = month == 1 ? year - 1 : year;
    int prev_dim = days_in_month(prev_y, prev_m);
    int first = first_weekday(year, month);
    int header = v->grid_header;
    int row_h = (v->h - header) / 6;
    if (row_h < 12)
        row_h = 12;
    int cw = v->w / 7;
    int label_base = header ? 7 : 0;
    int dot_base = label_base + 42;
    int slots = v->grid_dots > 0 ? v->grid_dots : 1;

    for (int i = 0; i < 42; i++) {
        lv_obj_t *cell = v->extra[label_base + i];
        int day = i - first + 1;
        int in_month = day >= 1 && day <= dim;
        int shown = day;
        if (day < 1)
            shown = prev_dim + day;
        else if (day > dim)
            shown = day - dim;
        char num[8];
        snprintf(num, sizeof(num), "%d", shown);
        ui_label_set(cell, num);
        int is_today = in_month && shown == today;
        int is_sel = in_month && shown == sel;
        int row = i / 7, col = i % 7;
        lv_obj_set_style_border_width(cell, 0, 0);
        if (is_sel || is_today) {
            int size = row_h - 1;
            lv_obj_set_pos(cell, col * cw + (cw - size) / 2,
                           header + row * row_h);
            lv_obj_set_size(cell, size, size);
            lv_obj_set_style_radius(cell, LV_RADIUS_CIRCLE, 0);
            if (is_sel) {
                lv_obj_set_style_bg_color(cell, lv_color_hex(t->accent), 0);
                lv_obj_set_style_bg_opa(cell, LV_OPA_COVER, 0);
                ui_label_set_color(cell, t->bg);
            } else {
                lv_obj_set_style_bg_opa(cell, LV_OPA_TRANSP, 0);
                lv_obj_set_style_border_width(cell, 1, 0);
                lv_obj_set_style_border_color(cell,
                                              lv_color_hex(t->accent), 0);
                ui_label_set_color(cell, t->accent);
            }
        } else {
            lv_obj_set_pos(cell, col * cw, header + row * row_h);
            lv_obj_set_size(cell, cw, row_h - 1);
            lv_obj_set_style_radius(cell, 0, 0);
            lv_obj_set_style_bg_opa(cell, LV_OPA_TRANSP, 0);
            ui_label_set_color(cell, in_month ? t->text : t->text_muted);
        }
        int count = in_month ? s->calendar.day_events[shown] : 0;
        if (count > slots)
            count = slots;
        for (int k = 0; k < slots; k++) {
            lv_obj_t *dot = v->extra[dot_base + i * slots + k];
            int have = k < count;
            show_obj(dot, have);
            if (!have)
                continue;
            int x = col * cw + cw / 2 - (slots * 3) / 2 + k * 3;
            lv_obj_set_pos(dot, x, header + row * row_h + row_h - 5);
            lv_obj_set_style_bg_color(
                dot, lv_color_hex(is_sel ? t->bg : t->accent), 0);
        }
    }
}

static void update_month_grid(ScreenView *v, const DashboardSnapshot *s)
{
    draw_month_grid(v, s);
}

static void update_cal_grid(ScreenView *v, const DashboardSnapshot *s)
{
    draw_month_grid(v, s);
}

static void update_cal_header(ScreenView *v, const DashboardSnapshot *s)
{
    const EchoUiTheme *t = ui_theme();
    char month[24] = "", year[8] = "";
    const char *label = s->calendar.view_month_label;
    if (label[0]) {
        const char *sp = strrchr(label, ' ');
        if (sp && sp != label) {
            size_t n = (size_t)(sp - label);
            if (n >= sizeof(month))
                n = sizeof(month) - 1;
            memcpy(month, label, n);
            month[n] = 0;
            snprintf(year, sizeof(year), "%s", sp + 1);
        } else {
            snprintf(month, sizeof(month), "%s", label);
        }
    }
    if (!month[0])
        snprintf(month, sizeof(month), "%s",
                 s->month_title[0] ? s->month_title : "--");
    if (!year[0])
        snprintf(year, sizeof(year), "%d", s->date_year);
    ui_label_set(v->val[0], month);
    ui_label_set_color(v->val[0], t->text);
    ui_label_set(v->val[1], year);
    ui_label_set_color(v->val[1], t->text_muted);
}

static void update_cal_selected(ScreenView *v, const DashboardSnapshot *s)
{
    const EchoUiTheme *t = ui_theme();
    char buf[SCREEN_CAPTION_MAX];
    resolve_text(effective_binding(v), s, buf, sizeof(buf));
    ui_label_set(v->val[0], buf);
    ui_label_set_color(v->val[0], s->calendar.selected_is_today ? t->accent
                                                                : t->text);
}

static void update_cal_date_cell(ScreenView *v, const DashboardSnapshot *s)
{
    const EchoUiTheme *t = ui_theme();
    char num[8];
    snprintf(num, sizeof(num), "%d", s->calendar.selected_day);
    ui_label_set(v->val[0], num);
    lv_obj_set_style_bg_color(v->val[0], lv_color_hex(t->accent), 0);
    lv_obj_set_style_bg_opa(v->val[0], LV_OPA_COVER, 0);
    lv_obj_set_style_radius(v->val[0], LV_RADIUS_CIRCLE, 0);
    ui_label_set_color(v->val[0], t->bg);
    int count = s->calendar.day_agenda_count[s->calendar.selected_day];
    if (count > 3)
        count = 3;
    for (int k = 0; k < 3; k++) {
        lv_obj_t *dot = v->extra[v->rows + k];
        show_obj(dot, k < count);
        if (k < count)
            lv_obj_set_style_bg_color(dot, lv_color_hex(t->accent), 0);
    }
}

static void update_cal_agenda(ScreenView *v, const DashboardSnapshot *s)
{
    const EchoUiTheme *t = ui_theme();
    const EchoCalendarInfo *cal = &s->calendar;
    int rows = v->rows;
    int n = cal->present ? cal->selected_count : 0;
    for (int i = 0; i < rows; i++) {
        int base = i * 5;
        int have = i < n;
        show_obj(v->extra[base], have);
        show_obj(v->extra[base + 1], have);
        show_obj(v->extra[base + 2], have);
        show_obj(v->extra[base + 3], have);
        if (!have) {
            show_obj(v->extra[base + 4], 0);
            continue;
        }
        const EchoCalItem *it = &cal->selected[i];
        ui_label_set(v->extra[base], it->time);
        ui_label_set_color(v->extra[base], t->text_secondary);
        lv_obj_set_style_bg_color(v->extra[base + 2],
                                  lv_color_hex(i == 0 ? t->accent
                                                      : t->text_muted), 0);
        ui_label_set(v->extra[base + 3], it->title);
        ui_label_set_color(v->extra[base + 3], t->text);
        ui_label_set(v->extra[base + 4], it->note);
        ui_label_set_color(v->extra[base + 4], t->text_muted);
        show_obj(v->extra[base + 4], it->note[0] != 0);
    }
}

static void update_cal_event(ScreenView *v, const DashboardSnapshot *s)
{
    const EchoUiTheme *t = ui_theme();
    const EchoCalendarInfo *cal = &s->calendar;
    int idx = 0;
    const char *b = effective_binding(v);
    if (!strncmp(b, "calendar_event", 14))
        idx = atoi(b + 14) - 1;
    int have = cal->present && idx >= 0 && idx < cal->selected_count;
    show_obj(v->extra[0], have);
    show_obj(v->extra[1], have);
    show_obj(v->extra[2], have);
    show_obj(v->extra[3], have && cal->selected[idx].note[0]);
    if (!have)
        return;
    const EchoCalItem *it = &cal->selected[idx];
    ui_label_set(v->extra[0], it->time);
    ui_label_set_color(v->extra[0], t->text_secondary);
    ui_label_set(v->extra[2], it->title);
    ui_label_set_color(v->extra[2], t->text);
    ui_label_set(v->extra[3], it->note);
}

static void update_cal_empty(ScreenView *v, const DashboardSnapshot *s)
{
    const EchoUiTheme *t = ui_theme();
    const EchoCalendarInfo *cal = &s->calendar;
    int empty = !cal->present || cal->selected_count == 0;
    for (int i = 0; i < 3; i++)
        show_obj(v->extra[i], empty);
    ui_label_set(v->val[0], cal->selected_is_today ? "NO EVENTS TODAY"
                                                   : "NO EVENTS");
    ui_label_set_color(v->val[0], t->text_secondary);
    ui_label_set(v->val[1], cal->present ? "SELECTED DATE IS FREE"
                                          : "LOCAL FILE NOT FOUND");
    ui_label_set_color(v->val[1], t->text_muted);
    show_obj(v->val[0], empty);
    show_obj(v->val[1], empty);
}

static void update_weather_icon_widget(ScreenView *v,
                                       const DashboardSnapshot *s)
{
    const EchoWeatherInfo *wx = &s->weather;
    ui_weather_icon_set(&v->icon, wx->description, wx->valid);
}

static void update_temp_hero(ScreenView *v, const DashboardSnapshot *s,
                             int stale)
{
    const EchoUiTheme *t = ui_theme();
    const EchoWeatherInfo *wx = &s->weather;
    int valid = wx->valid;
    ui_label_set(v->val[0], valid ? wx->temp_hero : offline_text(v));
    ui_label_set_color(v->val[0],
                       !valid ? t->offline : stale ? t->warn : t->text);
    char desc[32] = "";
    if (valid && wx->description[0]) {
        size_t n = 0;
        for (const char *p = wx->description;
             *p && n < sizeof(desc) - 1; p++)
            desc[n++] = (char)(*p >= 'a' && *p <= 'z' ? *p - 32 : *p);
        desc[n] = 0;
    } else {
        snprintf(desc, sizeof(desc), "NO DATA");
    }
    ui_label_set(v->val[1], desc);
    ui_label_set_color(v->val[1],
                       valid ? t->text_secondary : t->offline);
}

static void update_feels(ScreenView *v, const DashboardSnapshot *s,
                         int stale)
{
    const EchoUiTheme *t = ui_theme();
    const EchoWeatherInfo *wx = &s->weather;
    ui_label_set(v->val[0], wx->valid && wx->feels[0] ? wx->feels
                                                      : "FEELS LIKE --");
    ui_label_set_color(v->val[0],
                       !wx->valid ? t->offline : stale ? t->warn
                                                       : t->text_muted);
}

static void update_weather_status(ScreenView *v, const DashboardSnapshot *s)
{
    const EchoUiTheme *t = ui_theme();
    const EchoWeatherInfo *wx = &s->weather;
    char buf[64];
    resolve_text("weather_status", s, buf, sizeof(buf));
    ui_label_set(v->val[0], buf);
    uint32_t color = t->text_muted;
    if (!strcmp(wx->state, "LIVE"))
        color = t->ok;
    else if (!strcmp(wx->state, "STALE"))
        color = t->warn;
    else if (!strcmp(wx->state, "ERROR"))
        color = t->error;
    else if (!strcmp(wx->state, "UNCONFIGURED"))
        color = t->offline;
    ui_label_set_color(v->val[0], color);
}

static void update_event_list(ScreenView *v, const DashboardSnapshot *s)
{
    const EchoUiTheme *t = ui_theme();
    const EchoCalendarInfo *cal = &s->calendar;
    int rows = v->rows;
    int shown = cal->today_count;
    if (shown > rows)
        shown = rows;
    for (int i = 0; i < rows; i++) {
        int base = 1 + i * 4;
        int have = i < shown;
        show_obj(v->extra[base], have);
        show_obj(v->extra[base + 3], have);
        if (have) {
            ui_label_set(v->extra[base + 1], cal->today_time[i]);
            ui_label_set(v->extra[base + 2], cal->today_title[i]);
        }
        show_obj(v->extra[base + 1], have);
        show_obj(v->extra[base + 2], have);
    }
    int empty = 1 + rows * 4;
    show_obj(v->extra[empty], shown == 0);
    show_obj(v->extra[empty + 1], shown == 0);
    if (shown == 0) {
        ui_label_set(v->extra[empty], "NO EVENTS");
        ui_label_set_color(v->extra[empty], t->text_secondary);
        ui_label_set(v->extra[empty + 1],
                     cal->present ? "NOTHING SCHEDULED"
                                  : "LOCAL FILE NOT FOUND");
    }
    lv_obj_t *ov = v->extra[empty + 2];
    if (cal->today_count > rows) {
        char more[24];
        snprintf(more, sizeof(more), "+%d MORE",
                 cal->today_count - rows);
        ui_label_set(ov, more);
        ui_label_set_color(ov, t->text_muted);
        show_obj(ov, 1);
    } else {
        show_obj(ov, 0);
    }
}

static uint64_t todo_signature(const EchoTodoInfo *todo)
{
    uint64_t h = 1469598103934665603ULL;
    h = h * 131 + (uint64_t)todo->count;
    h = h * 131 + (uint64_t)todo->open;
    h = h * 131 + (uint64_t)todo->present;
    for (int i = 0; i < ECHO_TODO_MAX; i++) {
        for (const char *p = todo->text[i]; *p; p++)
            h = (h ^ (unsigned char)*p) * 1099511628211ULL;
        h = h * 131 + (uint64_t)todo->done[i];
        h = h * 131 + (uint64_t)todo->priority[i];
        for (const char *p = todo->due[i]; *p; p++)
            h = (h ^ (unsigned char)*p) * 1099511628211ULL;
    }
    return h;
}

static void update_todo_progress(ScreenView *v, const DashboardSnapshot *s)
{
    const EchoUiTheme *t = ui_theme();
    const EchoTodoInfo *todo = &s->todo;
    int total = todo->count;
    int done = total - todo->open;
    if (done < 0)
        done = 0;
    int pct = total > 0 ? done * 100 / total : 0;
    char buf[32];
    snprintf(buf, sizeof(buf), "%d / %d", done, total);
    ui_label_set(v->val[0], buf);
    ui_label_set_color(v->val[0], t->text);
    snprintf(buf, sizeof(buf), "%d%%", pct);
    ui_label_set(v->val[1], buf);
    ui_label_set_color(v->val[1], total ? t->accent : t->text_muted);
    if (v->bar.track)
        ui_bar_set(&v->bar, pct, total ? t->accent : t->disabled);
}

static void update_todo_list(ScreenView *v, const DashboardSnapshot *s)
{
    const EchoUiTheme *t = ui_theme();
    const EchoTodoInfo *todo = &s->todo;
    uint64_t sig = todo_signature(todo);
    if (v->last_sig == sig && v->nextra > 0)
        return;
    v->last_sig = sig;

    int rows = v->rows;
    int items = todo->count < ECHO_TODO_MAX ? todo->count : ECHO_TODO_MAX;
    int shown = items < rows ? items : rows;
    for (int i = 0; i < rows; i++) {
        int base = i * 6;
        int have = i < shown;
        for (int k = 0; k < 6; k++)
            show_obj(v->extra[base + k], have);
        if (!have)
            continue;
        int done = todo->done[i];
        uint32_t prio = todo->priority[i] == 0 ? t->error
                        : todo->priority[i] == 2 ? t->ok
                                                 : t->warn;
        lv_obj_set_style_bg_color(v->extra[base],
                                  lv_color_hex(done ? t->disabled : prio), 0);
        lv_obj_t *box = v->extra[base + 1];
        if (done) {
            lv_obj_set_style_bg_color(box, lv_color_hex(t->ok), 0);
            lv_obj_set_style_bg_opa(box, LV_OPA_COVER, 0);
            lv_obj_set_style_border_width(box, 0, 0);
        } else {
            lv_obj_set_style_bg_opa(box, LV_OPA_TRANSP, 0);
            lv_obj_set_style_border_width(box, 1, 0);
            lv_obj_set_style_border_color(box,
                                          lv_color_hex(t->text_muted), 0);
        }
        ui_label_set(v->extra[base + 2], todo->text[i]);
        ui_label_set_color(v->extra[base + 2],
                           done ? t->text_muted : t->text);
        lv_obj_set_style_text_decor(
            v->extra[base + 2],
            done ? LV_TEXT_DECOR_STRIKETHROUGH : LV_TEXT_DECOR_NONE, 0);
        char due[16] = "";
        if (todo->due[i][0]) {
            snprintf(due, sizeof(due), "DUE %s", todo->due[i]);
        }
        ui_label_set(v->extra[base + 3], due);
        ui_label_set_color(v->extra[base + 3], t->text_muted);
        const char *plabel = todo->priority[i] == 0 ? "HIGH"
                             : todo->priority[i] == 2 ? "LOW"
                                                      : "MED";
        ui_label_set(v->extra[base + 4], done ? "DONE" : plabel);
        ui_label_set_color(v->extra[base + 4],
                           done ? t->text_muted : prio);
    }
    int empty = rows * 6;
    show_obj(v->extra[empty], shown == 0);
    show_obj(v->extra[empty + 1], shown == 0);
    if (shown == 0) {
        ui_label_set(v->extra[empty], "NO TASKS");
        ui_label_set_color(v->extra[empty], t->text_secondary);
        ui_label_set(v->extra[empty + 1],
                     todo->present ? "NOTHING TO DO"
                                   : "LOCAL FILE NOT FOUND");
    }
    lv_obj_t *ov = v->extra[empty + 2];
    if (todo->count > shown) {
        char more[24];
        snprintf(more, sizeof(more), "+%d MORE", todo->count - shown);
        ui_label_set(ov, more);
        ui_label_set_color(ov, t->text_muted);
        show_obj(ov, 1);
    } else {
        show_obj(ov, 0);
    }
}

static void update_euler(ScreenView *v, const DashboardSnapshot *s)
{
    const EchoUiTheme *t = ui_theme();
    int state = imu_live(s, &(int){0});
    int valid = s->imu_valid && state != 0;
    char buf[24];
    double vals[3] = {s->roll_deg, s->pitch_deg, s->yaw_deg};
    for (int i = 0; i < 3; i++) {
        lv_obj_t *lab = v->extra[i * 2 + 1];
        if (valid) {
            fmt_angle(buf, sizeof(buf), vals[i]);
            ui_label_set(lab, buf);
            ui_label_set_color(lab, state == 2
                                        ? t->warn
                                        : i == 2 ? t->accent : t->text);
        } else {
            ui_label_set(lab, "--");
            ui_label_set_color(lab, t->offline);
        }
    }
}

static void update_sensor_axes(ScreenView *v, const DashboardSnapshot *s)
{
    const EchoUiTheme *t = ui_theme();
    const char *b = effective_binding(v);
    int gyro = strstr(b, "gyro") != NULL || strstr(b, "rps") != NULL;
    char title[SCREEN_CAPTION_MAX + 16];
    snprintf(title, sizeof(title), "%s / %s",
             v->caption[0] ? v->caption
                           : (gyro ? "GYROSCOPE" : "ACCELEROMETER"),
             gyro ? "\xC2\xB0/s" : "g");
    ui_label_set(v->cap[0], title);
    char buf[24];
    for (int i = 0; i < 3; i++) {
        lv_obj_t *lab = v->extra[i * 2 + 1];
        if (!s->imu_valid) {
            ui_label_set(lab, "--");
            ui_label_set_color(lab, t->offline);
            continue;
        }
        if (gyro)
            snprintf(buf, sizeof(buf), "%+.1f",
                     s->gyro_rps[i] * 57.29577951308232);
        else
            snprintf(buf, sizeof(buf), "%+.2f", s->accel_mps2[i] / 9.80665);
        ui_label_set(lab, buf);
        ui_label_set_color(lab, t->text);
    }
}

static void update_imu_status(ScreenView *v, const DashboardSnapshot *s)
{
    const EchoUiTheme *t = ui_theme();
    char buf[40];
    if (!s->imu_valid) {
        ui_label_set(v->extra[0], "TEMP --");
        ui_label_set_color(v->extra[0], t->offline);
        ui_label_set(v->extra[1], "RATE --");
        ui_label_set_color(v->extra[1], t->offline);
        ui_label_set(v->extra[2], "IMU ERROR");
        ui_label_set_color(v->extra[2], t->error);
        ui_label_set(v->extra[3], "");
        return;
    }
    snprintf(buf, sizeof(buf), "TEMP %.1f\xC2\xB0" "C", s->temperature_c);
    ui_label_set(v->extra[0], buf);
    ui_label_set_color(v->extra[0], t->text);
    snprintf(buf, sizeof(buf), "RATE %u Hz", s->imu_rate_hz);
    ui_label_set(v->extra[1], buf);
    ui_label_set_color(v->extra[1], t->text_secondary);
    int cal = s->imu_cal_gyro + s->imu_cal_accel;
    snprintf(buf, sizeof(buf), "CAL %d/2", cal);
    ui_label_set(v->extra[2], buf);
    ui_label_set_color(v->extra[2], cal == 2 ? t->ok : t->warn);
    /* The right-hand column is 63 px wide; millisecond values above 999 would
     * clip the leading "A", so show seconds once the sample is that old. */
    if (s->imu_age_ms < 1000)
        snprintf(buf, sizeof(buf), "AGE %llu ms",
                 (unsigned long long)s->imu_age_ms);
    else if (s->imu_age_ms < 60000)
        snprintf(buf, sizeof(buf), "AGE %.1f s", (double)s->imu_age_ms / 1000.0);
    else
        snprintf(buf, sizeof(buf), "AGE %llu s",
                 (unsigned long long)(s->imu_age_ms / 1000));
    ui_label_set(v->extra[3], buf);
    ui_label_set_color(v->extra[3],
                       s->imu_age_ms > 500 ? t->warn : t->text_muted);
}

static void update_centered_text(ScreenView *v, const DashboardSnapshot *s,
                                 int stale)
{
    const EchoUiTheme *t = ui_theme();
    const char *b = effective_binding(v);
    char buf[64];
    uint32_t color = t->text_secondary;
    const lv_font_t *font = UI_FONT_LABEL;
    if (!b[0]) {
        snprintf(buf, sizeof(buf), "%s", v->caption[0] ? v->caption : "--");
        color = role_color(v->color_role, t->text);
        font = UI_FONT_H1;
    } else {
        resolve_text(b, s, buf, sizeof(buf));
        if (!binding_has_data(b, s))
            color = t->offline;
        else if (stale)
            color = t->warn;
        else if (v->color_role != SCREEN_COLOR_AUTO)
            color = role_color(v->color_role, t->text_secondary);
        else if (!strcmp(b, "month_title"))
            color = t->text;
        else if (!strcmp(b, "date_long"))
            color = t->text_muted;
        if (!strcmp(b, "month_title"))
            font = UI_FONT_BODY;
        else if (!strcmp(b, "weekday_long") || !strcmp(b, "date_long"))
            font = UI_FONT_MICRO;
    }
    ui_label_set(v->val[0], buf);
    ui_label_set_color(v->val[0], color);
    ui_label_set_font(v->val[0], font);
}

static void update_digital_clock(ScreenView *v, const DashboardSnapshot *s,
                                 int stale)
{
    const EchoUiTheme *t = ui_theme();
    const char *b = effective_binding(v);
    int has_sec = !strcmp(b, "clock_s") || !strcmp(b, "clock_hms");
    char main_buf[16] = "--:--";
    char sec_buf[12] = "";
    int valid = s->clock_hm[0] && strcmp(s->clock_hm, "--:--") != 0;
    if (s->clock_hm[0]) {
        /* Montserrat 48 cannot fit "09:41" in 142 px, and "3:04 PM" is far
         * wider still.  Drop the leading zero and keep the 12h suffix on
         * the seconds line, where it belongs. */
        char hm_buf[16];
        snprintf(hm_buf, sizeof(hm_buf), "%s", s->clock_hm);
        char *suffix = strchr(hm_buf, ' ');
        if (suffix)
            *suffix = 0;
        const char *hm = hm_buf;
        if (hm[0] == '0' && hm[1] >= '0' && hm[1] <= '9')
            hm++;
        snprintf(main_buf, sizeof(main_buf), "%s", hm);
    }
    if (has_sec && s->clock_hms[0] &&
        strcmp(s->clock_hms, "--:--:--") != 0) {
        const char *colon = strrchr(s->clock_hms, ':');
        if (colon && colon[1]) {
            if (strlen(colon + 1) <= 2)
                snprintf(sec_buf, sizeof(sec_buf), "%s SEC", colon + 1);
            else
                snprintf(sec_buf, sizeof(sec_buf), "%s", colon + 1);
        }
    } else {
        has_sec = 0;
    }
    uint32_t color = valid ? (stale ? t->warn : t->text) : t->offline;
    ui_label_set(v->val[0], valid ? main_buf : offline_text(v));
    ui_label_set_color(v->val[0], color);
    if (v->val[1]) {
        ui_label_set(v->val[1], valid ? sec_buf : "");
        ui_label_set_color(v->val[1], stale ? t->warn : t->accent);
        show_obj(v->val[1], has_sec && valid);
    }
}

static void update_analog_clock(ScreenView *v, const DashboardSnapshot *s)
{
    int h = 0, m = 0, sec = 0;
    int valid = s->clock_hms[0] &&
                sscanf(s->clock_hms, "%d:%d:%d", &h, &m, &sec) == 3;
    ui_analog_clock_set(&v->analog, h % 12, m, sec, valid);
}

static void update_horizon(ScreenView *v, const DashboardSnapshot *s)
{
    int stale = 0;
    int state = imu_live(s, &stale);
    ui_attitude_set(&v->attitude, s->roll_deg, s->pitch_deg,
                    state == 1 || state == 2);
}

void screen_render_update(ScreenRender *r, const DashboardSnapshot *s)
{
    if (!r || !s)
        return;
    const EchoUiTheme *t = ui_theme();
    char buf[64];
    for (int i = 0; i < r->count; i++) {
        ScreenView *v = &r->views[i];
        uint32_t now = lv_tick_get();
        if (!v->seen_seq || v->last_seq != s->seq) {
            v->seen_seq = 1;
            v->last_seq = s->seq;
            v->last_seq_tick = now;
        }
        /* A stale widget is always repainted, even inside its refresh
         * interval: the state change is the point of the setting. */
        int stale = v->stale_s > 0 && v->last_seq_tick &&
                    (uint32_t)(now - v->last_seq_tick) >
                        (uint32_t)v->stale_s * 1000u;
        if (v->refresh_s > 0 && v->last_update_tick && !stale &&
            (uint32_t)(now - v->last_update_tick) <
                (uint32_t)v->refresh_s * 1000u)
            continue;
        v->last_update_tick = now;
        if (v->type == SCREEN_SYSTEM && i + 1 < r->count &&
            r->views[i + 1].type == SCREEN_SYSTEM &&
            r->views[i + 1].root == v->root) {
            /* Paired CPU/RAM views: the first is CPU, the second RAM. */
            update_system(v, s, NULL, 0);
            update_system(&r->views[i + 1], s, NULL, 1);
            i++;
            continue;
        }
        switch (v->type) {
        case SCREEN_CLOCK: {
            char wd[8];
            upper_copy(wd, sizeof(wd), s->weekday);
            if (v->val[0])
                ui_label_set(v->val[0], s->clock_hm[0] ? s->clock_hm : "--:--");
            if (v->val[1])
                ui_label_set(v->val[1], s->date[0] ? s->date : "--");
            if (v->val[2])
                ui_label_set(v->val[2], wd[0] ? wd : "---");
            break;
        }
        case SCREEN_SYSTEM:
            update_system(v, s, NULL, 0);
            break;
        case SCREEN_BATTERY:
            if (s->battery_valid) {
                int pct = s->battery.capacity;
                uint32_t color = pct < 15 ? t->error : pct < 30 ? t->warn
                                                               : t->ok;
                snprintf(buf, sizeof(buf), "%d%%", pct);
                ui_label_set(v->val[0], buf);
                ui_label_set_color(v->val[0], color);
                snprintf(buf, sizeof(buf), "%.2fV",
                         s->battery.voltage_uv / 1000000.0);
                ui_label_set(v->val[1], buf);
                ui_label_set(v->val[1], buf);
                ui_label_set_color(v->val[1], t->text);
                ui_label_set(v->val[2],
                             s->battery.supply[0] ? s->battery.supply
                                                  : s->battery.status);
                ui_label_set_color(v->val[2], t->text_muted);
                fmt_tte(s->battery.tte_seconds, buf, sizeof(buf));
                ui_label_set(v->val[3], buf);
                ui_label_set_color(v->val[3], t->text_muted);
                ui_bar_set(&v->bar, pct, color);
            } else {
                ui_label_set(v->val[0], "--%");
                ui_label_set_color(v->val[0], t->text_muted);
                ui_label_set(v->val[1], "--");
                ui_label_set_color(v->val[1], t->text_muted);
                ui_label_set(v->val[2], "NO DATA");
                ui_label_set_color(v->val[2], t->offline);
                ui_label_set(v->val[3], "--");
                ui_label_set_color(v->val[3], t->text_muted);
                ui_bar_set(&v->bar, 0, t->disabled);
            }
            break;
        case SCREEN_ATTITUDE: {
            int stale = 0;
            int state = imu_live(s, &stale);
            uint32_t color = state == 1 ? t->ok : state == 2 ? t->warn
                              : state == 3 ? t->error : t->offline;
            ui_status_set(&v->status,
                          state == 1 ? "LIVE" : state == 2 ? "STALE"
                          : state == 3 ? "ERR" : "OFF", color);
            if (state == 1 || state == 2) {
                snprintf(buf, sizeof(buf), "%.1f\xC2\xB0", s->roll_deg);
                ui_label_set(v->val[0], buf);
                snprintf(buf, sizeof(buf), "%.1f\xC2\xB0", s->pitch_deg);
                ui_label_set(v->val[1], buf);
                snprintf(buf, sizeof(buf), "%.1f\xC2\xB0", s->yaw_deg);
                ui_label_set(v->val[2], buf);
                snprintf(buf, sizeof(buf), "%.1f\xC2\xB0",
                         s->temperature_c);
                ui_label_set(v->val[3], buf);
                for (int k = 0; k < 4; k++)
                    ui_label_set_color(v->val[k],
                                       state == 1 ? (k == 2 ? t->accent
                                                            : t->text)
                                                  : t->warn);
            } else {
                for (int k = 0; k < 4; k++) {
                    ui_label_set(v->val[k], "--");
                    ui_label_set_color(v->val[k], color);
                }
            }
            ui_horizon_set(&v->horizon, s->roll_deg, s->pitch_deg,
                           state == 1 || state == 2);
            break;
        }
        case SCREEN_MODULE: {
            char name[SCREEN_CAPTION_MAX];
            if (s->module_name[0]) {
                upper_copy(name, sizeof(name), s->module_name);
                if (v->title)
                    ui_label_set(v->title, name);
            } else if (v->title) {
                ui_label_set(v->title, v->caption[0] ? v->caption : "MODULE");
            }
            ui_label_set(v->val[0],
                         s->module_valid ? s->module_text : "NO DATA");
            ui_label_set_color(v->val[0],
                               s->module_valid ? t->text : t->offline);
            ui_status_set(&v->status, s->module_valid ? "LIVE" : "OFF",
                          s->module_valid ? t->ok : t->offline);
            break;
        }
        case SCREEN_METRIC:
        case SCREEN_SEGBAR:
        case SCREEN_TEXT:
            update_metric(v, s, stale);
            break;
        case SCREEN_WEATHER:
            update_weather_hero(v, s, stale);
            break;
        case SCREEN_DIGITAL_CLOCK:
            update_digital_clock(v, s, stale);
            break;
        case SCREEN_ANALOG_CLOCK:
            update_analog_clock(v, s);
            break;
        case SCREEN_CENTERED_TEXT:
            update_centered_text(v, s, stale);
            break;
        case SCREEN_WEATHER_CARD:
            update_weather_card(v, s, stale);
            break;
        case SCREEN_FORECAST:
            update_forecast(v, s);
            break;
        case SCREEN_MONTH_GRID:
            update_month_grid(v, s);
            break;
        case SCREEN_EVENT_LIST:
            update_event_list(v, s);
            break;
        case SCREEN_TODO_PROGRESS:
            update_todo_progress(v, s);
            break;
        case SCREEN_TODO_LIST:
            update_todo_list(v, s);
            break;
        case SCREEN_HORIZON:
            update_horizon(v, s);
            break;
        case SCREEN_EULER:
            update_euler(v, s);
            break;
        case SCREEN_SENSOR_AXES:
            update_sensor_axes(v, s);
            break;
        case SCREEN_IMU_STATUS:
            update_imu_status(v, s);
            break;
        case SCREEN_CAL_HEADER:
            update_cal_header(v, s);
            break;
        case SCREEN_CAL_NAV:
            break;
        case SCREEN_CAL_WEEKDAYS:
            break;
        case SCREEN_CAL_GRID:
            update_cal_grid(v, s);
            break;
        case SCREEN_CAL_DATE_CELL:
            update_cal_date_cell(v, s);
            break;
        case SCREEN_CAL_SELECTED:
            update_cal_selected(v, s);
            break;
        case SCREEN_CAL_AGENDA:
            update_cal_agenda(v, s);
            break;
        case SCREEN_CAL_EVENT:
            update_cal_event(v, s);
            break;
        case SCREEN_CAL_EMPTY:
            update_cal_empty(v, s);
            break;
        case SCREEN_WEATHER_ICON:
            update_weather_icon_widget(v, s);
            break;
        case SCREEN_TEMP_HERO:
            update_temp_hero(v, s, stale);
            break;
        case SCREEN_FEELS:
            update_feels(v, s, stale);
            break;
        case SCREEN_WEATHER_STATUS:
            update_weather_status(v, s);
            break;
        case SCREEN_STATUS: {
            const char *binding = effective_binding(v);
            const char *word = "OFFLINE";
            uint32_t c = t->offline;
            if (!strcmp(binding, "imu")) {
                int imu_stale = 0;
                int state = imu_live(s, &imu_stale);
                word = state == 1 ? "LIVE" : state == 2 ? "STALE"
                       : state == 3 ? "ERROR" : "OFFLINE";
                c = state == 1 ? t->ok : state == 2 ? t->warn
                    : state == 3 ? t->error : t->offline;
            } else if (!strcmp(binding, "module")) {
                word = s->module_valid ? "LIVE" : "OFF";
                c = s->module_valid ? t->ok : t->offline;
            } else if (!strcmp(binding, "weather_state")) {
                /* LIVE/STALE/ERROR come from the provider; colour them the
                 * same way the built-in Weather page does. */
                word = s->weather.state[0] ? s->weather.state : "OFF";
                if (!strcmp(word, "UNCONFIGURED"))
                    word = "NO KEY";
                c = !strcmp(word, "LIVE") ? t->ok
                    : !strcmp(word, "STALE") ? t->warn
                    : !strcmp(word, "OFF") || !strcmp(word, "NO KEY")
                          ? t->offline
                          : t->error;
            } else {
                resolve_text(binding, s, buf, sizeof(buf));
                word = buf;
                c = role_color(v->color_role, t->text);
                if (!binding_has_data(binding, s)) {
                    word = offline_text(v);
                    c = t->offline;
                }
            }
            if (stale) {
                word = "STALE";
                c = t->warn;
            }
            ui_status_set(&v->status, word, c);
            break;
        }
        default:
            break;
        }
    }
    (void)t;
}
