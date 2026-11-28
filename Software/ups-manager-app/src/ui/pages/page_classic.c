/* Rollback page: the pre-2.0 LVGL card dashboard driven by .layout files.
 * Kept out of the navigation and Apps list; reachable via
 * `echodashctl page classic` while the new pages are being validated. */
#include "ui/core/ui_page.h"
#include "ui/core/ui_theme.h"
#include "ui/components/ui_components.h"

#include "lvgl_ui.h"
#include "paths.h"

#include <stdlib.h>

static lv_obj_t *classic_create(void)
{
    lv_obj_t *scr = ui_screen_create();
    lv_screen_load(scr);
    const char *dir = getenv("ECHO_TPL_DIR_OVERRIDE");
    lvgl_ui_set_template_dir(dir && dir[0] ? dir : ECHO_TPL_DIR);
    lvgl_ui_init();
    return scr;
}

static void classic_update(const DashboardSnapshot *snapshot)
{
    lvgl_ui_update(snapshot);
}

static void classic_theme_changed(void)
{
    lvgl_ui_set_theme(ui_theme_is_dark());
}

static const UiPage s_classic_page = {
    .id = "classic",
    .create = classic_create,
    .update = classic_update,
    .theme_changed = classic_theme_changed,
};

__attribute__((constructor)) static void classic_page_register(void)
{
    ui_page_register(&s_classic_page);
}
