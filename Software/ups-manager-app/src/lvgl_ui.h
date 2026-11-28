#ifndef ECHO_LVGL_UI_H
#define ECHO_LVGL_UI_H

#include "lvgl.h"
#include "dashboard_data.h"

/* LVGL dashboard.  The UI owns only LVGL objects; all data arrives in a
 * snapshot produced by dashboard_data.c on its own thread. */
void lvgl_ui_init(void);
lv_obj_t *lvgl_ui_screen(void);
void lvgl_ui_set_template_dir(const char *dir);
void lvgl_ui_reload(const char *template_name);
void lvgl_ui_set_theme(int dark);
void lvgl_ui_select_card(int index);

/* Name of the first module card in the active template, or "" when the
 * template does not use one.  Used to tell the sampler which file to read. */
const char *lvgl_ui_module_name(void);
void lvgl_ui_update(const DashboardSnapshot *snapshot);

#endif
