#ifndef ECHO_STUDIO_PREVIEW_H
#define ECHO_STUDIO_PREVIEW_H

#include <stdint.h>

#include "dashboard_data.h"
#include "ui/screen/screen_model.h"

/* Shared LVGL preview core.  Renders the same device pages/templates as the
 * daemon into a 142x428 RGBA buffer; the GTK layer only scales and draws it. */
typedef struct StudioPreview StudioPreview;

StudioPreview *studio_preview_create(const char *template_dir);
void studio_preview_destroy(StudioPreview *p);

int  studio_preview_show_template(StudioPreview *p, const char *name);
int  studio_preview_show_page(StudioPreview *p, const char *page);
/* Render a Screen v2 document with the same renderer the daemon uses. */
int  studio_preview_show_screen(StudioPreview *p, const ScreenDoc *doc);
void studio_preview_set_theme(StudioPreview *p, int dark);
void studio_preview_set_rotation(StudioPreview *p, int rotation);
int  studio_preview_rotation(const StudioPreview *p);
int  studio_preview_is_page_mode(const StudioPreview *p);

/* Test aid: read and replace the snapshot the preview renders.  Used by the
 * host dump tool to exercise offline/error states with the same renderer;
 * the Studio itself always feeds live provider data. */
void studio_preview_get_snapshot(const StudioPreview *p, DashboardSnapshot *out);
void studio_preview_set_snapshot(StudioPreview *p,
                                 const DashboardSnapshot *snapshot);

/* Runs the LVGL timers and converts the framebuffer when it changed.
 * Returns non-zero when new pixels are available. */
int  studio_preview_tick(StudioPreview *p);
const uint8_t *studio_preview_pixels(const StudioPreview *p);

#endif
