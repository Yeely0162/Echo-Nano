#define _GNU_SOURCE
#include "ui/screen/screen_model.h"

#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

static const char *const s_type_names[SCREEN_TYPE_COUNT] = {
    "clock", "system", "battery", "attitude", "module",
    "metric", "segbar", "text", "status", "section",
    "divider", "spacer", "frame", "weather",
    "digital_clock", "analog_clock", "centered_text", "weather_card",
    "forecast", "month_grid", "event_list", "todo_progress", "todo_list",
    "horizon", "euler", "sensor_axes", "imu_status",
    "cal_header", "cal_nav", "cal_weekdays", "cal_grid", "cal_date_cell",
    "cal_selected", "cal_agenda", "cal_event", "cal_empty",
    "weather_icon", "temp_hero", "feels_like", "weather_status",
};

static const char *const s_color_names[SCREEN_COLOR_COUNT] = {
    "auto", "text", "muted", "accent", "ok", "warn", "error",
};

static const char *const s_source_names[SCREEN_SOURCE_COUNT] = {
    "auto", "system", "imu", "clock", "module",
};

static const char *const s_source_bindings[SCREEN_SOURCE_COUNT] = {
    "", "cpu", "roll", "clock", "module",
};

static void set_err(char *err, size_t n, const char *fmt, ...)
{
    if (!err || n == 0)
        return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(err, n, fmt, ap);
    va_end(ap);
}

static void copy_token(char *dst, size_t n, const char *src)
{
    if (!src || !strcmp(src, "-"))
        src = "";
    snprintf(dst, n, "%s", src);
}

const char *screen_type_name(int type)
{
    if (type < 0 || type >= SCREEN_TYPE_COUNT)
        return "unknown";
    return s_type_names[type];
}

int screen_type_from_name(const char *name)
{
    for (int i = 0; i < SCREEN_TYPE_COUNT; i++)
        if (!strcmp(name, s_type_names[i]))
            return i;
    return -1;
}

const char *screen_color_name(int color)
{
    if (color < 0 || color >= SCREEN_COLOR_COUNT)
        return "auto";
    return s_color_names[color];
}

int screen_color_from_name(const char *name)
{
    for (int i = 0; i < SCREEN_COLOR_COUNT; i++)
        if (!strcmp(name, s_color_names[i]))
            return i;
    return SCREEN_COLOR_AUTO;
}

const char *screen_source_name(int source)
{
    if (source < 0 || source >= SCREEN_SOURCE_COUNT)
        return "auto";
    return s_source_names[source];
}

int screen_source_from_name(const char *name)
{
    for (int i = 0; i < SCREEN_SOURCE_COUNT; i++)
        if (!strcmp(name, s_source_names[i]))
            return i;
    return SCREEN_SOURCE_AUTO;
}

const char *screen_source_binding(int source)
{
    if (source <= SCREEN_SOURCE_AUTO || source >= SCREEN_SOURCE_COUNT)
        return "";
    return s_source_bindings[source];
}

int screen_name_valid(const char *name)
{
    if (!name || !*name || strlen(name) >= SCREEN_NAME_MAX)
        return 0;
    for (const char *p = name; *p; p++) {
        if (!(islower((unsigned char)*p) || isdigit((unsigned char)*p) ||
              *p == '_' || *p == '-'))
            return 0;
    }
    return 1;
}

int screen_type_min_height(int type)
{
    switch (type) {
    case SCREEN_SYSTEM: return 76;
    case SCREEN_BATTERY: return 82;
    case SCREEN_ATTITUDE: return 88;
    case SCREEN_MODULE: return 56;
    case SCREEN_CLOCK: return 40;
    case SCREEN_METRIC: return 40;
    case SCREEN_SEGBAR: return 28;
    case SCREEN_TEXT: return 24;
    case SCREEN_STATUS: return 20;
    case SCREEN_SECTION: return 20;
    case SCREEN_DIVIDER: return 8;
    case SCREEN_SPACER: return 8;
    case SCREEN_FRAME: return 20;
    case SCREEN_WEATHER: return 150;
    case SCREEN_DIGITAL_CLOCK: return 60;
    case SCREEN_ANALOG_CLOCK: return 70;
    case SCREEN_CENTERED_TEXT: return 16;
    case SCREEN_WEATHER_CARD: return 44;
    case SCREEN_FORECAST: return 64;
    case SCREEN_MONTH_GRID: return 96;
    case SCREEN_EVENT_LIST: return 60;
    case SCREEN_TODO_PROGRESS: return 32;
    case SCREEN_TODO_LIST: return 80;
    case SCREEN_HORIZON: return 80;
    case SCREEN_EULER: return 40;
    case SCREEN_SENSOR_AXES: return 54;
    case SCREEN_IMU_STATUS: return 28;
    case SCREEN_CAL_HEADER: return 24;
    case SCREEN_CAL_NAV: return 16;
    case SCREEN_CAL_WEEKDAYS: return 12;
    case SCREEN_CAL_GRID: return 96;
    case SCREEN_CAL_DATE_CELL: return 20;
    case SCREEN_CAL_SELECTED: return 16;
    case SCREEN_CAL_AGENDA: return 40;
    case SCREEN_CAL_EVENT: return 24;
    case SCREEN_CAL_EMPTY: return 40;
    case SCREEN_WEATHER_ICON: return 24;
    case SCREEN_TEMP_HERO: return 40;
    case SCREEN_FEELS: return 12;
    case SCREEN_WEATHER_STATUS: return 16;
    default: return 20;
    }
}

static void widget_defaults(ScreenWidget *w)
{
    w->precision = -1;
    w->warn_at = SCREEN_NO_THRESHOLD;
    w->error_at = SCREEN_NO_THRESHOLD;
}

static void add_default(ScreenDoc *doc, const char *id, int type, int x,
                        int y, int w, int h, int z, const char *binding,
                        const char *caption)
{
    if (doc->count >= SCREEN_MAX_WIDGETS)
        return;
    ScreenWidget *sw = &doc->widgets[doc->count++];
    memset(sw, 0, sizeof(*sw));
    widget_defaults(sw);
    snprintf(sw->id, sizeof(sw->id), "%s", id);
    sw->type = type;
    sw->x = x; sw->y = y; sw->w = w; sw->h = h;
    sw->visible = 1;
    sw->z = z;
    copy_token(sw->binding, sizeof(sw->binding), binding);
    copy_token(sw->caption, sizeof(sw->caption), caption);
    sw->color = SCREEN_COLOR_AUTO;
}

void screen_doc_default_dashboard(ScreenDoc *doc)
{
    memset(doc, 0, sizeof(*doc));
    doc->version = SCREEN_MODEL_VERSION;
    strcpy(doc->name, "dashboard");
    doc->rev = 1;
    add_default(doc, "clock", SCREEN_CLOCK, 0, 0, 142, 40, 0, "clock", "");
    add_default(doc, "system", SCREEN_SYSTEM, 4, 44, 134, 76, 1, "", "SYSTEM");
    add_default(doc, "power", SCREEN_BATTERY, 4, 126, 134, 94, 2, "", "POWER");
    add_default(doc, "attitude", SCREEN_ATTITUDE, 4, 226, 134, 104, 3, "",
                 "ATTITUDE");
    add_default(doc, "other", SCREEN_MODULE, 4, 336, 134, 78, 4, "", "OTHER");
}

/* Starter documents for the five feature pages.  They are ordinary Screen
 * v2 documents, exactly like the Dashboard: the device renders them through
 * the same renderer and Studio edits them with the same canvas, Inspector
 * and Widget pipeline.  Only the seed content differs. */
static void doc_begin(ScreenDoc *doc, const char *name)
{
    memset(doc, 0, sizeof(*doc));
    doc->version = SCREEN_MODEL_VERSION;
    snprintf(doc->name, sizeof(doc->name), "%s", name);
    doc->rev = 1;
}

static void add_static_text(ScreenDoc *doc, const char *id, int x, int y,
                            int w, int h, int z, const char *caption,
                            int color)
{
    add_default(doc, id, SCREEN_TEXT, x, y, w, h, z, "", caption);
    doc->widgets[doc->count - 1].color = color;
}

void screen_doc_default_weather(ScreenDoc *doc)
{
    doc_begin(doc, "weather");
    add_default(doc, "place", SCREEN_TEXT, 0, 3, 100, 14, 0,
                "weather_place", "");
    add_default(doc, "state", SCREEN_STATUS, 100, 1, 42, 16, 1,
                "weather_state", "");
    add_default(doc, "icon", SCREEN_WEATHER_ICON, 39, 20, 64, 64, 2,
                "weather_skycon", "");
    add_default(doc, "hero", SCREEN_TEMP_HERO, 0, 84, 142, 52, 3,
                "weather_temp_hero", "");
    add_default(doc, "feels", SCREEN_FEELS, 0, 136, 142, 12, 4,
                "weather_feels", "");
    add_default(doc, "hum", SCREEN_WEATHER_CARD, 4, 152, 65, 44, 5,
                "weather_humidity", "HUMIDITY");
    add_default(doc, "wind", SCREEN_WEATHER_CARD, 73, 152, 65, 44, 6,
                "weather_wind", "WIND");
    add_default(doc, "pressure", SCREEN_WEATHER_CARD, 4, 200, 65, 44, 7,
                "weather_pressure", "PRESSURE");
    add_default(doc, "rain", SCREEN_WEATHER_CARD, 73, 200, 65, 44, 8,
                "weather_rain", "RAIN");
    add_default(doc, "uv", SCREEN_WEATHER_CARD, 4, 248, 134, 44, 9,
                "weather_uv", "UV INDEX");
    add_default(doc, "forecast", SCREEN_FORECAST, 4, 296, 134, 66, 10,
                "weather_forecast", "");
    add_default(doc, "status", SCREEN_WEATHER_STATUS, 0, 364, 142, 16, 11,
                "weather_status", "");
    add_default(doc, "rule", SCREEN_DIVIDER, 4, 382, 134, 6, 12, "", "");
    add_default(doc, "credit", SCREEN_TEXT, 0, 388, 142, 14, 13,
                "weather_credit", "");
}

void screen_doc_default_clock(ScreenDoc *doc)
{
    doc_begin(doc, "clock");
    add_default(doc, "weekday", SCREEN_CENTERED_TEXT, 0, 4, 142, 14, 0,
                "weekday_long", "");
    add_default(doc, "date", SCREEN_CENTERED_TEXT, 0, 20, 142, 14, 1,
                "date_long", "");
    add_default(doc, "time", SCREEN_DIGITAL_CLOCK, 0, 44, 142, 86, 2,
                "clock_s", "");
    add_default(doc, "face", SCREEN_ANALOG_CLOCK, 4, 188, 134, 134, 3,
                "-", "");
    add_default(doc, "rule", SCREEN_DIVIDER, 4, 392, 134, 8, 4, "", "");
    add_static_text(doc, "source", 0, 402, 142, 16, 5, "RTC/LOCAL",
                    SCREEN_COLOR_MUTED);
}

void screen_doc_default_calendar(ScreenDoc *doc)
{
    doc_begin(doc, "calendar");
    add_default(doc, "header", SCREEN_CAL_HEADER, 0, 2, 112, 26, 0,
                "calendar_month", "");
    add_default(doc, "nav", SCREEN_CAL_NAV, 110, 4, 30, 16, 1, "-", "");
    add_default(doc, "weekdays", SCREEN_CAL_WEEKDAYS, 4, 30, 134, 12, 2,
                "-", "");
    add_default(doc, "grid", SCREEN_CAL_GRID, 4, 44, 134, 106, 3,
                "calendar_month", "");
    add_default(doc, "selected", SCREEN_CAL_SELECTED, 4, 154, 134, 16, 4,
                "calendar_selected_label", "");
    add_default(doc, "rule", SCREEN_DIVIDER, 4, 172, 134, 6, 5, "", "");
    add_default(doc, "agenda", SCREEN_CAL_AGENDA, 4, 180, 134, 216, 6,
                "calendar_agenda", "");
    add_default(doc, "empty", SCREEN_CAL_EMPTY, 4, 200, 134, 64, 7,
                "calendar_empty", "");
    add_static_text(doc, "source", 0, 402, 142, 14, 8,
                    "SCHEDULE/LOCAL", SCREEN_COLOR_MUTED);
}

void screen_doc_default_todo(ScreenDoc *doc)
{
    doc_begin(doc, "todo");
    add_default(doc, "title", SCREEN_CENTERED_TEXT, 0, 4, 142, 26, 0, "",
                "TODAY");
    add_default(doc, "date", SCREEN_CENTERED_TEXT, 0, 30, 142, 14, 1,
                "date_long", "");
    add_default(doc, "progress", SCREEN_TODO_PROGRESS, 4, 52, 134, 48, 2,
                "todo_progress", "");
    add_default(doc, "tasks", SCREEN_TODO_LIST, 4, 106, 134, 276, 3,
                "todo_list", "");
    add_static_text(doc, "source", 0, 402, 142, 16, 4,
                    "LOCAL/TASKS", SCREEN_COLOR_MUTED);
}

void screen_doc_default_imu(ScreenDoc *doc)
{
    doc_begin(doc, "imu");
    add_static_text(doc, "title", 4, 2, 60, 18, 0, "IMU", SCREEN_COLOR_TEXT);
    add_default(doc, "state", SCREEN_STATUS, 74, 0, 68, 20, 1, "imu", "");
    add_default(doc, "horizon", SCREEN_HORIZON, 11, 26, 120, 120, 2,
                "attitude", "");
    add_default(doc, "euler", SCREEN_EULER, 4, 152, 134, 56, 3, "euler",
                "ATTITUDE");
    add_default(doc, "gyro", SCREEN_SENSOR_AXES, 4, 212, 134, 62, 4,
                "gyro", "GYROSCOPE");
    add_default(doc, "accel", SCREEN_SENSOR_AXES, 4, 278, 134, 62, 5,
                "accel", "ACCELEROMETER");
    add_default(doc, "status", SCREEN_IMU_STATUS, 4, 344, 134, 40, 6,
                "imu_status", "");
    add_static_text(doc, "source", 4, 402, 134, 16, 7,
                    "MPU6500", SCREEN_COLOR_MUTED);
}

int screen_doc_builtin(const char *name, ScreenDoc *doc)
{
    if (!name)
        return -1;
    if (!strcmp(name, "dashboard"))
        screen_doc_default_dashboard(doc);
    else if (!strcmp(name, "weather"))
        screen_doc_default_weather(doc);
    else if (!strcmp(name, "clock"))
        screen_doc_default_clock(doc);
    else if (!strcmp(name, "calendar"))
        screen_doc_default_calendar(doc);
    else if (!strcmp(name, "todo"))
        screen_doc_default_todo(doc);
    else if (!strcmp(name, "imu"))
        screen_doc_default_imu(doc);
    else
        return -1;
    return 0;
}

static char *trim(char *s)
{
    while (*s == ' ' || *s == '\t')
        s++;
    size_t n = strlen(s);
    while (n && (s[n - 1] == '\n' || s[n - 1] == '\r' || s[n - 1] == ' ' ||
                 s[n - 1] == '\t'))
        s[--n] = 0;
    return s;
}

/* Advances past n whitespace-separated tokens.  Used to parse the optional
 * data-configuration tail without making the mandatory widget fields
 * optional as well. */
static const char *after_tokens(const char *s, int n)
{
    for (int i = 0; i < n; i++) {
        while (*s == ' ' || *s == '\t')
            s++;
        while (*s && *s != ' ' && *s != '\t')
            s++;
    }
    return s;
}

static int parse_threshold(const char *s)
{
    if (!s || !s[0] || !strcmp(s, "-") || !strcasecmp(s, "off"))
        return SCREEN_NO_THRESHOLD;
    char *end = NULL;
    long v = strtol(s, &end, 10);
    if (end == s || *end)
        return SCREEN_NO_THRESHOLD;
    return (int)v;
}

int screen_doc_parse(const char *text, ScreenDoc *doc, char *err, size_t err_len)
{
    if (!text || !doc)
        return -1;
    memset(doc, 0, sizeof(*doc));
    doc->version = SCREEN_MODEL_VERSION;
    int have_name = 0;
    int saw_header = 0;
    int line_no = 0;
    const char *p = text;
    while (*p) {
        line_no++;
        const char *end = strchr(p, '\n');
        size_t len = end ? (size_t)(end - p) : strlen(p);
        char line[512];
        if (len >= sizeof(line)) {
            set_err(err, err_len, "line %d: line too long", line_no);
            return -1;
        }
        memcpy(line, p, len);
        line[len] = 0;
        p = end ? end + 1 : p + len;
        char *s = trim(line);
        if (!*s)
            continue;
        if (*s == '#') {
            int ver = 0;
            if (sscanf(s, "# echo-screen %d", &ver) == 1) {
                if (ver != SCREEN_MODEL_VERSION) {
                    set_err(err, err_len,
                            "line %d: unsupported screen version %d", line_no,
                            ver);
                    return -1;
                }
                saw_header = 1;
            }
            continue;
        }
        char key[32], a[SCREEN_ID_MAX], b[SCREEN_BINDING_MAX];
        char c[SCREEN_CAPTION_MAX], d[SCREEN_CAPTION_MAX];
        int n1;
        if (sscanf(s, "%31s", key) != 1)
            continue;
        if (!strcmp(key, "screen")) {
            if (sscanf(s, "%31s %31s", key, a) != 2 ||
                !screen_name_valid(a)) {
                set_err(err, err_len, "line %d: invalid screen name",
                        line_no);
                return -1;
            }
            snprintf(doc->name, sizeof(doc->name), "%s", a);
            have_name = 1;
        } else if (!strcmp(key, "rev")) {
            if (sscanf(s, "%31s %d", key, &n1) != 2 || n1 < 0) {
                set_err(err, err_len, "line %d: invalid revision", line_no);
                return -1;
            }
            doc->rev = n1;
        } else if (!strcmp(key, "w") || !strcmp(key, "widget")) {
            if (doc->count >= SCREEN_MAX_WIDGETS) {
                set_err(err, err_len, "line %d: too many widgets", line_no);
                return -1;
            }
            ScreenWidget w;
            memset(&w, 0, sizeof(w));
            widget_defaults(&w);
            int got = sscanf(s, "%31s %39s %31s %d %d %d %d %d %d %31s %31s %31s",
                             key, w.id, a, &w.x, &w.y, &w.w, &w.h,
                             &w.visible, &w.z, b, c, d);
            if (got < 9) {
                set_err(err, err_len, "line %d: widget needs id type x y w h",
                        line_no);
                return -1;
            }
            w.type = screen_type_from_name(a);
            if (w.type < 0) {
                set_err(err, err_len, "line %d: unknown widget type '%s'",
                        line_no, a);
                return -1;
            }
            if (got >= 10)
                copy_token(w.binding, sizeof(w.binding), b);
            if (got >= 11)
                copy_token(w.caption, sizeof(w.caption), c);
            if (got >= 12)
                w.color = screen_color_from_name(d);
            /* Optional tail: source refresh precision unit warn error stale
             * offline.  Files written before E4 simply end after the colour,
             * so their default configuration is untouched. */
            const char *rest = after_tokens(s, 12);
            char src[16] = "", unit[SCREEN_UNIT_MAX] = "";
            char warn_s[16] = "", err_s[16] = "";
            char offline[SCREEN_OFFLINE_MAX] = "";
            int refresh = 0, precision = -1, stale = 0;
            int tail = sscanf(rest, "%15s %d %d %11s %15s %15s %d %31[^\n]",
                              src, &refresh, &precision, unit, warn_s, err_s,
                              &stale, offline);
            if (tail >= 1)
                w.source = screen_source_from_name(src);
            if (tail >= 2)
                w.refresh_s = refresh;
            if (tail >= 3)
                w.precision = precision;
            if (tail >= 4 && strcmp(unit, "-") && strcasecmp(unit, "auto"))
                snprintf(w.unit, sizeof(w.unit), "%s", unit);
            if (tail >= 5)
                w.warn_at = parse_threshold(warn_s);
            if (tail >= 6)
                w.error_at = parse_threshold(err_s);
            if (tail >= 7)
                w.stale_s = stale;
            if (tail >= 8 && strcmp(offline, "-")) {
                char *t = trim(offline);
                snprintf(w.offline, sizeof(w.offline), "%s", t);
            }
            doc->widgets[doc->count++] = w;
        } else {
            set_err(err, err_len, "line %d: unknown directive '%s'", line_no,
                    key);
            return -1;
        }
    }
    (void)saw_header;
    if (!have_name) {
        set_err(err, err_len, "missing 'screen NAME' line");
        return -1;
    }
    return screen_doc_validate(doc, err, err_len);
}

int screen_doc_validate(const ScreenDoc *doc, char *err, size_t err_len)
{
    if (!doc) {
        set_err(err, err_len, "no document");
        return -1;
    }
    if (doc->version != SCREEN_MODEL_VERSION) {
        set_err(err, err_len, "unsupported version %d", doc->version);
        return -1;
    }
    if (!screen_name_valid(doc->name)) {
        set_err(err, err_len, "invalid screen name");
        return -1;
    }
    if (doc->count < 1) {
        set_err(err, err_len, "screen has no widgets");
        return -1;
    }
    if (doc->count > SCREEN_MAX_WIDGETS) {
        set_err(err, err_len, "too many widgets");
        return -1;
    }
    for (int i = 0; i < doc->count; i++) {
        const ScreenWidget *w = &doc->widgets[i];
        if (!w->id[0]) {
            set_err(err, err_len, "widget %d has no id", i + 1);
            return -1;
        }
        for (int j = 0; j < i; j++) {
            if (!strcmp(w->id, doc->widgets[j].id)) {
                set_err(err, err_len, "duplicate widget id '%s'", w->id);
                return -1;
            }
        }
        if (w->type < 0 || w->type >= SCREEN_TYPE_COUNT) {
            set_err(err, err_len, "widget '%s': invalid type", w->id);
            return -1;
        }
        if (w->w < 8 || w->h < 8) {
            set_err(err, err_len, "widget '%s': size below 8x8", w->id);
            return -1;
        }
        /* A rectangle may extend past the 142x428 display; the panel clips
         * it and Studio does not warn.  Keep only a broad safety range so a
         * corrupt document cannot overflow renderer arithmetic. */
        if (w->w > 16384 || w->h > 16384 || w->x < -8192 ||
            w->y < -8192 || w->x > 8192 || w->y > 8192) {
            set_err(err, err_len,
                    "widget '%s': rectangle out of supported range", w->id);
            return -1;
        }
        if (w->color < 0 || w->color >= SCREEN_COLOR_COUNT) {
            set_err(err, err_len, "widget '%s': invalid colour role", w->id);
            return -1;
        }
        if (w->source < 0 || w->source >= SCREEN_SOURCE_COUNT) {
            set_err(err, err_len, "widget '%s': invalid data source", w->id);
            return -1;
        }
        if (w->refresh_s < 0 || w->refresh_s > 86400) {
            set_err(err, err_len, "widget '%s': invalid refresh interval",
                    w->id);
            return -1;
        }
        if (w->precision < -1 || w->precision > 3) {
            set_err(err, err_len, "widget '%s': precision must be -1..3",
                    w->id);
            return -1;
        }
        if (w->stale_s < 0 || w->stale_s > 86400) {
            set_err(err, err_len, "widget '%s': invalid stale timeout", w->id);
            return -1;
        }
    }
    return 0;
}

int screen_doc_load(const char *path, ScreenDoc *doc, char *err, size_t err_len)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        set_err(err, err_len, "cannot open %s: %s", path, strerror(errno));
        return -1;
    }
    char *buf = malloc(SCREEN_TEXT_MAX + 1);
    if (!buf) {
        fclose(f);
        set_err(err, err_len, "out of memory");
        return -1;
    }
    size_t n = fread(buf, 1, SCREEN_TEXT_MAX + 1, f);
    int read_err = ferror(f);
    fclose(f);
    if (read_err || n > SCREEN_TEXT_MAX) {
        free(buf);
        set_err(err, err_len, "screen file is unreadable or too large");
        return -1;
    }
    buf[n] = 0;
    int r = screen_doc_parse(buf, doc, err, err_len);
    free(buf);
    return r;
}

int screen_doc_write_text(const ScreenDoc *doc, char *out, size_t out_len)
{
    if (!doc || !out || out_len == 0)
        return -1;
    size_t used = 0;
    int n = snprintf(out, out_len, "# echo-screen %d\nscreen %s\nrev %d\n",
                     SCREEN_MODEL_VERSION, doc->name, doc->rev);
    if (n < 0)
        return -1;
    used = (size_t)n;
    for (int i = 0; i < doc->count; i++) {
        const ScreenWidget *w = &doc->widgets[i];
        int has_cfg = w->source != SCREEN_SOURCE_AUTO || w->refresh_s ||
                      w->precision != -1 || w->unit[0] ||
                      w->warn_at != SCREEN_NO_THRESHOLD ||
                      w->error_at != SCREEN_NO_THRESHOLD || w->stale_s ||
                      w->offline[0];
        char warn_s[16], err_s[16], cfg[160] = "";
        if (w->warn_at == SCREEN_NO_THRESHOLD)
            snprintf(warn_s, sizeof(warn_s), "-");
        else
            snprintf(warn_s, sizeof(warn_s), "%d", w->warn_at);
        if (w->error_at == SCREEN_NO_THRESHOLD)
            snprintf(err_s, sizeof(err_s), "-");
        else
            snprintf(err_s, sizeof(err_s), "%d", w->error_at);
        if (has_cfg)
            snprintf(cfg, sizeof(cfg), " %s %d %d %s %s %s %d %s",
                     screen_source_name(w->source), w->refresh_s,
                     w->precision, w->unit[0] ? w->unit : "-", warn_s, err_s,
                     w->stale_s, w->offline[0] ? w->offline : "-");
        n = snprintf(out + used, out_len - used,
                     "w %s %s %d %d %d %d %d %d %s %s %s%s\n",
                     w->id, screen_type_name(w->type), w->x, w->y, w->w,
                     w->h, w->visible ? 1 : 0, w->z,
                     w->binding[0] ? w->binding : "-",
                     w->caption[0] ? w->caption : "-",
                     screen_color_name(w->color), cfg);
        if (n < 0 || (size_t)n >= out_len - used)
            return -1;
        used += (size_t)n;
    }
    return (int)used;
}

int screen_doc_save_atomic(const char *path, const ScreenDoc *doc, char *err,
                           size_t err_len)
{
    char text[SCREEN_TEXT_MAX];
    if (screen_doc_validate(doc, err, err_len) < 0)
        return -1;
    if (screen_doc_write_text(doc, text, sizeof(text)) < 0) {
        set_err(err, err_len, "cannot serialize screen");
        return -1;
    }
    char tmp[SCREEN_PATH_MAX + 64];
    snprintf(tmp, sizeof(tmp), "%s.tmp.%ld", path, (long)getpid());
    FILE *f = fopen(tmp, "w");
    if (!f) {
        set_err(err, err_len, "cannot write %s: %s", tmp, strerror(errno));
        return -1;
    }
    size_t len = strlen(text);
    int ok = fwrite(text, 1, len, f) == len;
    if (fflush(f) != 0)
        ok = 0;
    if (fclose(f) != 0)
        ok = 0;
    if (!ok) {
        unlink(tmp);
        set_err(err, err_len, "write failed for %s", tmp);
        return -1;
    }
    if (rename(tmp, path) != 0) {
        unlink(tmp);
        set_err(err, err_len, "cannot replace %s: %s", path, strerror(errno));
        return -1;
    }
    return 0;
}

int screen_file_hash(const char *path, uint64_t *hash, char *err,
                     size_t err_len)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        set_err(err, err_len, "cannot open %s: %s", path, strerror(errno));
        return -1;
    }
    uint64_t h = 1469598103934665603ULL;
    unsigned char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
        for (size_t i = 0; i < n; i++) {
            h ^= buf[i];
            h *= 1099511628211ULL;
        }
    }
    int bad = ferror(f);
    fclose(f);
    if (bad) {
        set_err(err, err_len, "cannot read %s", path);
        return -1;
    }
    if (hash)
        *hash = h;
    return 0;
}

static const char *base_name(const char *path)
{
    const char *s = strrchr(path, '/');
    return s ? s + 1 : path;
}

static void clamp_rect(ScreenWidget *w)
{
    if (w->x < 0) w->x = 0;
    if (w->y < 0) w->y = 0;
    if (w->w < 8) w->w = 8;
    if (w->h < 8) w->h = 8;
    if (w->x + w->w > 142) w->w = 142 - w->x;
    if (w->y + w->h > 428) w->h = 428 - w->y;
    if (w->w < 8) w->w = 8;
    if (w->h < 8) w->h = 8;
}

int screen_import_legacy(const char *layout_path, ScreenDoc *doc,
                         char *warnings, size_t warnings_len, char *err,
                         size_t err_len)
{
    FILE *f = fopen(layout_path, "r");
    if (!f) {
        set_err(err, err_len, "cannot open %s: %s", layout_path,
                strerror(errno));
        return -1;
    }
    memset(doc, 0, sizeof(*doc));
    doc->version = SCREEN_MODEL_VERSION;
    char name[SCREEN_NAME_MAX];
    snprintf(name, sizeof(name), "%s", base_name(layout_path));
    char *dot = strrchr(name, '.');
    if (dot)
        *dot = 0;
    snprintf(doc->name, sizeof(doc->name), "%s", name);
    doc->rev = 1;
    if (warnings && warnings_len)
        warnings[0] = 0;
    char line[256];
    int line_no = 0;
    while (fgets(line, sizeof(line), f) && doc->count < SCREEN_MAX_WIDGETS) {
        line_no++;
        char *s = trim(line);
        if (!*s || *s == '#')
            continue;
        char id[SCREEN_ID_MAX];
        ScreenWidget w;
        memset(&w, 0, sizeof(w));
        widget_defaults(&w);
        if (sscanf(s, "%39s %d %d %d %d", id, &w.x, &w.y, &w.w, &w.h) != 5) {
            if (warnings && warnings_len) {
                size_t used = strlen(warnings);
                snprintf(warnings + used, warnings_len - used,
                         "line %d: unrecognised layout entry skipped\n",
                         line_no);
            }
            continue;
        }
        if (!strcmp(id, "cpu")) {
            w.type = SCREEN_SEGBAR; copy_token(w.binding, sizeof(w.binding), "cpu");
            copy_token(w.caption, sizeof(w.caption), "CPU");
        } else if (!strcmp(id, "ram")) {
            w.type = SCREEN_SEGBAR; copy_token(w.binding, sizeof(w.binding), "ram");
            copy_token(w.caption, sizeof(w.caption), "RAM");
        } else if (!strcmp(id, "battery")) {
            w.type = SCREEN_BATTERY;
            copy_token(w.caption, sizeof(w.caption), "POWER");
        } else if (!strcmp(id, "imu")) {
            w.type = SCREEN_ATTITUDE;
            copy_token(w.caption, sizeof(w.caption), "ATTITUDE");
        } else if (!strcmp(id, "clock")) {
            w.type = SCREEN_CLOCK;
            copy_token(w.binding, sizeof(w.binding), "clock");
        } else if (!strncmp(id, "module", 6)) {
            w.type = SCREEN_MODULE;
            copy_token(w.caption, sizeof(w.caption), "OTHER");
        } else {
            if (warnings && warnings_len) {
                size_t used = strlen(warnings);
                snprintf(warnings + used, warnings_len - used,
                         "line %d: widget '%s' has no v2 equivalent; skipped\n",
                         line_no, id);
            }
            continue;
        }
        snprintf(w.id, sizeof(w.id), "%s", id);
        w.visible = 1;
        w.z = doc->count;
        clamp_rect(&w);
        int min_h = screen_type_min_height(w.type);
        if (w.h < min_h) {
            int old_h = w.h;
            w.h = min_h;
            clamp_rect(&w);
            if (warnings && warnings_len) {
                size_t used = strlen(warnings);
                snprintf(warnings + used, warnings_len - used,
                         "line %d: widget '%s' height raised from %d to %d "
                         "px so the v2 card does not clip its rows\n",
                         line_no, id, old_h, w.h);
            }
        }
        clamp_rect(&w);
        doc->widgets[doc->count++] = w;
    }
    fclose(f);
    if (doc->count == 0) {
        set_err(err, err_len, "layout has no widgets that can be migrated");
        return -1;
    }
    if (!screen_name_valid(doc->name))
        snprintf(doc->name, sizeof(doc->name), "imported");
    return 0;
}
