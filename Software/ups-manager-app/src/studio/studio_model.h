#ifndef ECHO_STUDIO_MODEL_H
#define ECHO_STUDIO_MODEL_H

#include <stddef.h>

#include "ui/screen/screen_model.h"

#define STUDIO_W 142
#define STUDIO_H 428
#define STUDIO_MAX_WIDGETS SCREEN_MAX_WIDGETS
#define STUDIO_MAX_UNDO 32
#define STUDIO_NAME_MAX SCREEN_NAME_MAX
#define STUDIO_DIR_MAX 512

/* Studio edits the same Screen v2 document the daemon renders.  All page
 * operations act on *.screen files; legacy *.layout templates are only read
 * through studio_model_import_legacy and are never modified. */
typedef struct {
    char dir[STUDIO_DIR_MAX];
    ScreenDoc doc;
    ScreenDoc saved;
    int dirty;
    ScreenDoc undo[STUDIO_MAX_UNDO];
    int undo_top;
    ScreenDoc redo[STUDIO_MAX_UNDO];
    int redo_top;
} StudioDoc;

int  studio_model_init(StudioDoc *doc, const char *dir);
void studio_model_cleanup(StudioDoc *doc);

int  studio_model_valid_name(const char *name);
int  studio_model_list(const StudioDoc *doc, char names[][STUDIO_NAME_MAX],
                       int max);
int  studio_model_load(StudioDoc *doc, const char *name);
int  studio_model_save(StudioDoc *doc);

int  studio_model_create(StudioDoc *doc, const char *name);
int  studio_model_duplicate_page(StudioDoc *doc, const char *src,
                                 const char *dst);
int  studio_model_rename_page(StudioDoc *doc, const char *old_name,
                              const char *new_name);
int  studio_model_delete_page(StudioDoc *doc, const char *name);

int  studio_model_import_legacy(StudioDoc *doc, const char *name,
                                const char *layout_path, char *warnings,
                                size_t warnings_len);

void studio_model_snapshot(StudioDoc *doc);
int  studio_model_can_undo(const StudioDoc *doc);
int  studio_model_can_redo(const StudioDoc *doc);
int  studio_model_undo(StudioDoc *doc);
int  studio_model_redo(StudioDoc *doc);

int  studio_model_add_widget(StudioDoc *doc, int type, int x, int y,
                             int w, int h);
int  studio_model_remove_widget(StudioDoc *doc, int index);
int  studio_model_duplicate_widget(StudioDoc *doc, int index);
/* Append a copy of src with a fresh id, offset by dx/dy and clamped to the
 * panel.  Used by duplicate and by the Studio clipboard; no UI handles are
 * copied because ScreenWidget is plain data. */
int  studio_model_add_widget_copy(StudioDoc *doc, const ScreenWidget *src,
                                  int dx, int dy);
int  studio_model_set_rect(StudioDoc *doc, int index, int x, int y, int w,
                           int h);
int  studio_model_raise(StudioDoc *doc, int index);
int  studio_model_lower(StudioDoc *doc, int index);
int  studio_model_widget_index(const StudioDoc *doc, const char *id);

#endif
