/* Weather page: real readings from Open-Meteo.
 *
 * The location is either manual (weather.conf written through
 * `echodashctl weather set ...`) or automatic (ipinfo.io for the public
 * address).  No API key is needed by Open-Meteo and none is stored.  When
 * the provider has no reading it shows ERROR/STALE and the reason instead of
 * placeholder weather.
 *
 * Layout: a hero block at the top (large weather icon, 48 px temperature,
 * condition and place), then the detail rows and the provider state.  The
 * icon is drawn from LVGL primitives by ui_weather_icon and is derived from
 * the WMO condition text the provider already returns.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ui/components/ui_components.h"
#include "ui/core/ui_page.h"
#include "ui/core/ui_theme.h"
#include "ui/core/ui_tokens.h"
#include "ui/fonts/ui_fonts.h"

typedef struct {
    lv_obj_t *screen;
    lv_obj_t *place, *temp, *desc, *humidity, *wind, *updated;
    UiWeatherIcon icon;
    UiStatus state;
    lv_obj_t *note;
} WeatherPage;

static WeatherPage s_page;

/* "16.6 °C" -> "16.6°" for the 48 px hero value.  The unit is implied by the
 * provider and repeated in the detail block, so dropping it keeps the number
 * large enough to read across a desk. */
static void hero_temperature(const char *raw, char *out, size_t n)
{
    if (!raw || !raw[0]) {
        snprintf(out, n, "--\xC2\xB0");
        return;
    }
    char *end = NULL;
    double v = strtod(raw, &end);
    if (end == raw) {
        snprintf(out, n, "%s", raw);
        return;
    }
    (void)v;
    size_t len = (size_t)(end - raw);
    while (len > 0 && raw[len - 1] == ' ')
        len--;
    if (len > n - 3)
        len = n - 3;
    memcpy(out, raw, len);
    snprintf(out + len, n - len, "\xC2\xB0");
}

static void build(lv_obj_t *scr)
{
    const EchoUiTheme *t = ui_theme();
    lv_obj_clean(scr);
    lv_obj_set_style_bg_color(scr, lv_color_hex(t->bg), 0);

    ui_label_create(scr, 6, 3, 130, "WEATHER", t->text, UI_FONT_TITLE,
                    LV_TEXT_ALIGN_LEFT);
    ui_divider_create(scr, 0, 23, UI_SCREEN_W);

    /* Hero block: icon, big temperature, condition and place. */
    ui_weather_icon_create(&s_page.icon, scr, (UI_SCREEN_W - 54) / 2, 28, 54);
    s_page.temp = ui_label_create(scr, 0, 86, UI_SCREEN_W, "--\xC2\xB0",
                                  t->text, UI_FONT_CLOCK, LV_TEXT_ALIGN_CENTER);
    s_page.desc = ui_label_create(scr, 0, 146, UI_SCREEN_W, "--",
                                  t->text_secondary, UI_FONT_BODY,
                                  LV_TEXT_ALIGN_CENTER);
    lv_label_set_long_mode(s_page.desc, LV_LABEL_LONG_MODE_DOTS);
    s_page.place = ui_label_create(scr, 0, 163, UI_SCREEN_W, "Locating…",
                                   t->text_muted, UI_FONT_LABEL,
                                   LV_TEXT_ALIGN_CENTER);
    lv_label_set_long_mode(s_page.place, LV_LABEL_LONG_MODE_DOTS);

    ui_divider_create(scr, 6, 182, 130);
    s_page.humidity = ui_kv_create(scr, 6, 190, 130, 70, "Humidity");
    s_page.wind = ui_kv_create(scr, 6, 211, 130, 70, "Wind");
    s_page.updated = ui_kv_create(scr, 6, 232, 130, 70, "Updated");

    ui_status_create(&s_page.state, scr, 6, 256, 130);
    s_page.note = ui_label_create(scr, 6, 274, 130, "", t->text_muted,
                                  UI_FONT_LABEL, LV_TEXT_ALIGN_LEFT);
    lv_label_set_long_mode(s_page.note, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_height(s_page.note, 70);

    ui_divider_create(scr, 6, 356, 130);
    ui_label_create(scr, 6, 366, 130, "Source: Open-Meteo", t->text_muted,
                    UI_FONT_LABEL, LV_TEXT_ALIGN_LEFT);
    lv_obj_invalidate(scr);
}

static lv_obj_t *weather_create(void)
{
    s_page.screen = ui_screen_create();
    build(s_page.screen);
    return s_page.screen;
}

static void weather_theme_changed(void)
{
    if (s_page.screen)
        build(s_page.screen);
}

static void weather_update(const DashboardSnapshot *s)
{
    if (!s_page.screen || !s)
        return;
    static uint32_t last_ms;
    uint32_t now = lv_tick_get();
    if (last_ms && now - last_ms < 500)
        return;
    last_ms = now;

    const EchoUiTheme *t = ui_theme();
    const EchoWeatherInfo *w = &s->weather;
    int live = w->valid && !strcmp(w->state, "LIVE");
    char temp[24];

    hero_temperature(w->valid ? w->temperature : NULL, temp, sizeof(temp));
    ui_label_set(s_page.temp, temp);
    ui_label_set_color(s_page.temp, live ? t->text : t->text_muted);

    char desc[48];
    if (w->valid && w->description[0]) {
        size_t n = 0;
        for (const char *p = w->description;
             *p && n < sizeof(desc) - 1; p++)
            desc[n++] = (char)(*p >= 'a' && *p <= 'z' ? *p - 32 : *p);
        desc[n] = 0;
    } else {
        snprintf(desc, sizeof(desc), "NO DATA");
    }
    ui_label_set(s_page.desc, desc);
    ui_label_set_color(s_page.desc,
                       w->valid ? t->text_secondary : t->offline);

    ui_label_set(s_page.place, w->place[0] ? w->place : "Locating…");
    ui_label_set_color(s_page.place, t->text_muted);
    ui_weather_icon_set(&s_page.icon, w->description, w->valid);

    ui_label_set(s_page.humidity, w->valid ? w->humidity : "--");
    ui_label_set(s_page.wind, w->valid ? w->wind : "--");
    ui_label_set(s_page.updated, w->updated[0] && w->valid ? w->updated : "--");

    uint32_t color = live ? t->ok
                     : !strcmp(w->state, "STALE") ? t->warn : t->error;
    if (!w->valid && !w->state[0])
        color = t->offline;
    ui_status_set(&s_page.state, w->state[0] ? w->state : "ERROR", color);
    ui_label_set(s_page.note, w->error);
    ui_label_set_color(s_page.note, t->text_muted);
}

static const UiPage s_weather_page = {
    .id = "weather",
    .create = weather_create,
    .update = weather_update,
    .theme_changed = weather_theme_changed,
};

__attribute__((constructor)) static void weather_page_register(void)
{
    ui_page_register(&s_weather_page);
}
