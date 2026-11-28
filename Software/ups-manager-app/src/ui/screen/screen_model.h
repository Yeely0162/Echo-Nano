#ifndef ECHO_SCREEN_MODEL_H
#define ECHO_SCREEN_MODEL_H

#include <stddef.h>
#include <stdint.h>

/* Declarative, versioned screen description shared by the device daemon and
 * Echo Nano Studio.  It is deliberately independent of GTK and LVGL so the
 * CLI can validate a file before it is installed.  Version 2 is the native
 * LVGL screen format; version 1 .layout files can be imported (never edited
 * in place). */
#define SCREEN_MODEL_VERSION 2
#define SCREEN_MAX_WIDGETS 24
#define SCREEN_NAME_MAX 32
#define SCREEN_ID_MAX 40
#define SCREEN_BINDING_MAX 32
#define SCREEN_CAPTION_MAX 32
#define SCREEN_UNIT_MAX 12
#define SCREEN_OFFLINE_MAX 32
#define SCREEN_PATH_MAX 512
#define SCREEN_TEXT_MAX 65536

/* A threshold that is not configured.  It is distinct from every real
 * reading, including a negative temperature or a negative angle. */
#define SCREEN_NO_THRESHOLD (-2147483647 - 1)

enum ScreenWidgetType {
    SCREEN_CLOCK = 0,
    SCREEN_SYSTEM,
    SCREEN_BATTERY,
    SCREEN_ATTITUDE,
    SCREEN_MODULE,
    SCREEN_METRIC,
    SCREEN_SEGBAR,
    SCREEN_TEXT,
    SCREEN_STATUS,
    SCREEN_SECTION,
    SCREEN_DIVIDER,
    SCREEN_SPACER,
    SCREEN_FRAME,
    SCREEN_WEATHER,
    /* Phase 3 display and sensor widgets.  Appended so every type number
     * already stored in a user's .screen file keeps its meaning. */
    SCREEN_DIGITAL_CLOCK,
    SCREEN_ANALOG_CLOCK,
    SCREEN_CENTERED_TEXT,
    SCREEN_WEATHER_CARD,
    SCREEN_FORECAST,
    SCREEN_MONTH_GRID,
    SCREEN_EVENT_LIST,
    SCREEN_TODO_PROGRESS,
    SCREEN_TODO_LIST,
    SCREEN_HORIZON,
    SCREEN_EULER,
    SCREEN_SENSOR_AXES,
    SCREEN_IMU_STATUS,
    /* Phase 4: individually editable calendar and weather components. */
    SCREEN_CAL_HEADER,
    SCREEN_CAL_NAV,
    SCREEN_CAL_WEEKDAYS,
    SCREEN_CAL_GRID,
    SCREEN_CAL_DATE_CELL,
    SCREEN_CAL_SELECTED,
    SCREEN_CAL_AGENDA,
    SCREEN_CAL_EVENT,
    SCREEN_CAL_EMPTY,
    SCREEN_WEATHER_ICON,
    SCREEN_TEMP_HERO,
    SCREEN_FEELS,
    SCREEN_WEATHER_STATUS,
    SCREEN_TYPE_COUNT
};

enum ScreenColorRole {
    SCREEN_COLOR_AUTO = 0,
    SCREEN_COLOR_TEXT,
    SCREEN_COLOR_MUTED,
    SCREEN_COLOR_ACCENT,
    SCREEN_COLOR_OK,
    SCREEN_COLOR_WARN,
    SCREEN_COLOR_ERROR,
    SCREEN_COLOR_COUNT
};

/* Data domain of a bound widget.  It selects a sensible default binding when
 * none is set; an explicit binding always names the exact snapshot field, so
 * an existing page keeps resolving exactly as before. */
enum ScreenDataSource {
    SCREEN_SOURCE_AUTO = 0,
    SCREEN_SOURCE_SYSTEM,
    SCREEN_SOURCE_IMU,
    SCREEN_SOURCE_CLOCK,
    SCREEN_SOURCE_MODULE,
    SCREEN_SOURCE_COUNT
};

typedef struct {
    char id[SCREEN_ID_MAX];
    int type;                       /* ScreenWidgetType */
    int x, y, w, h;
    int visible;
    int z;
    char binding[SCREEN_BINDING_MAX];   /* data binding, "-" when unused */
    char caption[SCREEN_CAPTION_MAX];   /* static title, "-" when unused */
    int color;                      /* ScreenColorRole */

    /* Optional data configuration (E4).  Zero/default values are the old
     * behaviour, so a screen saved before these fields existed loads with
     * the same rendering.  They are serialized as trailing tokens only when
     * at least one differs from its default. */
    int source;                     /* ScreenDataSource */
    int refresh_s;                  /* minimum seconds between updates, 0=auto */
    int precision;                  /* decimals, -1=automatic, 0..3 */
    char unit[SCREEN_UNIT_MAX];     /* empty/"auto" = the binding's own unit */
    int warn_at;                    /* >= this value colours WARN, or NONE */
    int error_at;                   /* >= this value colours ERROR, or NONE */
    int stale_s;                    /* no fresh snapshot for this long = STALE, 0=off */
    char offline[SCREEN_OFFLINE_MAX];   /* shown when the source has no data */
} ScreenWidget;

typedef struct {
    int version;
    char name[SCREEN_NAME_MAX];
    int rev;
    ScreenWidget widgets[SCREEN_MAX_WIDGETS];
    int count;
} ScreenDoc;

/* Built-in default Dashboard (also shipped as screens/dashboard.screen). */
void screen_doc_default_dashboard(ScreenDoc *doc);

/* Fill from the shipped default for a known screen name.  Returns 0 on
 * success, -1 when there is no built-in definition for that name. */
int screen_doc_builtin(const char *name, ScreenDoc *doc);

int screen_doc_parse(const char *text, ScreenDoc *doc, char *err,
                     size_t err_len);
int screen_doc_load(const char *path, ScreenDoc *doc, char *err,
                    size_t err_len);
int screen_doc_write_text(const ScreenDoc *doc, char *out, size_t out_len);
int screen_doc_save_atomic(const char *path, const ScreenDoc *doc, char *err,
                           size_t err_len);
int screen_doc_validate(const ScreenDoc *doc, char *err, size_t err_len);

/* FNV-1a hash of the file contents, used to notice a new applied screen. */
int screen_file_hash(const char *path, uint64_t *hash, char *err,
                     size_t err_len);

int screen_name_valid(const char *name);
/* Height the shared renderer needs before a widget type's rows stop fitting.
 * The editor uses it for defaults and legacy migration uses it to avoid
 * importing a card that would clip its own contents. */
int screen_type_min_height(int type);
const char *screen_type_name(int type);
int screen_type_from_name(const char *name);
const char *screen_color_name(int color);
int screen_color_from_name(const char *name);
const char *screen_source_name(int source);
int screen_source_from_name(const char *name);
/* Default binding for a source domain, or "" for SCREEN_SOURCE_AUTO. */
const char *screen_source_binding(int source);

/* Imports a legacy v1 .layout file into a v2 screen.  Known widgets keep
 * their rectangle and receive the closest v2 type.  Unknown widgets are
 * skipped and listed in warnings instead of being silently dropped. */
int screen_import_legacy(const char *layout_path, ScreenDoc *doc,
                         char *warnings, size_t warnings_len,
                         char *err, size_t err_len);

#endif
