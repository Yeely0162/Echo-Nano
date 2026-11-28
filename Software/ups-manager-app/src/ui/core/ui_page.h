#ifndef ECHO_UI_PAGE_H
#define ECHO_UI_PAGE_H

#include "lvgl.h"
#include "dashboard_data.h"
#include "ui/core/ui_info.h"

/* A page owns exactly one LVGL screen.  create() runs on the UI thread and
 * returns the screen; update() only changes existing objects.  A page never
 * reads hardware or the SPI bus. */
typedef struct UiPage {
    const char *id;
    lv_obj_t *(*create)(void);
    void (*update)(const DashboardSnapshot *snapshot);
    void (*update_info)(const EchoUiInfo *info);
    void (*theme_changed)(void);
    void (*destroy)(void);
} UiPage;

void ui_page_register(const UiPage *page);

#endif
