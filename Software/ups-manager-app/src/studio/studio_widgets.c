#define _GNU_SOURCE
#include "studio/studio_widgets.h"

#include <dirent.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define WIDGET_HEADER "# echo-widget 1"

static void set_err(char *err, size_t err_len, const char *fmt, ...)
{
    if (!err || err_len == 0)
        return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(err, err_len, fmt, ap);
    va_end(ap);
}

static int mkdir_p(const char *path)
{
    char tmp[512];
    snprintf(tmp, sizeof(tmp), "%s", path);
    for (char *p = tmp + 1; *p; p++) {
        if (*p != '/')
            continue;
        *p = '\0';
        if (mkdir(tmp, 0755) != 0 && errno != EEXIST)
            return -1;
        *p = '/';
    }
    if (mkdir(tmp, 0755) != 0 && errno != EEXIST)
        return -1;
    return 0;
}

int studio_widgets_dir(char *out, size_t out_len)
{
    const char *xdg = getenv("XDG_CONFIG_HOME");
    const char *home = getenv("HOME");
    if (xdg && xdg[0]) {
        if (snprintf(out, out_len, "%s/echo-nano/studio/widgets", xdg) >=
            (int)out_len)
            return -1;
        return 0;
    }
    if (!home || !home[0])
        return -1;
    if (snprintf(out, out_len, "%s/.config/echo-nano/studio/widgets", home) >=
        (int)out_len)
        return -1;
    return 0;
}

int studio_widgets_name_reserved(const char *name)
{
    return name && screen_type_from_name(name) >= 0;
}

static int path_for(const char *dir, const char *name, char *out, size_t n)
{
    if (!dir || !name || !screen_name_valid(name) ||
        studio_widgets_name_reserved(name))
        return -1;
    if (snprintf(out, n, "%s/%s.widget", dir, name) >= (int)n)
        return -1;
    return 0;
}

static int parse_file(const char *path, StudioWidget *out, char *err,
                      size_t err_len)
{
    FILE *f = fopen(path, "r");
    if (!f) {
        set_err(err, err_len, "cannot open %s: %s", path, strerror(errno));
        return -1;
    }
    char line[256];
    int seen_header = 0, have_name = 0, have_type = 0;
    memset(out, 0, sizeof(*out));
    out->widget.visible = 1;
    out->widget.color = SCREEN_COLOR_AUTO;
    while (fgets(line, sizeof(line), f)) {
        char *nl = strchr(line, '\n');
        if (nl)
            *nl = '\0';
        if (!seen_header) {
            seen_header = 1;
            if (strcmp(line, WIDGET_HEADER) != 0) {
                fclose(f);
                set_err(err, err_len, "%s: not an echo-widget file", path);
                return -1;
            }
            continue;
        }
        if (line[0] == '#' || line[0] == '\0')
            continue;
        char *sp = strchr(line, ' ');
        if (!sp)
            continue;
        *sp = '\0';
        const char *key = line;
        const char *val = sp + 1;
        if (!strcmp(key, "name")) {
            snprintf(out->name, sizeof(out->name), "%s", val);
            have_name = 1;
        } else if (!strcmp(key, "version")) {
            out->version = atoi(val);
        } else if (!strcmp(key, "type")) {
            int t = screen_type_from_name(val);
            if (t < 0) {
                fclose(f);
                set_err(err, err_len, "%s: unknown type '%s'", path, val);
                return -1;
            }
            out->widget.type = t;
            have_type = 1;
        } else if (!strcmp(key, "x")) {
            out->widget.x = atoi(val);
        } else if (!strcmp(key, "y")) {
            out->widget.y = atoi(val);
        } else if (!strcmp(key, "w")) {
            out->widget.w = atoi(val);
        } else if (!strcmp(key, "h")) {
            out->widget.h = atoi(val);
        } else if (!strcmp(key, "visible")) {
            out->widget.visible = atoi(val) ? 1 : 0;
        } else if (!strcmp(key, "binding")) {
            snprintf(out->widget.binding, sizeof(out->widget.binding), "%s",
                     strcmp(val, "-") ? val : "");
        } else if (!strcmp(key, "caption")) {
            snprintf(out->widget.caption, sizeof(out->widget.caption), "%s",
                     strcmp(val, "-") ? val : "");
        } else if (!strcmp(key, "color")) {
            int c = screen_color_from_name(val);
            out->widget.color = c >= 0 ? c : SCREEN_COLOR_AUTO;
        }
    }
    fclose(f);
    if (!seen_header || !have_name || !have_type || out->version < 1 ||
        out->widget.w < 8 || out->widget.h < 8) {
        set_err(err, err_len, "%s: incomplete widget file", path);
        return -1;
    }
    return 0;
}

int studio_widgets_load(const char *dir, const char *name, StudioWidget *out,
                        char *err, size_t err_len)
{
    char path[512];
    if (!out) {
        set_err(err, err_len, "no destination");
        return -1;
    }
    if (path_for(dir, name, path, sizeof(path)) != 0) {
        set_err(err, err_len, "invalid widget name '%s'", name ? name : "");
        return -1;
    }
    if (parse_file(path, out, err, err_len) != 0)
        return -1;
    if (strcmp(out->name, name) != 0) {
        set_err(err, err_len, "%s: stored name '%s' does not match", path,
                out->name);
        return -1;
    }
    out->widget.id[0] = '\0';
    return 0;
}

int studio_widgets_save(const char *dir, const char *name,
                        const ScreenWidget *src, int *version_out, char *err,
                        size_t err_len)
{
    char path[512], tmp[600];
    if (!src || path_for(dir, name, path, sizeof(path)) != 0) {
        if (name && studio_widgets_name_reserved(name))
            set_err(err, err_len,
                    "'%s' is a built-in widget type and cannot be replaced",
                    name);
        else
            set_err(err, err_len, "invalid widget name '%s'",
                    name ? name : "");
        return -1;
    }
    int version = 1;
    if (access(path, F_OK) == 0) {
        /* Never silently reset a user widget: a broken file stays broken
         * until the user removes it, so versioning cannot go backwards. */
        StudioWidget old;
        if (parse_file(path, &old, err, err_len) != 0)
            return -1;
        version = old.version + 1;
    }
    if (mkdir_p(dir) != 0) {
        set_err(err, err_len, "cannot create %s: %s", dir, strerror(errno));
        return -1;
    }
    snprintf(tmp, sizeof(tmp), "%s.tmp.%ld", path, (long)getpid());
    FILE *f = fopen(tmp, "w");
    if (!f) {
        set_err(err, err_len, "cannot write %s: %s", tmp, strerror(errno));
        return -1;
    }
    fprintf(f, "%s\n", WIDGET_HEADER);
    fprintf(f, "name %s\n", name);
    fprintf(f, "version %d\n", version);
    fprintf(f, "type %s\n", screen_type_name(src->type));
    fprintf(f, "x %d\n", src->x);
    fprintf(f, "y %d\n", src->y);
    fprintf(f, "w %d\n", src->w);
    fprintf(f, "h %d\n", src->h);
    fprintf(f, "visible %d\n", src->visible ? 1 : 0);
    fprintf(f, "binding %s\n", src->binding[0] ? src->binding : "-");
    fprintf(f, "caption %s\n", src->caption[0] ? src->caption : "-");
    fprintf(f, "color %s\n", screen_color_name(src->color));
    int ok = !ferror(f) && fflush(f) == 0;
    if (fclose(f) != 0)
        ok = 0;
    if (!ok || rename(tmp, path) != 0) {
        unlink(tmp);
        set_err(err, err_len, "cannot store %s: %s", path, strerror(errno));
        return -1;
    }
    if (version_out)
        *version_out = version;
    return 0;
}

int studio_widgets_list(const char *dir, char names[][SCREEN_NAME_MAX],
                        int *versions, int max)
{
    DIR *d = opendir(dir);
    if (!d)
        return -1;
    int n = 0;
    struct dirent *de;
    while ((de = readdir(d)) != NULL && n < max) {
        size_t len = strlen(de->d_name);
        if (len <= 7 || strcmp(de->d_name + len - 7, ".widget") != 0)
            continue;
        char stem[SCREEN_NAME_MAX];
        if (len - 7 >= sizeof(stem))
            continue;
        memcpy(stem, de->d_name, len - 7);
        stem[len - 7] = '\0';
        if (!screen_name_valid(stem) || studio_widgets_name_reserved(stem))
            continue;
        StudioWidget w;
        char err[128];
        if (studio_widgets_load(dir, stem, &w, err, sizeof(err)) != 0)
            continue;
        snprintf(names[n], SCREEN_NAME_MAX, "%s", stem);
        if (versions)
            versions[n] = w.version;
        n++;
    }
    closedir(d);
    return n;
}
