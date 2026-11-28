#ifndef ECHO_SCREEN_RENDER_H
#define ECHO_SCREEN_RENDER_H

#include "lvgl.h"
#include "dashboard_data.h"
#include "ui/screen/screen_model.h"

/* Renders a declarative ScreenDoc with the same component primitives as the
 * hand-written pages.  Used by the daemon's Dashboard page and by Studio's
 * canvas, so both sides draw identical LVGL pixels from the same document. */
typedef struct ScreenRender ScreenRender;

ScreenRender *screen_render_create(const ScreenDoc *doc);
/* Build into an existing screen so its pointer stays stable across theme or
 * layout rebuilds (the page runtime caches that pointer). */
ScreenRender *screen_render_create_on(lv_obj_t *screen, const ScreenDoc *doc);
/* Rebuild the object tree in place; the screen pointer does not change. */
int screen_render_rebuild(ScreenRender *r, const ScreenDoc *doc);
void screen_render_destroy(ScreenRender *r);
lv_obj_t *screen_render_screen(const ScreenRender *r);
void screen_render_update(ScreenRender *r, const DashboardSnapshot *snapshot);

#endif
