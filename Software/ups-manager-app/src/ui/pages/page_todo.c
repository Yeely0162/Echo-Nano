/* Todo page: a local checklist, not a synced task service.
 *
 * /var/lib/echo-nano/todo.conf is the only source:
 *   [ ] open item
 *   [x] finished item
 * Missing, empty, stale and malformed files each have their own state.
 */
#include <stdio.h>
#include <string.h>

#include "ui/components/ui_components.h"
#include "ui/core/ui_page.h"
#include "ui/core/ui_theme.h"
#include "ui/core/ui_tokens.h"
#include "ui/fonts/ui_fonts.h"

#define TODO_ROWS 5

typedef struct {
    lv_obj_t *screen;
    lv_obj_t *summary;
    lv_obj_t *mark[TODO_ROWS], *text[TODO_ROWS];
    lv_obj_t *msg, *note;
} TodoPage;

static TodoPage s_page;

static void build(lv_obj_t *scr)
{
    const EchoUiTheme *t = ui_theme();
    lv_obj_clean(scr);
    lv_obj_set_style_bg_color(scr, lv_color_hex(t->bg), 0);

    ui_label_create(scr, 6, 3, 130, "TODO", t->text, UI_FONT_TITLE,
                    LV_TEXT_ALIGN_LEFT);
    s_page.summary = ui_label_create(scr, 6, 25, 130, "—", t->text_muted,
                                     UI_FONT_LABEL, LV_TEXT_ALIGN_LEFT);

    for (int i = 0; i < TODO_ROWS; i++) {
        int y = 48 + i * 32;
        s_page.mark[i] = ui_label_create(scr, 6, y, 20, "[ ]", t->text_muted,
                                         UI_FONT_LABEL, LV_TEXT_ALIGN_LEFT);
        s_page.text[i] = ui_label_create(scr, 22, y, 114, "", t->text,
                                         UI_FONT_LABEL, LV_TEXT_ALIGN_LEFT);
        /* CLIP: one row per item, never wrap into the next row. */
    }

    s_page.msg = ui_label_create(scr, 6, 52, 130, "", t->text_muted,
                                 UI_FONT_BODY, LV_TEXT_ALIGN_LEFT);
    lv_label_set_long_mode(s_page.msg, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_height(s_page.msg, 40);

    ui_divider_create(scr, 6, 214, 130);
    s_page.note = ui_label_create(scr, 6, 222, 130, "Local file",
                                  t->text_muted, UI_FONT_LABEL,
                                  LV_TEXT_ALIGN_LEFT);
    lv_label_set_long_mode(s_page.note, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_height(s_page.note, 90);

    ui_divider_create(scr, 6, 390, 130);
    ui_label_create(scr, 6, 398, 130, "Local file - no sync",
                    t->text_muted, UI_FONT_LABEL, LV_TEXT_ALIGN_LEFT);
    lv_obj_invalidate(scr);
}

static lv_obj_t *todo_create(void)
{
    s_page.screen = ui_screen_create();
    build(s_page.screen);
    return s_page.screen;
}

static void todo_theme_changed(void)
{
    if (s_page.screen)
        build(s_page.screen);
}

static void todo_update(const DashboardSnapshot *s)
{
    if (!s_page.screen || !s)
        return;
    static uint32_t last_ms;
    uint32_t now = lv_tick_get();
    if (last_ms && now - last_ms < 500)
        return;
    last_ms = now;

    const EchoUiTheme *t = ui_theme();
    const EchoTodoInfo *td = &s->todo;
    int visible = td->present && td->count > 0;

    for (int i = 0; i < TODO_ROWS; i++) {
        if (visible && i < td->count && i < ECHO_TODO_MAX) {
            ui_label_set(s_page.mark[i], td->done[i] ? "[x]" : "[ ]");
            ui_label_set_color(s_page.mark[i],
                               td->done[i] ? t->text_muted : t->accent);
            ui_label_set(s_page.text[i], td->text[i]);
            ui_label_set_color(s_page.text[i],
                               td->done[i] ? t->text_muted : t->text);
        } else {
            ui_label_set(s_page.mark[i], "");
            ui_label_set(s_page.text[i], "");
        }
    }

    const char *msg = "";
    uint32_t msg_color = t->text_muted;
    if (!td->present) {
        msg = "No todo file";
        msg_color = t->warn;
    } else if (td->count == 0) {
        msg = "No items";
    }
    ui_label_set(s_page.msg, msg);
    ui_label_set_color(s_page.msg, msg_color);

    if (!td->present) {
        ui_label_set(s_page.summary, "NO LOCAL FILE");
        ui_label_set_color(s_page.summary, t->error);
    } else if (td->open == 0 && td->count > 0) {
        ui_label_set(s_page.summary, "ALL CLEAR");
        ui_label_set_color(s_page.summary, t->ok);
    } else {
        char buf[32];
        snprintf(buf, sizeof(buf), "%d OPEN - LOCAL", td->open);
        ui_label_set(s_page.summary, buf);
        ui_label_set_color(s_page.summary, td->stale ? t->warn : t->text_muted);
    }

    if (!td->present) {
        ui_label_set(s_page.note,
                     "Create /var/lib/echo-nano/todo.conf with [ ] items");
        ui_label_set_color(s_page.note, t->warn);
    } else if (td->stale) {
        char note[96];
        snprintf(note, sizeof(note),
                 "Stale - last edit %s - local file only",
                 td->updated[0] ? td->updated : "unknown");
        ui_label_set(s_page.note, note);
        ui_label_set_color(s_page.note, t->warn);
    } else if (td->errors > 0) {
        char note[96];
        snprintf(note, sizeof(note), "%d bad line%s - local file only",
                 td->errors, td->errors == 1 ? "" : "s");
        ui_label_set(s_page.note, note);
        ui_label_set_color(s_page.note, t->error);
    } else if (td->count > TODO_ROWS) {
        char note[96];
        snprintf(note, sizeof(note), "+%d more - edited %s",
                 td->count - TODO_ROWS, td->updated);
        ui_label_set(s_page.note, note);
        ui_label_set_color(s_page.note, t->text_muted);
    } else {
        char note[96];
        snprintf(note, sizeof(note), "Local - edited %s",
                 td->updated[0] ? td->updated : "unknown");
        ui_label_set(s_page.note, note);
        ui_label_set_color(s_page.note, t->text_muted);
    }
}

static const UiPage s_todo_page = {
    .id = "todo",
    .create = todo_create,
    .update = todo_update,
    .theme_changed = todo_theme_changed,
};

__attribute__((constructor)) static void todo_page_register(void)
{
    ui_page_register(&s_todo_page);
}
