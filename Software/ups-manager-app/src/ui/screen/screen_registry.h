#ifndef ECHO_SCREEN_REGISTRY_H
#define ECHO_SCREEN_REGISTRY_H

#include "ui/screen/screen_model.h"

/* One table describing every declarative widget type: its serialized name,
 * category, icon, description, first-insert defaults and the Inspector
 * fields it actually renders.  Studio builds its palette and its Inspector
 * from this table instead of repeating per-type switches, so a new type is
 * added in one place.  Rendering still dispatches on ScreenWidgetType in the
 * shared LVGL renderer, which is what the device and the Studio preview run. */

enum ScreenWidgetCategory {
    SCREEN_CAT_BASE = 0,
    SCREEN_CAT_DATA,
    SCREEN_CAT_SENSOR,
    SCREEN_CAT_ADVANCED
};

#define SCREEN_FIELD_CAPTION (1u << 0)
#define SCREEN_FIELD_BINDING (1u << 1)
#define SCREEN_FIELD_COLOR   (1u << 2)
/* Source / refresh / precision / unit / thresholds / stale / offline.  Only
 * types whose renderer path actually applies those settings advertise it. */
#define SCREEN_FIELD_DATA    (1u << 3)

typedef struct {
    int type;                   /* ScreenWidgetType */
    const char *label;          /* short name shown in the palette */
    enum ScreenWidgetCategory category;
    const char *icon;           /* icon name for the palette */
    const char *description;    /* one-line Inspector hint */
    int def_w, def_h;           /* size used when inserted */
    const char *def_caption;    /* "" or "-" when unused */
    const char *def_binding;    /* "" or "-" when unused */
    unsigned fields;            /* SCREEN_FIELD_* bitmask */
} ScreenWidgetSpec;

int screen_widget_spec_count(void);
const ScreenWidgetSpec *screen_widget_spec_at(int index);
const ScreenWidgetSpec *screen_widget_spec(int type);
const ScreenWidgetSpec *screen_widget_spec_by_name(const char *name);
const char *screen_widget_category_name(enum ScreenWidgetCategory cat);

/* Fill a widget with the spec's defaults plus the given geometry and id.
 * Returns 0, or -1 when the type has no spec. */
int screen_widget_defaults(ScreenWidget *out, int type, const char *id,
                           int x, int y, int wpx, int hpx, int z);

#endif
