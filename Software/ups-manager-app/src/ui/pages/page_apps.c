/* Apps: user-facing entry points from the Module Registry.  Modules that
 * expose a ui_page become apps; all modules are listed separately.  There is
 * no confirmed touch input yet, so rows present state and reserve the entry
 * action for a future input handler. */
#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "ui/core/ui_page.h"
#include "ui/core/ui_theme.h"
#include "ui/core/ui_tokens.h"
#include "ui/components/ui_components.h"
#include "ui/fonts/ui_fonts.h"

#define MAX_ROWS 4

typedef struct {
    lv_obj_t *card;
    lv_obj_t *strip;
    lv_obj_t *icon;
    lv_obj_t *icon_text;
    lv_obj_t *name;
    lv_obj_t *desc;
    lv_obj_t *state;
} AppRow;

typedef struct {
    lv_obj_t *name;
    lv_obj_t *state;
} ModRow;

typedef struct {
    lv_obj_t *screen;
    AppRow apps[MAX_ROWS];
    ModRow mods[MAX_ROWS];
    lv_obj_t *no_apps;
} AppsPage;

static AppsPage s_page;
static EchoUiInfo s_info;
static int s_have_info;
static void apps_update_info(const EchoUiInfo *info);

static void build(lv_obj_t *scr)
{
    const EchoUiTheme *t = ui_theme();
    lv_obj_clean(scr);
    lv_obj_set_style_bg_color(scr, lv_color_hex(t->bg), 0);

    ui_label_create(scr, 6, 3, 130, "APPS", t->text, UI_FONT_TITLE,
                    LV_TEXT_ALIGN_LEFT);
    ui_divider_create(scr, 0, 23, UI_SCREEN_W);

    ui_label_create(scr, 6, 30, 130, "AVAILABLE APPS", t->text_muted,
                    UI_FONT_LABEL, LV_TEXT_ALIGN_LEFT);
    for (int i = 0; i < MAX_ROWS; i++) {
        AppRow *r = &s_page.apps[i];
        int y = 46 + i * 40;
        r->card = ui_card_create(scr, 6, y, 130, 36);
        r->strip = lv_obj_create(r->card);
        lv_obj_remove_flag(r->strip, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_pos(r->strip, 0, 6);
        lv_obj_set_size(r->strip, 2, 24);
        lv_obj_set_style_bg_color(r->strip, lv_color_hex(t->accent), 0);
        lv_obj_set_style_bg_opa(r->strip, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(r->strip, 0, 0);
        lv_obj_set_style_radius(r->strip, 0, 0);
        lv_obj_set_style_pad_all(r->strip, 0, 0);
        lv_obj_add_flag(r->strip, LV_OBJ_FLAG_HIDDEN);

        lv_obj_t *box = lv_obj_create(r->card);
        lv_obj_remove_flag(box, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_pos(box, 7, 7);
        lv_obj_set_size(box, 22, 22);
        lv_obj_set_style_bg_color(box, lv_color_hex(t->surface_alt), 0);
        lv_obj_set_style_bg_opa(box, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(box, 0, 0);
        lv_obj_set_style_radius(box, 4, 0);
        lv_obj_set_style_pad_all(box, 0, 0);
        r->icon_text = ui_label_create(box, 0, 3, 22, "--", t->accent,
                                       UI_FONT_LABEL, LV_TEXT_ALIGN_CENTER);
        r->name = ui_label_create(r->card, 34, 4, 88, "--", t->text,
                                  UI_FONT_LABEL, LV_TEXT_ALIGN_LEFT);
        r->desc = ui_label_create(r->card, 34, 20, 58, "--", t->text_muted,
                                  UI_FONT_LABEL, LV_TEXT_ALIGN_LEFT);
        lv_label_set_long_mode(r->desc, LV_LABEL_LONG_MODE_DOTS);
        lv_obj_set_height(r->desc, 14);
        r->state = ui_label_create(r->card, 98, 20, 26, "--", t->text_muted,
                                   UI_FONT_LABEL, LV_TEXT_ALIGN_RIGHT);
        lv_obj_add_flag(r->card, LV_OBJ_FLAG_HIDDEN);
    }

    s_page.no_apps = ui_label_create(scr, 6, 90, 130, "NO APPS AVAILABLE",
                                     t->text_muted, UI_FONT_LABEL,
                                     LV_TEXT_ALIGN_CENTER);

    ui_label_create(scr, 6, 212, 130, "MODULES", t->text_muted, UI_FONT_LABEL,
                    LV_TEXT_ALIGN_LEFT);
    for (int i = 0; i < MAX_ROWS; i++) {
        ModRow *r = &s_page.mods[i];
        int y = 228 + i * 22;
        r->name = ui_label_create(scr, 6, y, 88, "--", t->text_secondary,
                                  UI_FONT_LABEL, LV_TEXT_ALIGN_LEFT);
        lv_label_set_long_mode(r->name, LV_LABEL_LONG_MODE_DOTS);
        lv_obj_set_height(r->name, 16);
        r->state = ui_label_create(scr, 96, y, 36, "--", t->text_muted,
                                   UI_FONT_LABEL, LV_TEXT_ALIGN_RIGHT);
        lv_obj_add_flag(r->name, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(r->state, LV_OBJ_FLAG_HIDDEN);
    }

    ui_label_create(scr, 6, 300, 130, "APP = UI ENTRY", t->text_muted,
                    UI_FONT_LABEL, LV_TEXT_ALIGN_LEFT);
    ui_label_create(scr, 6, 316, 130, "MODULE = SERVICE", t->text_muted,
                    UI_FONT_LABEL, LV_TEXT_ALIGN_LEFT);

    lv_obj_invalidate(scr);
}

static lv_obj_t *apps_create(void)
{
    s_page.screen = ui_screen_create();
    build(s_page.screen);
    return s_page.screen;
}

static void apps_theme_changed(void)
{
    if (!s_page.screen)
        return;
    build(s_page.screen);
    if (s_have_info)
        apps_update_info(&s_info);
}

static const char *state_name(int state, uint32_t *color,
                              const EchoUiTheme *t)
{
    switch (state) {
    case 2:
        *color = t->ok;
        return "RUN";
    case 1:
        *color = t->accent;
        return "RDY";
    case 4:
        *color = t->error;
        return "ERR";
    case 3:
        *color = t->offline;
        return "OFF";
    default:
        *color = t->text_muted;
        return "INIT";
    }
}

static void icon_text(const char *icon, char *out, size_t n)
{
    if (!icon || !icon[0]) {
        snprintf(out, n, "--");
    } else if (!strcmp(icon, "imu")) {
        snprintf(out, n, "IM");
    } else if (!strcmp(icon, "sys")) {
        snprintf(out, n, "SY");
    } else {
        out[0] = (char)toupper((unsigned char)icon[0]);
        out[1] = icon[1] ? (char)toupper((unsigned char)icon[1]) : 0;
        out[2] = 0;
    }
}

static void apps_update_info(const EchoUiInfo *info)
{
    if (!info)
        return;
    s_info = *info;
    s_have_info = 1;
    if (!s_page.screen)
        return;
    static uint32_t last_ms;
    uint32_t now = lv_tick_get();
    if (last_ms && now - last_ms < 500)
        return;
    last_ms = now;
    const EchoUiTheme *t = ui_theme();
    int app_row = 0, mod_row = 0;
    char buf[64];

    for (int i = 0; i < info->module_count && i < ECHO_UI_MAX_MODULES; i++) {
        const EchoUiModuleInfo *m = &info->modules[i];
        uint32_t color;
        const char *st = state_name(m->state, &color, t);

        if (m->ui_page[0] && app_row < MAX_ROWS) {
            AppRow *r = &s_page.apps[app_row++];
            lv_obj_remove_flag(r->card, LV_OBJ_FLAG_HIDDEN);
            char ic[4];
            icon_text(m->icon, ic, sizeof(ic));
            ui_label_set(r->icon_text, ic);
            ui_label_set(r->name, m->name);
            ui_label_set_color(r->name, t->text);
            ui_label_set(r->desc, m->description);
            ui_label_set_color(r->desc, t->text_muted);
            ui_label_set(r->state, st);
            ui_label_set_color(r->state, color);
            int active = info->page[0] && !strcmp(info->page, m->ui_page);
            if (active)
                lv_obj_remove_flag(r->strip, LV_OBJ_FLAG_HIDDEN);
            else
                lv_obj_add_flag(r->strip, LV_OBJ_FLAG_HIDDEN);
        }

        if (mod_row < MAX_ROWS) {
            ModRow *r = &s_page.mods[mod_row++];
            lv_obj_remove_flag(r->name, LV_OBJ_FLAG_HIDDEN);
            lv_obj_remove_flag(r->state, LV_OBJ_FLAG_HIDDEN);
            snprintf(buf, sizeof(buf), "%s", m->id);
            ui_label_set(r->name, buf);
            ui_label_set(r->state, st);
            ui_label_set_color(r->state, color);
        }
    }
    for (int i = app_row; i < MAX_ROWS; i++)
        lv_obj_add_flag(s_page.apps[i].card, LV_OBJ_FLAG_HIDDEN);
    for (int i = mod_row; i < MAX_ROWS; i++) {
        lv_obj_add_flag(s_page.mods[i].name, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_page.mods[i].state, LV_OBJ_FLAG_HIDDEN);
    }
    if (app_row == 0)
        lv_obj_remove_flag(s_page.no_apps, LV_OBJ_FLAG_HIDDEN);
    else
        lv_obj_add_flag(s_page.no_apps, LV_OBJ_FLAG_HIDDEN);
}

static const UiPage s_apps_page = {
    .id = "apps",
    .create = apps_create,
    .update_info = apps_update_info,
    .theme_changed = apps_theme_changed,
};

__attribute__((constructor)) static void apps_page_register(void)
{
    ui_page_register(&s_apps_page);
}
