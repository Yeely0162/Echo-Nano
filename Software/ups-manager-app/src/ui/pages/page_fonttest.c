/* Font comparison page: the same content and position across the legacy
 * 5x7-derived pixel font, LVGL's unscii, and Montserrat.  Used for real-panel
 * acceptance before the final typography choice. */
#include "ui/core/ui_page.h"
#include "ui/core/ui_theme.h"
#include "ui/components/ui_components.h"
#include "ui/fonts/ui_fonts.h"

static lv_obj_t *s_screen;

static void block(lv_obj_t *scr, int y, const char *caption,
                  const lv_font_t *font, const char *line1, const char *line2)
{
    const EchoUiTheme *t = ui_theme();
    ui_label_create(scr, 6, y, 130, caption, t->text_muted, UI_FONT_LABEL,
                    LV_TEXT_ALIGN_LEFT);
    ui_label_create(scr, 6, y + 14, 134, line1, t->text, font,
                    LV_TEXT_ALIGN_LEFT);
    if (line2)
        ui_label_create(scr, 6, y + 14 + font->line_height + 1, 134, line2,
                        t->text, font, LV_TEXT_ALIGN_LEFT);
}

static void build(lv_obj_t *scr)
{
    const EchoUiTheme *t = ui_theme();
    lv_obj_clean(scr);
    lv_obj_set_style_bg_color(scr, lv_color_hex(t->bg), 0);

    ui_label_create(scr, 6, 3, 130, "FONT TEST", t->text, UI_FONT_TITLE,
                    LV_TEXT_ALIGN_LEFT);
    ui_divider_create(scr, 0, 23, 142);

    block(scr, 30, "UNSCII 8  5x7 PIXEL", &lv_font_unscii_8,
          "0123456789 ABC a", NULL);
    block(scr, 62, "UNSCII 16 PIXEL", UI_FONT_VALUE,
          "00:00:00", "-42.6");
    ui_label_create(scr, 6, 112, 134, "CPU 100%  RAM 2048", t->text,
                    UI_FONT_VALUE, LV_TEXT_ALIGN_LEFT);
    block(scr, 136, "MONTSERRAT 12", &lv_font_montserrat_12,
          "0123456789 ABC abc", NULL);
    block(scr, 170, "MONTSERRAT 20", &lv_font_montserrat_20,
          "00:00:00 100", "-42.6");
    block(scr, 240, "MONTSERRAT 28", &lv_font_montserrat_28,
          "00:00", "-42.6");

    ui_divider_create(scr, 6, 318, 130);
    ui_label_create(scr, 6, 324, 130, "SAME CONTENT", t->text_muted,
                    UI_FONT_LABEL, LV_TEXT_ALIGN_LEFT);
    ui_label_create(scr, 6, 340, 130, "CHECK ON PANEL", t->text_muted,
                    UI_FONT_LABEL, LV_TEXT_ALIGN_LEFT);
    ui_label_create(scr, 6, 356, 130, "PIXEL = NO AA", t->text_muted,
                    UI_FONT_LABEL, LV_TEXT_ALIGN_LEFT);
    ui_label_create(scr, 6, 372, 130, "HERO = MONT 28", t->text_muted,
                    UI_FONT_LABEL, LV_TEXT_ALIGN_LEFT);

    lv_obj_invalidate(scr);
}

static lv_obj_t *font_create(void)
{
    s_screen = ui_screen_create();
    build(s_screen);
    return s_screen;
}

static void font_theme_changed(void)
{
    if (s_screen)
        build(s_screen);
}

static const UiPage s_font_page = {
    .id = "font",
    .create = font_create,
    .theme_changed = font_theme_changed,
};

__attribute__((constructor)) static void font_page_register(void)
{
    ui_page_register(&s_font_page);
}
