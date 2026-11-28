#ifndef ECHO_STUDIO_WIDGETS_H
#define ECHO_STUDIO_WIDGETS_H

#include <stddef.h>

#include "ui/screen/screen_model.h"

/* User-defined "My Widgets": a widget instance saved under
 * ~/.config/echo-nano/studio/widgets/<name>.widget and re-inserted later
 * with a fresh id.  Each save bumps the stored version; a name that clashes
 * with a built-in registry type is refused, so user widgets can never
 * shadow a built-in type. */
typedef struct {
    char name[SCREEN_NAME_MAX];
    int version;
    ScreenWidget widget;   /* id field is not stored; the insert assigns one */
} StudioWidget;

/* Default store, from XDG_CONFIG_HOME or ~/.config. */
int studio_widgets_dir(char *out, size_t out_len);

/* Lists stored widgets, newest name order is filesystem order.  versions
 * may be NULL.  Returns the count, or -1 when the directory is unreadable. */
int studio_widgets_list(const char *dir, char names[][SCREEN_NAME_MAX],
                        int *versions, int max);

int studio_widgets_load(const char *dir, const char *name,
                        StudioWidget *out, char *err, size_t err_len);

/* Saves src as name.  Overwriting an existing widget increments its version;
 * the first save is version 1.  Built-in type names are rejected. */
int studio_widgets_save(const char *dir, const char *name,
                        const ScreenWidget *src, int *version_out,
                        char *err, size_t err_len);

/* 1 when name is a built-in registry type (case-sensitive serialized name). */
int studio_widgets_name_reserved(const char *name);

#endif
