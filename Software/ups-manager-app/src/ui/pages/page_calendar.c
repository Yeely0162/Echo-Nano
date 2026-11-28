/* Calendar page: a month grid plus upcoming events from a local file.
 *
 * There is no calendar service.  The only source is
 * /var/lib/echo-nano/calendar.conf; when the file is missing or has no
 * upcoming entries the page says so instead of showing invented events.
 */
#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "ui/components/ui_components.h"
#include "ui/core/ui_page.h"
#include "ui/core/ui_theme.h"
#include "ui/core/ui_tokens.h"
#include "ui/fonts/ui_fonts.h"

#define CAL_ROWS 6
#define CAL_CELLS (CAL_ROWS * 7)
#define CAL_EVENTS 4

typedef struct {
    lv_obj_t *screen;
    lv_obj_t *month;
    lv_obj_t *cells[CAL_CELLS];
    lv_obj_t *when[CAL_EVENTS], *title[CAL_EVENTS];
    lv_obj_t *msg, *note;
} CalendarPage;

static CalendarPage s_page;

static const char *const k_months[] = {
    "JANUARY", "FEBRUARY", "MARCH", "APRIL", "MAY", "JUNE",
    "JULY", "AUGUST", "SEPTEMBER", "OCTOBER", "NOVEMBER", "DECEMBER"
};

static int days_in_month(int year, int month)
{
    static const int days[] = { 31, 28, 31, 30, 31, 30,
                                31, 31, 30, 31, 30, 31 };
    if (month < 1 || month > 12)
        return 0;
    if (month == 2) {
        int leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
        return leap ? 29 : 28;
    }
    return days[month - 1];
}

/* 0 = Sunday, matching struct tm.  Returns -1 when the date is unusable. */
static int first_weekday(int year, int month)
{
    struct tm t;
    memset(&t, 0, sizeof(t));
    t.tm_year = year - 1900;
    t.tm_mon = month - 1;
    t.tm_mday = 1;
    t.tm_isdst = -1;
    if (mktime(&t) == (time_t)-1)
        return -1;
    return t.tm_wday;
}

static void build(lv_obj_t *scr)
{
    const EchoUiTheme *t = ui_theme();
    lv_obj_clean(scr);
    lv_obj_set_style_bg_color(scr, lv_color_hex(t->bg), 0);

    ui_label_create(scr, 6, 3, 130, "CALENDAR", t->text, UI_FONT_TITLE,
                    LV_TEXT_ALIGN_LEFT);
    s_page.month = ui_label_create(scr, 6, 24, 130, "—", t->text_muted,
                                   UI_FONT_LABEL, LV_TEXT_ALIGN_LEFT);

    static const char *const dow[] = { "S", "M", "T", "W", "T", "F", "S" };
    for (int i = 0; i < 7; i++)
        ui_label_create(scr, 6 + i * 18, 40, 18, dow[i], t->text_muted,
                        UI_FONT_LABEL, LV_TEXT_ALIGN_CENTER);

    for (int i = 0; i < CAL_CELLS; i++) {
        s_page.cells[i] = ui_label_create(
            scr, 6 + (i % 7) * 18, 53 + (i / 7) * 20, 18, "",
            t->text_secondary, UI_FONT_LABEL, LV_TEXT_ALIGN_CENTER);
    }

    ui_divider_create(scr, 6, 180, 130);
    ui_label_create(scr, 6, 186, 130, "UPCOMING", t->text_muted,
                    UI_FONT_LABEL, LV_TEXT_ALIGN_LEFT);

    for (int i = 0; i < CAL_EVENTS; i++) {
        int y = 204 + i * 36;
        s_page.when[i] = ui_label_create(scr, 6, y, 130, "", t->accent,
                                         UI_FONT_LABEL, LV_TEXT_ALIGN_LEFT);
        s_page.title[i] = ui_label_create(scr, 6, y + 14, 130, "", t->text,
                                          UI_FONT_BODY, LV_TEXT_ALIGN_LEFT);
        /* CLIP keeps each event on its own row. */
    }

    s_page.msg = ui_label_create(scr, 6, 206, 130, "", t->text_muted,
                                 UI_FONT_BODY, LV_TEXT_ALIGN_LEFT);
    lv_label_set_long_mode(s_page.msg, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_height(s_page.msg, 40);

    ui_divider_create(scr, 6, 390, 130);
    s_page.note = ui_label_create(scr, 6, 398, 130, "Local file",
                                  t->text_muted, UI_FONT_LABEL,
                                  LV_TEXT_ALIGN_LEFT);
    /* CLIP: the footer is one line. */
    lv_obj_invalidate(scr);
}

static lv_obj_t *calendar_create(void)
{
    s_page.screen = ui_screen_create();
    build(s_page.screen);
    return s_page.screen;
}

static void calendar_theme_changed(void)
{
    if (s_page.screen)
        build(s_page.screen);
}

static void calendar_update(const DashboardSnapshot *s)
{
    if (!s_page.screen || !s)
        return;
    static uint32_t last_ms;
    uint32_t now = lv_tick_get();
    if (last_ms && now - last_ms < 500)
        return;
    last_ms = now;

    const EchoUiTheme *t = ui_theme();
    const EchoCalendarInfo *c = &s->calendar;
    int year = s->date_year, month = s->date_month, day = s->date_day;
    int valid = year > 1970 && month >= 1 && month <= 12;
    int first = valid ? first_weekday(year, month) : -1;
    int ndays = valid ? days_in_month(year, month) : 0;

    if (valid && first >= 0) {
        char head[24];
        snprintf(head, sizeof(head), "%s %d", k_months[month - 1], year);
        ui_label_set(s_page.month, head);
        ui_label_set_color(s_page.month, t->text_muted);
    } else {
        ui_label_set(s_page.month, "Date unavailable");
        ui_label_set_color(s_page.month, t->error);
    }

    for (int i = 0; i < CAL_CELLS; i++) {
        int d = (first >= 0 && i >= first) ? i - first + 1 : 0;
        if (d >= 1 && d <= ndays) {
            char buf[16];
            snprintf(buf, sizeof(buf), "%d", d);
            ui_label_set(s_page.cells[i], buf);
            int today = d == day;
            ui_label_set_color(s_page.cells[i], today ? t->accent
                                                      : t->text_secondary);
        } else {
            ui_label_set(s_page.cells[i], "");
        }
    }

    for (int i = 0; i < CAL_EVENTS; i++) {
        if (i < c->count) {
            ui_label_set(s_page.when[i], c->when[i]);
            ui_label_set(s_page.title[i], c->title[i]);
        } else {
            ui_label_set(s_page.when[i], "");
            ui_label_set(s_page.title[i], "");
        }
    }

    const char *msg = "";
    uint32_t msg_color = t->text_muted;
    if (!valid) {
        msg = "System date is unavailable";
        msg_color = t->error;
    } else if (!c->present) {
        msg = "No calendar file";
        msg_color = t->warn;
    } else if (c->count == 0) {
        msg = "No upcoming events";
    }
    ui_label_set(s_page.msg, msg);
    ui_label_set_color(s_page.msg, msg_color);

    if (!c->present) {
        ui_label_set(s_page.note, "Local file not found");
        ui_label_set_color(s_page.note, t->warn);
    } else if (c->errors > 0) {
        char note[48];
        snprintf(note, sizeof(note), "Local - %d bad line%s", c->errors,
                 c->errors == 1 ? "" : "s");
        ui_label_set(s_page.note, note);
        ui_label_set_color(s_page.note, t->error);
    } else if (c->count > CAL_EVENTS) {
        char note[48];
        snprintf(note, sizeof(note), "+%d more - %s",
                 c->count - CAL_EVENTS, c->updated);
        ui_label_set(s_page.note, note);
        ui_label_set_color(s_page.note, t->text_muted);
    } else {
        char note[48];
        snprintf(note, sizeof(note), "Local - %s",
                 c->updated[0] ? c->updated : "no file");
        ui_label_set(s_page.note, note);
        ui_label_set_color(s_page.note, t->text_muted);
    }
}

static const UiPage s_calendar_page = {
    .id = "calendar",
    .create = calendar_create,
    .update = calendar_update,
    .theme_changed = calendar_theme_changed,
};

__attribute__((constructor)) static void calendar_page_register(void)
{
    ui_page_register(&s_calendar_page);
}
