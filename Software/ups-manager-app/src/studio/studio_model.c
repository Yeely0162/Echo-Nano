#define _GNU_SOURCE
#include "studio/studio_model.h"

#include "ui/screen/screen_registry.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static int copy_file(const char *src, const char *dst)
{
    FILE *in = fopen(src, "rb");
    if (!in)
        return -1;
    FILE *out = fopen(dst, "wb");
    if (!out) {
        fclose(in);
        return -1;
    }
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), in)) > 0) {
        if (fwrite(buf, 1, n, out) != n) {
            fclose(in);
            fclose(out);
            unlink(dst);
            return -1;
        }
    }
    int ok = !ferror(in);
    fclose(in);
    if (fclose(out) != 0)
        ok = 0;
    if (!ok)
        unlink(dst);
    return ok ? 0 : -1;
}

static int page_path(const StudioDoc *doc, const char *name, char *out,
                     size_t out_len)
{
    int n = snprintf(out, out_len, "%s/%s.screen", doc->dir, name);
    return n > 0 && (size_t)n < out_len ? 0 : -1;
}

int studio_model_valid_name(const char *name)
{
    return name && screen_name_valid(name);
}

int studio_model_init(StudioDoc *doc, const char *dir)
{
    if (!doc || !dir || !dir[0])
        return -1;
    memset(doc, 0, sizeof(*doc));
    snprintf(doc->dir, sizeof(doc->dir), "%s", dir);
    mkdir(doc->dir, 0775);
    return 0;
}

void studio_model_cleanup(StudioDoc *doc)
{
    if (doc)
        memset(doc, 0, sizeof(*doc));
}

int studio_model_list(const StudioDoc *doc, char names[][STUDIO_NAME_MAX],
                      int max)
{
    if (!doc || !names || max <= 0)
        return 0;
    DIR *d = opendir(doc->dir);
    if (!d)
        return 0;
    int count = 0;
    struct dirent *e;
    while ((e = readdir(d)) && count < max) {
        size_t n = strlen(e->d_name);
        if (n <= 7 || strcmp(e->d_name + n - 7, ".screen") != 0)
            continue;
        char name[STUDIO_NAME_MAX];
        snprintf(name, sizeof(name), "%.*s", (int)(n - 7), e->d_name);
        if (!studio_model_valid_name(name))
            continue;
        snprintf(names[count], STUDIO_NAME_MAX, "%s", name);
        count++;
    }
    closedir(d);
    for (int i = 0; i < count; i++) {
        for (int j = i + 1; j < count; j++) {
            if (strcmp(names[i], names[j]) > 0) {
                char tmp[STUDIO_NAME_MAX];
                memcpy(tmp, names[i], sizeof(tmp));
                memcpy(names[i], names[j], sizeof(tmp));
                memcpy(names[j], tmp, sizeof(tmp));
            }
        }
    }
    return count;
}

static int doc_equal(const ScreenDoc *a, const ScreenDoc *b)
{
    if (a->count != b->count || a->version != b->version ||
        strcmp(a->name, b->name))
        return 0;
    for (int i = 0; i < a->count; i++) {
        const ScreenWidget *x = &a->widgets[i];
        const ScreenWidget *y = &b->widgets[i];
        if (strcmp(x->id, y->id) || x->type != y->type || x->x != y->x ||
            x->y != y->y || x->w != y->w || x->h != y->h ||
            x->visible != y->visible || x->z != y->z ||
            strcmp(x->binding, y->binding) ||
            strcmp(x->caption, y->caption) || x->color != y->color)
            return 0;
    }
    return 1;
}

static void refresh_dirty(StudioDoc *doc)
{
    doc->dirty = !doc_equal(&doc->doc, &doc->saved);
}

int studio_model_load(StudioDoc *doc, const char *name)
{
    if (!doc || !studio_model_valid_name(name))
        return -1;
    char path[STUDIO_DIR_MAX + 96];
    char err[192] = "";
    if (page_path(doc, name, path, sizeof(path)) < 0 ||
        screen_doc_load(path, &doc->doc, err, sizeof(err)) < 0)
        return -1;
    doc->saved = doc->doc;
    doc->dirty = 0;
    doc->undo_top = 0;
    doc->redo_top = 0;
    return 0;
}

int studio_model_save(StudioDoc *doc)
{
    if (!doc || !studio_model_valid_name(doc->doc.name))
        return -1;
    char path[STUDIO_DIR_MAX + 96];
    char err[192] = "";
    if (page_path(doc, doc->doc.name, path, sizeof(path)) < 0)
        return -1;
    if (screen_doc_validate(&doc->doc, err, sizeof(err)) < 0)
        return -1;
    if (access(path, F_OK) == 0) {
        char backup[STUDIO_DIR_MAX + 128];
        snprintf(backup, sizeof(backup), "%s.pre-studio", path);
        if (copy_file(path, backup) != 0)
            return -1;
    }
    if (screen_doc_save_atomic(path, &doc->doc, err, sizeof(err)) < 0)
        return -1;
    doc->saved = doc->doc;
    doc->dirty = 0;
    return 0;
}

int studio_model_create(StudioDoc *doc, const char *name)
{
    if (!doc || !studio_model_valid_name(name))
        return -1;
    char path[STUDIO_DIR_MAX + 96];
    if (page_path(doc, name, path, sizeof(path)) < 0 ||
        access(path, F_OK) == 0)
        return -1;
    ScreenDoc next;
    screen_doc_default_dashboard(&next);
    snprintf(next.name, sizeof(next.name), "%s", name);
    next.rev = 1;
    char err[192] = "";
    if (screen_doc_save_atomic(path, &next, err, sizeof(err)) < 0)
        return -1;
    return studio_model_load(doc, name);
}

int studio_model_duplicate_page(StudioDoc *doc, const char *src,
                                const char *dst)
{
    if (!doc || !studio_model_valid_name(src) ||
        !studio_model_valid_name(dst) || !strcmp(src, dst))
        return -1;
    char sp[STUDIO_DIR_MAX + 96], dp[STUDIO_DIR_MAX + 96];
    char err[192] = "";
    if (page_path(doc, src, sp, sizeof(sp)) < 0 ||
        page_path(doc, dst, dp, sizeof(dp)) < 0 ||
        access(dp, F_OK) == 0)
        return -1;
    ScreenDoc copy;
    if (screen_doc_load(sp, &copy, err, sizeof(err)) < 0)
        return -1;
    snprintf(copy.name, sizeof(copy.name), "%s", dst);
    copy.rev = 1;
    return screen_doc_save_atomic(dp, &copy, err, sizeof(err));
}

int studio_model_rename_page(StudioDoc *doc, const char *old_name,
                             const char *new_name)
{
    if (!doc || !studio_model_valid_name(old_name) ||
        !studio_model_valid_name(new_name) || !strcmp(old_name, new_name))
        return -1;
    char op[STUDIO_DIR_MAX + 96], np[STUDIO_DIR_MAX + 96];
    char err[192] = "";
    if (page_path(doc, old_name, op, sizeof(op)) < 0 ||
        page_path(doc, new_name, np, sizeof(np)) < 0 ||
        access(np, F_OK) == 0)
        return -1;
    ScreenDoc copy;
    if (screen_doc_load(op, &copy, err, sizeof(err)) < 0)
        return -1;
    snprintf(copy.name, sizeof(copy.name), "%s", new_name);
    if (screen_doc_save_atomic(np, &copy, err, sizeof(err)) < 0)
        return -1;
    if (unlink(op) != 0) {
        unlink(np);
        return -1;
    }
    if (!strcmp(doc->doc.name, old_name)) {
        snprintf(doc->doc.name, sizeof(doc->doc.name), "%s", new_name);
        snprintf(doc->saved.name, sizeof(doc->saved.name), "%s", new_name);
        refresh_dirty(doc);
    }
    return 0;
}

int studio_model_delete_page(StudioDoc *doc, const char *name)
{
    if (!doc || !studio_model_valid_name(name))
        return -1;
    char path[STUDIO_DIR_MAX + 96], gone[STUDIO_DIR_MAX + 160];
    if (page_path(doc, name, path, sizeof(path)) < 0)
        return -1;
    snprintf(gone, sizeof(gone), "%s.deleted-%ld", path, (long)time(NULL));
    if (rename(path, gone) != 0)
        return -1;
    if (!strcmp(doc->doc.name, name)) {
        memset(&doc->doc, 0, sizeof(doc->doc));
        memset(&doc->saved, 0, sizeof(doc->saved));
        doc->dirty = 0;
        doc->undo_top = doc->redo_top = 0;
    }
    return 0;
}

int studio_model_import_legacy(StudioDoc *doc, const char *name,
                               const char *layout_path, char *warnings,
                               size_t warnings_len)
{
    if (!doc || !studio_model_valid_name(name) || !layout_path)
        return -1;
    char path[STUDIO_DIR_MAX + 96], err[192] = "";
    if (page_path(doc, name, path, sizeof(path)) < 0 ||
        access(path, F_OK) == 0)
        return -1;
    ScreenDoc imported;
    if (screen_import_legacy(layout_path, &imported, warnings, warnings_len,
                             err, sizeof(err)) < 0)
        return -1;
    snprintf(imported.name, sizeof(imported.name), "%s", name);
    if (screen_doc_save_atomic(path, &imported, err, sizeof(err)) < 0)
        return -1;
    return studio_model_load(doc, name);
}

/* Undo stores the document as it was before a mutation. */
void studio_model_snapshot(StudioDoc *doc)
{
    if (!doc || !doc->doc.name[0])
        return;
    if (doc->undo_top >= STUDIO_MAX_UNDO) {
        memmove(&doc->undo[0], &doc->undo[1],
                sizeof(doc->undo[0]) * (STUDIO_MAX_UNDO - 1));
        doc->undo_top = STUDIO_MAX_UNDO - 1;
    }
    doc->undo[doc->undo_top++] = doc->doc;
    doc->redo_top = 0;
}

int studio_model_can_undo(const StudioDoc *doc)
{
    return doc && doc->undo_top > 0;
}

int studio_model_can_redo(const StudioDoc *doc)
{
    return doc && doc->redo_top > 0;
}

int studio_model_undo(StudioDoc *doc)
{
    if (!studio_model_can_undo(doc))
        return -1;
    if (doc->redo_top < STUDIO_MAX_UNDO)
        doc->redo[doc->redo_top++] = doc->doc;
    doc->doc = doc->undo[--doc->undo_top];
    refresh_dirty(doc);
    return 0;
}

int studio_model_redo(StudioDoc *doc)
{
    if (!studio_model_can_redo(doc))
        return -1;
    if (doc->undo_top < STUDIO_MAX_UNDO)
        doc->undo[doc->undo_top++] = doc->doc;
    doc->doc = doc->redo[--doc->redo_top];
    refresh_dirty(doc);
    return 0;
}

int studio_model_widget_index(const StudioDoc *doc, const char *id)
{
    if (!doc || !id)
        return -1;
    for (int i = 0; i < doc->doc.count; i++)
        if (!strcmp(doc->doc.widgets[i].id, id))
            return i;
    return -1;
}

static void default_widget(ScreenWidget *w, int type)
{
    /* The widget registry is the only place that knows a type's default
     * caption, binding and size, so a new type is described once and both
     * Studio and the renderer agree on it. */
    if (screen_widget_defaults(w, type, "", 0, 0, 0, 0, 0) != 0) {
        memset(w, 0, sizeof(*w));
        w->type = type;
        w->visible = 1;
        w->color = SCREEN_COLOR_AUTO;
        w->precision = -1;
        w->warn_at = SCREEN_NO_THRESHOLD;
        w->error_at = SCREEN_NO_THRESHOLD;
    }
}

static int next_id(const ScreenDoc *d, char *out, size_t n)
{
    for (int k = 1; k < 1000; k++) {
        snprintf(out, n, "w%d", k);
        int used = 0;
        for (int i = 0; i < d->count; i++)
            if (!strcmp(d->widgets[i].id, out))
                used = 1;
        if (!used)
            return 0;
    }
    return -1;
}

int studio_model_add_widget(StudioDoc *doc, int type, int x, int y, int w,
                            int h)
{
    if (!doc || doc->doc.count >= STUDIO_MAX_WIDGETS || type < 0 ||
        type >= SCREEN_TYPE_COUNT)
        return -1;
    ScreenWidget nw;
    default_widget(&nw, type);
    if (next_id(&doc->doc, nw.id, sizeof(nw.id)) < 0)
        return -1;
    if (w < 8) w = 8;
    if (h < 8) h = 8;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x + w > STUDIO_W) w = STUDIO_W - x;
    if (y + h > STUDIO_H) h = STUDIO_H - y;
    nw.x = x;
    nw.y = y;
    nw.w = w;
    nw.h = h;
    nw.z = doc->doc.count;
    doc->doc.widgets[doc->doc.count++] = nw;
    doc->dirty = 1;
    return doc->doc.count - 1;
}

int studio_model_remove_widget(StudioDoc *doc, int index)
{
    if (!doc || index < 0 || index >= doc->doc.count)
        return -1;
    memmove(&doc->doc.widgets[index], &doc->doc.widgets[index + 1],
            sizeof(doc->doc.widgets[0]) * (size_t)(doc->doc.count - index - 1));
    doc->doc.count--;
    doc->dirty = 1;
    return 0;
}

int studio_model_add_widget_copy(StudioDoc *doc, const ScreenWidget *src,
                                 int dx, int dy)
{
    if (!doc || !src || doc->doc.count >= STUDIO_MAX_WIDGETS)
        return -1;
    ScreenWidget copy = *src;
    if (next_id(&doc->doc, copy.id, sizeof(copy.id)) < 0)
        return -1;
    copy.x += dx;
    copy.y += dy;
    if (copy.x + copy.w > STUDIO_W) copy.x = STUDIO_W - copy.w;
    if (copy.y + copy.h > STUDIO_H) copy.y = STUDIO_H - copy.h;
    if (copy.x < 0) copy.x = 0;
    if (copy.y < 0) copy.y = 0;
    copy.z = doc->doc.count;
    doc->doc.widgets[doc->doc.count++] = copy;
    doc->dirty = 1;
    return doc->doc.count - 1;
}

int studio_model_duplicate_widget(StudioDoc *doc, int index)
{
    if (!doc || index < 0 || index >= doc->doc.count)
        return -1;
    return studio_model_add_widget_copy(doc, &doc->doc.widgets[index], 4, 4);
}

int studio_model_set_rect(StudioDoc *doc, int index, int x, int y, int w,
                          int h)
{
    if (!doc || index < 0 || index >= doc->doc.count)
        return -1;
    if (w < 8) w = 8;
    if (h < 8) h = 8;
    /* Off-panel rectangles are valid: the physical panel clips whatever is
     * outside it, so the editor keeps the user's real position instead of
     * silently pushing the widget back inside.  Only absurd values are
     * bounded to keep the document and renderer sane. */
    if (x < -8192) x = -8192;
    if (y < -8192) y = -8192;
    if (x > 8192) x = 8192;
    if (y > 8192) y = 8192;
    if (w > 16384) w = 16384;
    if (h > 16384) h = 16384;
    ScreenWidget *sw = &doc->doc.widgets[index];
    if (sw->x == x && sw->y == y && sw->w == w && sw->h == h)
        return 0;
    sw->x = x;
    sw->y = y;
    sw->w = w;
    sw->h = h;
    doc->dirty = 1;
    return 1;
}

int studio_model_raise(StudioDoc *doc, int index)
{
    if (!doc || index < 0 || index >= doc->doc.count)
        return -1;
    int z = doc->doc.widgets[index].z;
    for (int i = 0; i < doc->doc.count; i++)
        if (i != index && doc->doc.widgets[i].z > z)
            doc->doc.widgets[i].z--;
    doc->doc.widgets[index].z = doc->doc.count - 1;
    doc->dirty = 1;
    return 0;
}

int studio_model_lower(StudioDoc *doc, int index)
{
    if (!doc || index < 0 || index >= doc->doc.count)
        return -1;
    int z = doc->doc.widgets[index].z;
    for (int i = 0; i < doc->doc.count; i++)
        if (i != index && doc->doc.widgets[i].z < z)
            doc->doc.widgets[i].z++;
    doc->doc.widgets[index].z = 0;
    doc->dirty = 1;
    return 0;
}
