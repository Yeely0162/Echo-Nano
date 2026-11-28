/* Clock page: a large system clock with a separate seconds field.
 *
 * The page builds its LVGL objects once.  Every update only changes label
 * text, and ui_label_set() skips unchanged strings, so the second hand does
 * not rebuild or invalidate the page: LVGL repaints just the changed label.
 * Time comes from the daemon snapshot, which the sampler refreshes once a
 * second from the system clock.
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
    lv_obj_t *hm, *sec, *date, *weekday, *note;
} ClockPage;

static ClockPage s_page;

static void build(lv_obj_t *scr)
{
    const EchoUiTheme *t = ui_theme();
    lv_obj_clean(scr);
    lv_obj_set_style_bg_color(scr, lv_color_hex(t->bg), 0);

    ui_label_create(scr, 6, 4, 130, "CLOCK", t->text_muted, UI_FONT_LABEL,
                    LV_TEXT_ALIGN_LEFT);
    ui_divider_create(scr, 0, 22, UI_SCREEN_W);

    s_page.hm = ui_label_create(scr, 0, 56, UI_SCREEN_W, "--:--", t->text,
                                UI_FONT_CLOCK, LV_TEXT_ALIGN_CENTER);
    s_page.sec = ui_label_create(scr, 0, 124, UI_SCREEN_W, "--", t->accent,
                                 UI_FONT_DISPLAY, LV_TEXT_ALIGN_CENTER);
    s_page.weekday = ui_label_create(scr, 0, 168, UI_SCREEN_W, "---", t->text,
                                     UI_FONT_TITLE, LV_TEXT_ALIGN_CENTER);
    s_page.date = ui_label_create(scr, 0, 194, UI_SCREEN_W, "--", t->text_muted,
                                  UI_FONT_BODY, LV_TEXT_ALIGN_CENTER);

    ui_divider_create(scr, 6, 336, 130);
    s_page.note = ui_label_create(scr, 6, 346, 130, "System time", t->text_muted,
                                  UI_FONT_LABEL, LV_TEXT_ALIGN_LEFT);

    lv_obj_invalidate(scr);
}

static lv_obj_t *clock_create(void)
{
    s_page.screen = ui_screen_create();
    build(s_page.screen);
    return s_page.screen;
}

static void clock_theme_changed(void)
{
    if (s_page.screen)
        build(s_page.screen);
}

static void clock_update(const DashboardSnapshot *s)
{
    if (!s_page.screen || !s)
        return;
    static uint32_t last_ms;
    uint32_t now = lv_tick_get();
    if (last_ms && now - last_ms < 200)
        return;
    last_ms = now;

    char hm[12] = "--:--", sec[12] = "--";
    if (s->clock_hms[0]) {
        if (s->time_12h) {
            /* "9:41:07 AM": drop the seconds from the large line and keep
             * them with the meridiem in the accent row. */
            char buf[16];
            snprintf(buf, sizeof(buf), "%s", s->clock_hms);
            char *colon = strrchr(buf, ':');
            char *space = strrchr(buf, ' ');
            if (colon && space && space > colon) {
                *colon = 0;
                *space = 0;
                snprintf(hm, sizeof(hm), "%s", buf);
                snprintf(sec, sizeof(sec), "%s %s", colon + 1, space + 1);
            } else {
                snprintf(hm, sizeof(hm), "%s", buf);
            }
        } else {
            snprintf(hm, sizeof(hm), "%.5s", s->clock_hms);
            size_t len = strlen(s->clock_hms);
            if (len >= 8)
                snprintf(sec, sizeof(sec), "%s", s->clock_hms + 6);
        }
    }
    ui_label_set(s_page.hm, hm);
    ui_label_set(s_page.sec, sec);
    ui_label_set(s_page.weekday, s->weekday[0] ? s->weekday : "---");
    ui_label_set(s_page.date, s->date[0] ? s->date : "--");
}

static const UiPage s_clock_page = {
    .id = "clock",
    .create = clock_create,
    .update = clock_update,
    .theme_changed = clock_theme_changed,
};

__attribute__((constructor)) static void clock_page_register(void)
{
    ui_page_register(&s_clock_page);
}
