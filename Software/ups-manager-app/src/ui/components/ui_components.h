#ifndef ECHO_UI_COMPONENTS_H
#define ECHO_UI_COMPONENTS_H

#include <stdint.h>

#include "lvgl.h"
#include "ui/core/ui_theme.h"

/* Reusable primitives shared by all pages.  They only create/style LVGL
 * objects; they never read providers or hardware. */

lv_obj_t *ui_screen_create(void);
lv_obj_t *ui_card_create(lv_obj_t *parent, int x, int y, int w, int h);

lv_obj_t *ui_label_create(lv_obj_t *parent, int x, int y, int w,
                          const char *text, uint32_t color,
                          const lv_font_t *font, lv_text_align_t align);
void ui_label_set(lv_obj_t *label, const char *text);
void ui_label_set_color(lv_obj_t *label, uint32_t color);
void ui_label_set_font(lv_obj_t *label, const lv_font_t *font);

/* Caption + right-aligned value + optional unit. */
typedef struct {
    lv_obj_t *caption;
    lv_obj_t *value;
    lv_obj_t *unit;
} UiMetric;

void ui_metric_create(UiMetric *m, lv_obj_t *parent, int x, int y, int w,
                      int value_w, const char *caption, const char *unit,
                      const lv_font_t *value_font);
void ui_metric_set(UiMetric *m, const char *value, uint32_t color);
void ui_metric_set_visible(UiMetric *m, int visible);

/* Dot + status text. */
typedef struct {
    lv_obj_t *dot;
    lv_obj_t *text;
} UiStatus;

void ui_status_create(UiStatus *s, lv_obj_t *parent, int x, int y, int w);
void ui_status_set(UiStatus *s, const char *text, uint32_t color);

typedef struct {
    lv_obj_t *track;
    lv_obj_t *fill;
    int w;
    int h;
    int last_pct;
    uint32_t last_color;
} UiBar;

void ui_bar_create(UiBar *b, lv_obj_t *parent, int x, int y, int w, int h);
void ui_bar_set(UiBar *b, int percent, uint32_t color);

typedef struct {
    lv_obj_t *caption;
    lv_obj_t *value;
} UiRow;

void ui_row_create(UiRow *r, lv_obj_t *parent, int x, int y, int w,
                   int value_w, const char *caption);
void ui_row_set(UiRow *r, const char *value, uint32_t color);

void ui_divider_create(lv_obj_t *parent, int x, int y, int w);

/* Compact label/value row for Settings/System pages. */
lv_obj_t *ui_kv_create(lv_obj_t *parent, int x, int y, int w, int value_w,
                       const char *label);

/* Artificial-horizon HUD.  roll/pitch in degrees. */
typedef struct {
    lv_obj_t *obj;
    double roll;
    double pitch;
    int valid;
} UiHorizon;

void ui_horizon_create(UiHorizon *h, lv_obj_t *parent, int x, int y,
                       int w, int height);
void ui_horizon_set(UiHorizon *h, double roll_deg, double pitch_deg,
                    int valid);

/* Full-size artificial horizon for the IMU page.  The disc is filled with
 * sky/ground scanlines clipped to the circle, so the horizon rotates and
 * translates without a canvas buffer or an image. */
typedef struct {
    lv_obj_t *obj;
    double roll;
    double pitch;
    int valid;
    int last_roll10;
    int last_pitch10;
    int last_valid;
    int inited;
} UiAttitude;

void ui_attitude_create(UiAttitude *a, lv_obj_t *parent, int x, int y,
                        int size);
void ui_attitude_set(UiAttitude *a, double roll_deg, double pitch_deg,
                     int valid);

/* Round clock face with hour, minute and second hands.  Redraws only when
 * the displayed second changes. */
typedef struct {
    lv_obj_t *obj;
    int hour;
    int minute;
    int second;
    int valid;
    int inited;
} UiAnalogClock;

void ui_analog_clock_create(UiAnalogClock *c, lv_obj_t *parent, int x, int y,
                            int size);
void ui_analog_clock_set(UiAnalogClock *c, int hour, int minute, int second,
                         int valid);

/* ---- weather icon ----
 *
 * Drawn from LVGL primitives (discs, a pill and lines), so it needs no icon
 * font and stays crisp at any size on the bpp-1 panel.  The kind is chosen
 * from the provider's WMO description ("Clear", "Partly cloudy", "Rain"...). */
enum UiWeatherKind {
    UI_WEATHER_UNKNOWN = 0,
    UI_WEATHER_CLEAR,
    UI_WEATHER_PARTLY,
    UI_WEATHER_CLOUDY,
    UI_WEATHER_RAIN,
    UI_WEATHER_SNOW,
    UI_WEATHER_FOG,
    UI_WEATHER_STORM,
    UI_WEATHER_HEAVY_RAIN,
};

typedef struct {
    lv_obj_t *obj;
    int kind;
    int valid;
} UiWeatherIcon;

int ui_weather_kind_from_text(const char *description);
void ui_weather_icon_create(UiWeatherIcon *w, lv_obj_t *parent, int x, int y,
                            int size);
void ui_weather_icon_set(UiWeatherIcon *w, const char *description, int valid);

#endif
