#define _GNU_SOURCE
#include "ui/components/ui_components.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "ui/core/ui_tokens.h"
#include "ui/fonts/ui_fonts.h"

static lv_color_t col(uint32_t rgb)
{
    return lv_color_hex(rgb);
}

lv_obj_t *ui_screen_create(void)
{
    const EchoUiTheme *t = ui_theme();
    lv_obj_t *scr = lv_obj_create(NULL);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(scr, col(t->bg), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(scr, 0, 0);
    lv_obj_set_style_border_width(scr, 0, 0);
    lv_obj_set_style_radius(scr, 0, 0);
    return scr;
}

lv_obj_t *ui_card_create(lv_obj_t *parent, int x, int y, int w, int h)
{
    const EchoUiTheme *t = ui_theme();
    lv_obj_t *card = lv_obj_create(parent);
    lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(card, x, y);
    lv_obj_set_size(card, w, h);
    lv_obj_set_style_bg_color(card, col(t->surface), 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(card, UI_BORDER_W, 0);
    lv_obj_set_style_border_color(card, col(t->border), 0);
    lv_obj_set_style_radius(card, UI_RADIUS_CARD, 0);
    lv_obj_set_style_pad_all(card, 0, 0);
    return card;
}

lv_obj_t *ui_label_create(lv_obj_t *parent, int x, int y, int w,
                          const char *text, uint32_t color,
                          const lv_font_t *font, lv_text_align_t align)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_label_set_text(label, text ? text : "");
    lv_obj_set_style_text_color(label, col(color), 0);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_pad_all(label, 0, 0);
    lv_obj_set_pos(label, x, y);
    if (w > 0) {
        lv_obj_set_width(label, w);
        lv_obj_set_style_text_align(label, align, 0);
    }
    lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_CLIP);
    return label;
}

void ui_label_set(lv_obj_t *label, const char *text)
{
    if (!label || !text)
        return;
    const char *current = lv_label_get_text(label);
    if (!current || strcmp(current, text) != 0)
        lv_label_set_text(label, text);
}

void ui_label_set_color(lv_obj_t *label, uint32_t color)
{
    if (!label)
        return;
    if (lv_color_eq(lv_obj_get_style_text_color(label, 0), col(color)))
        return;
    lv_obj_set_style_text_color(label, col(color), 0);
}

void ui_label_set_font(lv_obj_t *label, const lv_font_t *font)
{
    if (!label)
        return;
    if (lv_obj_get_style_text_font(label, 0) == font)
        return;
    lv_obj_set_style_text_font(label, font, 0);
}

void ui_metric_create(UiMetric *m, lv_obj_t *parent, int x, int y, int w,
                      int value_w, const char *caption, const char *unit,
                      const lv_font_t *value_font)
{
    const EchoUiTheme *t = ui_theme();
    memset(m, 0, sizeof(*m));
    m->caption = ui_label_create(parent, x, y, w - 2, caption,
                                 t->text_secondary, UI_FONT_LABEL,
                                 LV_TEXT_ALIGN_LEFT);
    m->value = ui_label_create(parent, x, y + 14, value_w, "--",
                               t->text, value_font, LV_TEXT_ALIGN_RIGHT);
    if (unit && unit[0]) {
        int unit_y = y + 14 + value_font->line_height -
                     lv_font_montserrat_12.line_height;
        m->unit = ui_label_create(parent, x + value_w + 2, unit_y, 0, unit,
                                  t->text_muted, UI_FONT_LABEL,
                                  LV_TEXT_ALIGN_LEFT);
    }
}

void ui_metric_set(UiMetric *m, const char *value, uint32_t color)
{
    ui_label_set(m->value, value);
    ui_label_set_color(m->value, color);
    if (m->unit)
        ui_label_set_color(m->unit, color);
}

void ui_metric_set_visible(UiMetric *m, int visible)
{
    lv_obj_t *objs[] = { m->caption, m->value, m->unit };
    for (unsigned i = 0; i < sizeof(objs) / sizeof(objs[0]); i++) {
        if (!objs[i])
            continue;
        if (visible)
            lv_obj_remove_flag(objs[i], LV_OBJ_FLAG_HIDDEN);
        else
            lv_obj_add_flag(objs[i], LV_OBJ_FLAG_HIDDEN);
    }
}

void ui_status_create(UiStatus *s, lv_obj_t *parent, int x, int y, int w)
{
    const EchoUiTheme *t = ui_theme();
    s->dot = lv_obj_create(parent);
    lv_obj_remove_flag(s->dot, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(s->dot, x, y + 4);
    lv_obj_set_size(s->dot, 6, 6);
    lv_obj_set_style_radius(s->dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(s->dot, col(t->offline), 0);
    lv_obj_set_style_bg_opa(s->dot, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s->dot, 0, 0);
    lv_obj_set_style_pad_all(s->dot, 0, 0);

    s->text = ui_label_create(parent, x + 10, y, w - 10, "OFFLINE",
                              t->offline, UI_FONT_LABEL, LV_TEXT_ALIGN_LEFT);
}

void ui_status_set(UiStatus *s, const char *text, uint32_t color)
{
    ui_label_set(s->text, text);
    ui_label_set_color(s->text, color);
    if (!lv_color_eq(lv_obj_get_style_bg_color(s->dot, 0), col(color)))
        lv_obj_set_style_bg_color(s->dot, col(color), 0);
}

void ui_bar_create(UiBar *b, lv_obj_t *parent, int x, int y, int w, int h)
{
    const EchoUiTheme *t = ui_theme();
    b->w = w;
    b->h = h;
    b->last_pct = -1;
    b->last_color = 0xFFFFFFFFu;
    b->track = lv_obj_create(parent);
    lv_obj_remove_flag(b->track, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(b->track, x, y);
    lv_obj_set_size(b->track, w, h);
    lv_obj_set_style_bg_color(b->track, col(t->surface_alt), 0);
    lv_obj_set_style_bg_opa(b->track, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(b->track, UI_RADIUS_BAR, 0);
    lv_obj_set_style_border_width(b->track, 0, 0);
    lv_obj_set_style_pad_all(b->track, 0, 0);

    b->fill = lv_obj_create(b->track);
    lv_obj_remove_flag(b->fill, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(b->fill, 0, 0);
    lv_obj_set_size(b->fill, 1, h);
    lv_obj_set_style_bg_color(b->fill, col(t->accent), 0);
    lv_obj_set_style_bg_opa(b->fill, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(b->fill, UI_RADIUS_BAR, 0);
    lv_obj_set_style_border_width(b->fill, 0, 0);
    lv_obj_set_style_pad_all(b->fill, 0, 0);
}

void ui_bar_set(UiBar *b, int percent, uint32_t color)
{
    if (percent < 0)
        percent = 0;
    if (percent > 100)
        percent = 100;
    if (percent <= 0) {
        if (!lv_obj_has_flag(b->fill, LV_OBJ_FLAG_HIDDEN))
            lv_obj_add_flag(b->fill, LV_OBJ_FLAG_HIDDEN);
        b->last_pct = 0;
        return;
    }
    if (b->last_pct == percent && b->last_color == color)
        return;
    b->last_pct = percent;
    b->last_color = color;
    lv_obj_remove_flag(b->fill, LV_OBJ_FLAG_HIDDEN);
    int w = b->w * percent / 100;
    if (w < 1)
        w = 1;
    lv_obj_set_size(b->fill, w, b->h);
    lv_obj_set_style_bg_color(b->fill, col(color), 0);
}

void ui_row_create(UiRow *r, lv_obj_t *parent, int x, int y, int w,
                   int value_w, const char *caption)
{
    const EchoUiTheme *t = ui_theme();
    r->caption = ui_label_create(parent, x, y, w - value_w - 4, caption,
                                 t->text_secondary, UI_FONT_LABEL,
                                 LV_TEXT_ALIGN_LEFT);
    r->value = ui_label_create(parent, x + w - value_w, y, value_w, "--",
                               t->text, UI_FONT_VALUE, LV_TEXT_ALIGN_RIGHT);
}

void ui_row_set(UiRow *r, const char *value, uint32_t color)
{
    ui_label_set(r->value, value);
    ui_label_set_color(r->value, color);
}

void ui_divider_create(lv_obj_t *parent, int x, int y, int w)
{
    const EchoUiTheme *t = ui_theme();
    lv_obj_t *line = lv_obj_create(parent);
    lv_obj_remove_flag(line, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(line, x, y);
    lv_obj_set_size(line, w, 1);
    lv_obj_set_style_bg_color(line, col(t->border), 0);
    lv_obj_set_style_bg_opa(line, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(line, 0, 0);
    lv_obj_set_style_pad_all(line, 0, 0);
}

/* ---- artificial horizon ---- */

static void horizon_draw(lv_event_t *e)
{
    lv_obj_t *obj = lv_event_get_current_target(e);
    UiHorizon *h = lv_obj_get_user_data(obj);
    if (!h)
        return;
    const EchoUiTheme *t = ui_theme();
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t coords;
    lv_obj_get_coords(obj, &coords);

    lv_draw_rect_dsc_t bg;
    lv_draw_rect_dsc_init(&bg);
    bg.base.layer = layer;
    bg.radius = LV_RADIUS_CIRCLE;
    bg.bg_color = col(t->horizon_bg);
    bg.bg_opa = LV_OPA_COVER;
    bg.border_width = 1;
    bg.border_color = col(t->border);
    bg.border_opa = LV_OPA_COVER;
    lv_draw_rect(layer, &bg, &coords);

    int cx = (coords.x1 + coords.x2) / 2;
    int cy = (coords.y1 + coords.y2) / 2;
    int r = LV_MIN(lv_area_get_width(&coords), lv_area_get_height(&coords)) / 2 - 1;
    if (r < 8)
        return;

    uint32_t line_color = h->valid ? t->horizon_line : t->disabled;
    uint32_t axis_color = h->valid ? t->horizon_axis : t->disabled;
    double roll = h->valid ? h->roll * (3.14159265358979323846 / 180.0) : 0.0;
    double pitch = h->valid ? h->pitch : 0.0;
    double px_per_deg = 1.2;
    double off = pitch * px_per_deg;
    if (off > r * 0.6)
        off = r * 0.6;
    if (off < -r * 0.6)
        off = -r * 0.6;

    double dirx = cos(-roll), diry = sin(-roll);
    double nx = -diry, ny = dirx;

    for (int k = -2; h->valid && k <= 2; k++) {
        double d = k * 20.0 + off;
        if (d >= r - 2 || d <= -r + 2)
            continue;
        double half = sqrt((double)r * r - d * d) - 2.0;
        if (half <= 1.0)
            continue;
        double px = cx + nx * d;
        double py = cy + ny * d;
        lv_draw_line_dsc_t line;
        lv_draw_line_dsc_init(&line);
        line.base.layer = layer;
        line.color = col(k == 0 ? axis_color : line_color);
        line.width = k == 0 ? 2 : 1;
        line.opa = k == 0 ? LV_OPA_COVER : LV_OPA_80;
        line.p1.x = (int)(px - dirx * half);
        line.p1.y = (int)(py - diry * half);
        line.p2.x = (int)(px + dirx * half);
        line.p2.y = (int)(py + diry * half);
        lv_draw_line(layer, &line);
    }

    /* Fixed aircraft reticle. */
    lv_draw_line_dsc_t ret;
    lv_draw_line_dsc_init(&ret);
    ret.base.layer = layer;
    ret.color = col(axis_color);
    ret.width = 2;
    ret.opa = LV_OPA_COVER;
    ret.p1.x = cx - 24; ret.p1.y = cy;
    ret.p2.x = cx - 8;  ret.p2.y = cy;
    lv_draw_line(layer, &ret);
    ret.p1.x = cx + 8;  ret.p1.y = cy;
    ret.p2.x = cx + 24; ret.p2.y = cy;
    lv_draw_line(layer, &ret);

    lv_draw_rect_dsc_t dot;
    lv_draw_rect_dsc_init(&dot);
    dot.base.layer = layer;
    dot.radius = LV_RADIUS_CIRCLE;
    dot.bg_color = col(axis_color);
    dot.bg_opa = LV_OPA_COVER;
    lv_area_t dot_area = { cx - 1, cy - 1, cx + 1, cy + 1 };
    lv_draw_rect(layer, &dot, &dot_area);
}

void ui_horizon_create(UiHorizon *h, lv_obj_t *parent, int x, int y,
                       int w, int height)
{
    memset(h, 0, sizeof(*h));
    h->obj = lv_obj_create(parent);
    lv_obj_remove_flag(h->obj, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(h->obj, x, y);
    lv_obj_set_size(h->obj, w, height);
    lv_obj_set_style_bg_opa(h->obj, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(h->obj, 0, 0);
    lv_obj_set_style_pad_all(h->obj, 0, 0);
    lv_obj_set_user_data(h->obj, h);
    lv_obj_add_event_cb(h->obj, horizon_draw, LV_EVENT_DRAW_MAIN, NULL);
}

void ui_horizon_set(UiHorizon *h, double roll_deg, double pitch_deg,
                    int valid)
{
    h->roll = roll_deg;
    h->pitch = pitch_deg;
    h->valid = valid;
    lv_obj_invalidate(h->obj);
}

lv_obj_t *ui_kv_create(lv_obj_t *parent, int x, int y, int w, int value_w,
                       const char *label)
{
    const EchoUiTheme *t = ui_theme();
    ui_label_create(parent, x, y, w - value_w - 4, label, t->text_secondary,
                    UI_FONT_LABEL, LV_TEXT_ALIGN_LEFT);
    return ui_label_create(parent, x + w - value_w, y, value_w, "--", t->text,
                           UI_FONT_LABEL, LV_TEXT_ALIGN_RIGHT);
}

/* ---- weather icon ---- */

int ui_weather_kind_from_text(const char *description)
{
    if (!description || !description[0])
        return UI_WEATHER_UNKNOWN;
    if (strcasestr(description, "thunder") ||
        strcasestr(description, "storm"))
        return UI_WEATHER_STORM;
    if (strcasestr(description, "heavy rain") ||
        strcasestr(description, "downpour"))
        return UI_WEATHER_HEAVY_RAIN;
    if (strcasestr(description, "snow") || strcasestr(description, "sleet") ||
        strcasestr(description, "hail"))
        return UI_WEATHER_SNOW;
    if (strcasestr(description, "rain") || strcasestr(description, "drizzle") ||
        strcasestr(description, "shower"))
        return UI_WEATHER_RAIN;
    if (strcasestr(description, "fog") || strcasestr(description, "mist") ||
        strcasestr(description, "haze"))
        return UI_WEATHER_FOG;
    if (strcasestr(description, "partly") || strcasestr(description, "scattered") ||
        strcasestr(description, "mostly clear"))
        return UI_WEATHER_PARTLY;
    if (strcasestr(description, "cloud") || strcasestr(description, "overcast"))
        return UI_WEATHER_CLOUDY;
    if (strcasestr(description, "clear") || strcasestr(description, "sunny") ||
        strcasestr(description, "fair"))
        return UI_WEATHER_CLEAR;
    return UI_WEATHER_UNKNOWN;
}

static void wicon_disc(lv_layer_t *layer, int cx, int cy, int r, uint32_t rgb)
{
    if (r < 1)
        return;
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.base.layer = layer;
    d.bg_color = col(rgb);
    d.bg_opa = LV_OPA_COVER;
    d.border_width = 0;
    d.radius = LV_RADIUS_CIRCLE;
    lv_area_t a = { cx - r, cy - r, cx + r, cy + r };
    lv_draw_rect(layer, &d, &a);
}

static void wicon_line(lv_layer_t *layer, int x1, int y1, int x2, int y2,
                       int width, uint32_t rgb)
{
    lv_draw_line_dsc_t l;
    lv_draw_line_dsc_init(&l);
    l.base.layer = layer;
    l.color = col(rgb);
    l.width = width;
    l.opa = LV_OPA_COVER;
    l.p1.x = x1;
    l.p1.y = y1;
    l.p2.x = x2;
    l.p2.y = y2;
    lv_draw_line(layer, &l);
}

static void wicon_rays(lv_layer_t *layer, int cx, int cy, int r, uint32_t rgb)
{
    for (int i = 0; i < 8; i++) {
        double a = i * 3.14159265358979323846 / 4.0;
        int dx = (int)(cos(a) * 1000);
        int dy = (int)(sin(a) * 1000);
        int x1 = cx + dx * (r + 3) / 1000;
        int y1 = cy + dy * (r + 3) / 1000;
        int x2 = cx + dx * (r + 9) / 1000;
        int y2 = cy + dy * (r + 9) / 1000;
        wicon_line(layer, x1, y1, x2, y2, 2, rgb);
    }
}

/* Three overlapping discs on a pill: a cloud silhouette that stays legible
 * at 40 px and at 72 px without an icon font. */
static void wicon_cloud(lv_layer_t *layer, int cx, int cy, int s, uint32_t rgb)
{
    int r = (int)(s * 0.17);
    wicon_disc(layer, cx - (int)(s * 0.17), cy + (int)(s * 0.03), r, rgb);
    wicon_disc(layer, cx, cy - (int)(s * 0.06), (int)(s * 0.23), rgb);
    wicon_disc(layer, cx + (int)(s * 0.18), cy + (int)(s * 0.03), r, rgb);

    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.base.layer = layer;
    d.bg_color = col(rgb);
    d.bg_opa = LV_OPA_COVER;
    d.border_width = 0;
    int h = (int)(s * 0.22);
    d.radius = h / 2;
    lv_area_t a = { cx - (int)(s * 0.31), cy + (int)(s * 0.01),
                    cx + (int)(s * 0.31), cy + (int)(s * 0.01) + h };
    lv_draw_rect(layer, &d, &a);
}

static void weather_icon_draw(lv_event_t *e)
{
    lv_obj_t *obj = lv_event_get_current_target(e);
    UiWeatherIcon *w = lv_obj_get_user_data(obj);
    if (!w)
        return;
    const EchoUiTheme *t = ui_theme();
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t coords;
    lv_obj_get_coords(obj, &coords);
    int s = LV_MIN(lv_area_get_width(&coords), lv_area_get_height(&coords));
    if (s < 12)
        return;
    int cx = (coords.x1 + coords.x2) / 2;
    int cy = (coords.y1 + coords.y2) / 2;

    uint32_t sun = w->valid ? t->warn : t->disabled;
    uint32_t cloud = w->valid ? t->text_secondary : t->disabled;
    uint32_t wet = w->valid ? t->accent : t->disabled;

    switch (w->kind) {
    case UI_WEATHER_CLEAR: {
        int r = (int)(s * 0.20);
        wicon_rays(layer, cx, cy, r, sun);
        wicon_disc(layer, cx, cy, r, sun);
        break;
    }
    case UI_WEATHER_PARTLY: {
        int r = (int)(s * 0.16);
        int sx = cx + (int)(s * 0.14), sy = cy - (int)(s * 0.14);
        wicon_rays(layer, sx, sy, r, sun);
        wicon_disc(layer, sx, sy, r, sun);
        wicon_cloud(layer, cx - (int)(s * 0.05), cy + (int)(s * 0.1),
                    (int)(s * 0.86), cloud);
        break;
    }
    case UI_WEATHER_RAIN:
        wicon_cloud(layer, cx, cy - (int)(s * 0.10), s, cloud);
        for (int i = -1; i <= 1; i++) {
            int x = cx + i * (int)(s * 0.18);
            wicon_line(layer, x + (int)(s * 0.03), cy + (int)(s * 0.23),
                       x - (int)(s * 0.02), cy + (int)(s * 0.38), 2, wet);
        }
        break;
    case UI_WEATHER_HEAVY_RAIN:
        /* Denser, longer streaks so heavy rain is distinct from light rain
         * even at 24 px in the forecast strip. */
        wicon_cloud(layer, cx, cy - (int)(s * 0.12), s, cloud);
        for (int i = -2; i <= 2; i++) {
            int x = cx + i * (int)(s * 0.14);
            wicon_line(layer, x + (int)(s * 0.04), cy + (int)(s * 0.20),
                       x - (int)(s * 0.03), cy + (int)(s * 0.42), 2, wet);
        }
        break;
    case UI_WEATHER_SNOW:
        wicon_cloud(layer, cx, cy - (int)(s * 0.10), s, cloud);
        for (int i = -1; i <= 1; i++)
            wicon_disc(layer, cx + i * (int)(s * 0.18),
                       cy + (int)(s * 0.30), 2, wet);
        break;
    case UI_WEATHER_STORM:
        wicon_cloud(layer, cx, cy - (int)(s * 0.12), s, cloud);
        wicon_line(layer, cx + (int)(s * 0.03), cy + (int)(s * 0.20),
                   cx - (int)(s * 0.07), cy + (int)(s * 0.36), 3, sun);
        wicon_line(layer, cx - (int)(s * 0.07), cy + (int)(s * 0.36),
                   cx + (int)(s * 0.02), cy + (int)(s * 0.36), 3, sun);
        wicon_line(layer, cx + (int)(s * 0.02), cy + (int)(s * 0.36),
                   cx - (int)(s * 0.08), cy + (int)(s * 0.50), 3, sun);
        break;
    case UI_WEATHER_FOG:
        for (int i = 0; i < 3; i++) {
            int y = cy - (int)(s * 0.14) + i * (int)(s * 0.14);
            int half = (int)(s * (0.30 - i * 0.03));
            wicon_line(layer, cx - half, y, cx + half, y, 3, cloud);
        }
        break;
    case UI_WEATHER_CLOUDY:
    case UI_WEATHER_UNKNOWN:
    default:
        wicon_cloud(layer, cx, cy, s, cloud);
        break;
    }
}

void ui_weather_icon_create(UiWeatherIcon *w, lv_obj_t *parent, int x, int y,
                            int size)
{
    memset(w, 0, sizeof(*w));
    w->kind = UI_WEATHER_UNKNOWN;
    w->obj = lv_obj_create(parent);
    lv_obj_remove_flag(w->obj, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(w->obj, x, y);
    lv_obj_set_size(w->obj, size, size);
    lv_obj_set_style_bg_opa(w->obj, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(w->obj, 0, 0);
    lv_obj_set_style_pad_all(w->obj, 0, 0);
    lv_obj_set_user_data(w->obj, w);
    lv_obj_add_event_cb(w->obj, weather_icon_draw, LV_EVENT_DRAW_MAIN, NULL);
}

void ui_weather_icon_set(UiWeatherIcon *w, const char *description, int valid)
{
    if (!w || !w->obj)
        return;
    int kind = valid ? ui_weather_kind_from_text(description)
                     : UI_WEATHER_UNKNOWN;
    int changed = kind != w->kind || valid != w->valid;
    w->kind = kind;
    w->valid = valid ? 1 : 0;
    if (changed)
        lv_obj_invalidate(w->obj);
}

/* ---- full-size artificial horizon ---- */

#define UI_DEG2RAD 0.017453292519943295

static void draw_fill(lv_layer_t *layer, int x1, int y1, int x2, int y2,
                      uint32_t rgb)
{
    if (x2 < x1 || y2 < y1)
        return;
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.base.layer = layer;
    d.bg_color = col(rgb);
    d.bg_opa = LV_OPA_COVER;
    d.border_width = 0;
    d.radius = 0;
    lv_area_t a = { x1, y1, x2, y2 };
    lv_draw_rect(layer, &d, &a);
}

static void draw_segment(lv_layer_t *layer, int x1, int y1, int x2, int y2,
                         int width, uint32_t rgb, lv_opa_t opa)
{
    lv_draw_line_dsc_t l;
    lv_draw_line_dsc_init(&l);
    l.base.layer = layer;
    l.color = col(rgb);
    l.width = width;
    l.opa = opa;
    l.p1.x = x1;
    l.p1.y = y1;
    l.p2.x = x2;
    l.p2.y = y2;
    lv_draw_line(layer, &l);
}

static void attitude_draw(lv_event_t *e)
{
    lv_obj_t *obj = lv_event_get_current_target(e);
    UiAttitude *a = lv_obj_get_user_data(obj);
    if (!a)
        return;
    const EchoUiTheme *t = ui_theme();
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t c;
    lv_obj_get_coords(obj, &c);
    int w = lv_area_get_width(&c);
    int h = lv_area_get_height(&c);
    int r = LV_MIN(w, h) / 2 - 1;
    if (r < 10)
        return;
    int cx = (c.x1 + c.x2) / 2;
    int cy = (c.y1 + c.y2) / 2;

    if (!a->valid) {
        lv_draw_rect_dsc_t d;
        lv_draw_rect_dsc_init(&d);
        d.base.layer = layer;
        d.bg_color = col(t->surface_alt);
        d.bg_opa = LV_OPA_COVER;
        d.radius = LV_RADIUS_CIRCLE;
        d.border_width = 1;
        d.border_color = col(t->border);
        d.border_opa = LV_OPA_COVER;
        lv_draw_rect(layer, &d, &c);
        /* An explicit no-data horizon: a dashed line, never a made-up pose. */
        for (int x = cx - r / 2; x < cx + r / 2; x += 7)
            draw_segment(layer, x, cy, x + 3, cy, 1, t->disabled,
                         LV_OPA_COVER);
        draw_segment(layer, cx - r / 5, cy, cx - 3, cy, 2, t->offline,
                     LV_OPA_COVER);
        draw_segment(layer, cx + 3, cy, cx + r / 5, cy, 2, t->offline,
                     LV_OPA_COVER);
        return;
    }

    double rad = a->roll * UI_DEG2RAD;
    double dirx = cos(-rad), diry = sin(-rad);
    double nx = -diry, ny = dirx;
    double px_per_deg = r / 24.0;   /* about +-25 deg of pitch visible */
    double off = a->pitch * px_per_deg;
    if (off > r * 0.62)
        off = r * 0.62;
    if (off < -r * 0.62)
        off = -r * 0.62;

    /* Sky/ground scanline fill clipped to the disc.  Each row is split at
     * the point where the rotated horizon crosses it. */
    for (int y = cy - r + 1; y <= cy + r - 1; y++) {
        int dy = y - cy;
        int half = (int)sqrt((double)r * r - (double)dy * dy);
        if (half < 1)
            continue;
        int xl = cx - half, xr = cx + half;
        double s1 = nx * (-half) + ny * dy - off;
        double s2 = nx * (half) + ny * dy - off;
        if (s1 <= 0.0 && s2 <= 0.0) {
            draw_fill(layer, xl, y, xr, y, t->horizon_sky);
        } else if (s1 >= 0.0 && s2 >= 0.0) {
            draw_fill(layer, xl, y, xr, y, t->horizon_ground);
        } else {
            double f = s1 / (s1 - s2);
            int split = xl + (int)(f * (double)(xr - xl));
            if (split < xl)
                split = xl;
            if (split > xr)
                split = xr;
            if (s1 < 0.0) {
                draw_fill(layer, xl, y, split, y, t->horizon_sky);
                draw_fill(layer, split + 1, y, xr, y, t->horizon_ground);
            } else {
                draw_fill(layer, xl, y, split, y, t->horizon_ground);
                draw_fill(layer, split + 1, y, xr, y, t->horizon_sky);
            }
        }
    }

    /* Horizon and pitch ladder, both clipped to the disc by chord length. */
    double hx = cx + nx * off, hy = cy + ny * off;
    double chord = sqrt((double)r * r - off * off) - 1.0;
    if (chord > 1.0) {
        draw_segment(layer, (int)(hx - dirx * chord),
                     (int)(hy - diry * chord),
                     (int)(hx + dirx * chord),
                     (int)(hy + diry * chord), 2, t->horizon_line,
                     LV_OPA_COVER);
    }
    for (int k = -2; k <= 2; k++) {
        if (k == 0)
            continue;
        double d = off + k * (r / 6.0);
        if (d <= -r + 3 || d >= r - 3)
            continue;
        double half = sqrt((double)r * r - d * d) - 4.0;
        if (half < 2.0)
            continue;
        double px = cx + nx * d, py = cy + ny * d;
        draw_segment(layer, (int)(px - dirx * half),
                     (int)(py - diry * half),
                     (int)(px + dirx * half),
                     (int)(py + diry * half), 1, t->horizon_line,
                     LV_OPA_60);
    }

    /* Fixed roll scale on the rim. */
    for (int i = 0; i < 12; i++) {
        double ang = (-90.0 + i * 30.0) * UI_DEG2RAD;
        int inner = (i % 3 == 0) ? r - 7 : r - 4;
        draw_segment(layer,
                     cx + (int)(cos(ang) * inner),
                     cy + (int)(sin(ang) * inner),
                     cx + (int)(cos(ang) * (r - 1)),
                     cy + (int)(sin(ang) * (r - 1)), 1,
                     i % 3 == 0 ? t->text_secondary : t->text_muted,
                     LV_OPA_COVER);
    }

    /* Rim ring keeps the disc edge crisp over the scanline fill. */
    lv_draw_rect_dsc_t ring;
    lv_draw_rect_dsc_init(&ring);
    ring.base.layer = layer;
    ring.bg_opa = LV_OPA_TRANSP;
    ring.radius = LV_RADIUS_CIRCLE;
    ring.border_width = 1;
    ring.border_color = col(t->border);
    ring.border_opa = LV_OPA_COVER;
    lv_draw_rect(layer, &ring, &c);

    /* Fixed aircraft reticle. */
    draw_segment(layer, cx - r / 4, cy, cx - 6, cy, 2, t->text,
                 LV_OPA_COVER);
    draw_segment(layer, cx + 6, cy, cx + r / 4, cy, 2, t->text,
                 LV_OPA_COVER);
    wicon_disc(layer, cx, cy, 2, t->accent);
}

void ui_attitude_create(UiAttitude *a, lv_obj_t *parent, int x, int y,
                        int size)
{
    memset(a, 0, sizeof(*a));
    a->obj = lv_obj_create(parent);
    lv_obj_remove_flag(a->obj, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(a->obj, x, y);
    lv_obj_set_size(a->obj, size, size);
    lv_obj_set_style_bg_opa(a->obj, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(a->obj, 0, 0);
    lv_obj_set_style_pad_all(a->obj, 0, 0);
    lv_obj_set_user_data(a->obj, a);
    lv_obj_add_event_cb(a->obj, attitude_draw, LV_EVENT_DRAW_MAIN, NULL);
}

void ui_attitude_set(UiAttitude *a, double roll_deg, double pitch_deg,
                     int valid)
{
    if (!a || !a->obj)
        return;
    int roll10 = (int)(roll_deg * 10.0 + (roll_deg < 0 ? -0.5 : 0.5));
    int pitch10 = (int)(pitch_deg * 10.0 + (pitch_deg < 0 ? -0.5 : 0.5));
    int valid_i = valid ? 1 : 0;
    if (a->inited && roll10 == a->last_roll10 &&
        pitch10 == a->last_pitch10 && valid_i == a->last_valid)
        return;
    a->roll = roll_deg;
    a->pitch = pitch_deg;
    a->valid = valid_i;
    a->last_roll10 = roll10;
    a->last_pitch10 = pitch10;
    a->last_valid = valid_i;
    a->inited = 1;
    lv_obj_invalidate(a->obj);
}

/* ---- analog clock ---- */

static void analog_clock_draw(lv_event_t *e)
{
    lv_obj_t *obj = lv_event_get_current_target(e);
    UiAnalogClock *c = lv_obj_get_user_data(obj);
    if (!c)
        return;
    const EchoUiTheme *t = ui_theme();
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t area;
    lv_obj_get_coords(obj, &area);
    int w = lv_area_get_width(&area);
    int h = lv_area_get_height(&area);
    int r = LV_MIN(w, h) / 2 - 1;
    if (r < 15)
        return;
    int cx = (area.x1 + area.x2) / 2;
    int cy = (area.y1 + area.y2) / 2;

    lv_draw_rect_dsc_t face;
    lv_draw_rect_dsc_init(&face);
    face.base.layer = layer;
    face.bg_opa = LV_OPA_TRANSP;
    face.radius = LV_RADIUS_CIRCLE;
    face.border_width = 1;
    face.border_color = col(c->valid ? t->border : t->disabled);
    face.border_opa = LV_OPA_COVER;
    lv_draw_rect(layer, &face, &area);
    if (!c->valid)
        return;

    for (int i = 0; i < 12; i++) {
        double ang = (-90.0 + i * 30.0) * UI_DEG2RAD;
        int inner = (i % 3 == 0) ? r - 6 : r - 3;
        draw_segment(layer,
                     cx + (int)(cos(ang) * inner),
                     cy + (int)(sin(ang) * inner),
                     cx + (int)(cos(ang) * (r - 1)),
                     cy + (int)(sin(ang) * (r - 1)),
                     i % 3 == 0 ? 2 : 1,
                     i % 3 == 0 ? t->text_secondary : t->text_muted,
                     LV_OPA_COVER);
    }

    int hour = c->hour % 12;
    double ah = ((double)hour + c->minute / 60.0) * 30.0 - 90.0;
    double am = (double)c->minute * 6.0 - 90.0;
    double as = (double)c->second * 6.0 - 90.0;
    double rh = (double)r * 0.46, rm = (double)r * 0.66;
    double rs = (double)r * 0.76;
    draw_segment(layer, cx, cy,
                 cx + (int)(cos(ah * UI_DEG2RAD) * rh),
                 cy + (int)(sin(ah * UI_DEG2RAD) * rh), 3, t->text,
                 LV_OPA_COVER);
    draw_segment(layer, cx, cy,
                 cx + (int)(cos(am * UI_DEG2RAD) * rm),
                 cy + (int)(sin(am * UI_DEG2RAD) * rm), 2, t->text,
                 LV_OPA_COVER);
    draw_segment(layer, cx, cy,
                 cx + (int)(cos(as * UI_DEG2RAD) * rs),
                 cy + (int)(sin(as * UI_DEG2RAD) * rs), 1, t->accent,
                 LV_OPA_COVER);
    /* A short counterweight makes the second hand read as an instrument
     * needle rather than a generic line. */
    draw_segment(layer, cx, cy,
                 cx - (int)(cos(as * UI_DEG2RAD) * r * 0.10),
                 cy - (int)(sin(as * UI_DEG2RAD) * r * 0.10), 1, t->accent,
                 LV_OPA_COVER);
    wicon_disc(layer, cx, cy, 2, t->accent);
}

void ui_analog_clock_create(UiAnalogClock *c, lv_obj_t *parent, int x, int y,
                            int size)
{
    memset(c, 0, sizeof(*c));
    c->obj = lv_obj_create(parent);
    lv_obj_remove_flag(c->obj, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(c->obj, x, y);
    lv_obj_set_size(c->obj, size, size);
    lv_obj_set_style_bg_opa(c->obj, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(c->obj, 0, 0);
    lv_obj_set_style_pad_all(c->obj, 0, 0);
    lv_obj_set_user_data(c->obj, c);
    lv_obj_add_event_cb(c->obj, analog_clock_draw, LV_EVENT_DRAW_MAIN, NULL);
}

void ui_analog_clock_set(UiAnalogClock *c, int hour, int minute, int second,
                         int valid)
{
    if (!c || !c->obj)
        return;
    int valid_i = valid ? 1 : 0;
    if (c->inited && hour == c->hour && minute == c->minute &&
        second == c->second && valid_i == c->valid)
        return;
    c->hour = hour;
    c->minute = minute;
    c->second = second;
    c->valid = valid_i;
    c->inited = 1;
    lv_obj_invalidate(c->obj);
}

