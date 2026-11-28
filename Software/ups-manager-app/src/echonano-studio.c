/* Echo Nano Studio — screen design workbench for the 142x428 LVGL panel.
 *
 * The canvas is rendered by the same Screen v2 renderer the device daemon
 * uses, so the preview is not a mock-up.  Studio runs on the Echo Nano
 * device itself: it edits the document, saves *.screen files and keeps the
 * panel in step through the local echodashctl CLI.  Editing is live: a change
 * is saved and applied after a short debounce, with exactly one device
 * transaction in flight at a time.  There is no SSH or password path; a
 * Studio started on another machine cannot reach the panel. */
#define _GNU_SOURCE
#include <gtk/gtk.h>
#include <cairo.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "paths.h"
#include "studio/studio_battery.h"
#include "studio/studio_model.h"
#include "studio/studio_preview.h"
#include "studio/studio_widgets.h"
#include "ui/screen/screen_registry.h"

#define APP_TITLE "Echo Nano Studio"
#define WIDGET_W STUDIO_W
#define WIDGET_H STUDIO_H
/* Bezel-clipped margin shown on the canvas guide (device pixels). */
#define SAFE_MARGIN 2

/* One device transaction at a time.  The states are the only ones the UI is
 * allowed to show; "Synced" is set exclusively from APPLY_RESULT=ok. */
enum ConnState {
    CONN_DISCONNECTED = 0,
    CONN_CONNECTING,
    CONN_CONNECTED,
    CONN_SYNCING,
    CONN_SYNCED,
    CONN_FAILED,
    CONN_VERSION
};

typedef struct App App;
struct App {
    GtkApplication *app;
    GtkWidget *window;
    GtkWidget *stack;

    GtkWidget *nav_screen, *nav_battery, *nav_modules, *nav_settings;
    GtkWidget *battery_page;
    StudioBattery *battery;

    /* Screen workspace */
    GtkWidget *page_list, *component_list, *canvas, *inspector_placeholder;
    GtkWidget *my_widget_list;
    GtkWidget *inspector_box, *insp_type, *insp_id, *insp_hint;
    GtkWidget *spin_x, *spin_y, *spin_w, *spin_h;
    GtkWidget *visible_switch, *color_dd, *binding_entry, *caption_entry;
    GtkWidget *content_label, *caption_row, *binding_row, *color_row;
    GtkWidget *data_cfg_box, *source_dd, *refresh_spin, *precision_spin;
    GtkWidget *unit_entry, *warn_entry, *error_entry, *stale_spin;
    GtkWidget *offline_entry, *insp_multi;
    GtkWidget *dup_widget_btn, *del_widget_btn;
    GtkWidget *page_title, *dirty_label;
    GtkWidget *save_btn, *undo_btn, *redo_btn;
    GtkWidget *conn_dot, *conn_label, *zoom_label, *rot_btn, *rot_label;
    GtkWidget *panel_btn;
    /* Rotation is a device transaction: one request in flight, and the
     * previous angle is kept so a refusal can restore it truthfully. */
    GSubprocess *rot_proc;
    int rot_busy;
    int rot_prev;
    GtkWidget *theme_btn;
    GtkWidget *console_view, *problems_view, *resources_view;
    GtkWidget *bottom_nb, *bottom_toggle;
    int bottom_open;
    GtkWidget *status_device, *status_version, *status_screen, *status_message;
    GtkWidget *status_sync;

    /* Settings */
    GtkWidget *settings_version;
    GtkWidget *settings_status;
    GtkWidget *settings_device;
    GtkWidget *settings_diag;
    GtkWidget *settings_weather_status;
    GtkWidget *weather_auto_radio;
    GtkWidget *weather_manual_radio;
    GtkWidget *weather_lat, *weather_lon, *weather_place;
    GtkWidget *weather_token_entry, *weather_token_show_btn;
    GtkWidget *weather_token_status;
    GtkWidget *weather_location_label, *weather_last_success;
    GtkWidget *settings_theme_btn, *settings_rot_btn;
    GtkWidget *settings_default_dd, *settings_refresh_spin;
    GtkWidget *settings_time_dd, *settings_date_dd, *settings_units_dd;
    GtkWidget *settings_local_status;

    GtkCssProvider *css;

    StudioDoc doc;
    StudioPreview *preview;
    char screens_dir[STUDIO_DIR_MAX];
    char widgets_dir[STUDIO_DIR_MAX];
    char version[64];
    int api_version;
    int format_version;

    int zoom_pct;
    int studio_dark;
    int theme_dark;
    int rotation180;
    int panel_on; /* -1 unknown, 0 off, 1 on (last confirmed device state) */
    int sel;
    int updating;
    int edit_open;

    /* Save-driven sync: one device transaction in flight.  A second Save
     * made while it runs coalesces into one follow-up. */
    int sync_running;
    int sync_pending;
    char apply_tmp[256];
    char last_sync[32];
    char last_result[160];
    GSubprocess *apply_proc;
    int shutting_down;

    int drop_hover;     /* palette drag is over the canvas */
    int grid_on;        /* 10 px grid and alignment guides */
    /* Canvas translation in screen pixels, on top of the centred, fitted
     * panel.  Only the editor view moves; widget coordinates never do. */
    double pan_x, pan_y;
    int pan_mode;       /* middle-button drag is panning the canvas */
    double pan_last_x, pan_last_y;
    int sel_marks[SCREEN_MAX_WIDGETS];  /* multi-selection flags */
    ScreenWidget clip[SCREEN_MAX_WIDGETS];
    int clip_count;
    GtkWidget *grid_btn;
    int drag_mode;      /* 0 none, 1 move, 2 resize */
    int drag_handle;
    int drag_snapshot;
    int drag_press_x, drag_press_y;
    int drag_cur_x, drag_cur_y;
    int drag_moved;
    int orig_x, orig_y, orig_w, orig_h;

    int name_count;
    char names[64][STUDIO_NAME_MAX];

    int conn;
    char conn_detail[160];
    int local_device;
    char import_path[1024];
    guint tick_id;
};

static void refresh_all(App *a);
static void refresh_pages(App *a);
static void refresh_components(App *a);
static void refresh_my_widgets(App *a);
static void update_inspector(App *a);
static void update_header(App *a);
static void preview_refresh(App *a);
static void set_conn(App *a, int state, const char *detail);
static void settings_load(App *a);
static void settings_save(App *a);
static void settings_weather_load(App *a);
static void settings_weather_status(App *a);
static void settings_local_load(App *a);
static void settings_local_save(App *a);
static void sync_start(App *a);

/* ------------------------------------------------------------------ util */

static GtkWidget *label_new(const char *text, const char *css)
{
    GtkWidget *l = gtk_label_new(text ? text : "");
    gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
    gtk_widget_set_halign(l, GTK_ALIGN_START);
    gtk_label_set_wrap(GTK_LABEL(l), TRUE);
    if (css)
        gtk_widget_add_css_class(l, css);
    return l;
}

static GtkWidget *section_label(const char *text)
{
    GtkWidget *l = label_new(text, "section-title");
    /* Headings are one line by definition.  Letting them wrap makes GTK
     * request only the longest word as their width, which is how "MY
     * WIDGETS" ended up stacked in the side panel. */
    gtk_label_set_wrap(GTK_LABEL(l), FALSE);
    gtk_label_set_lines(GTK_LABEL(l), 1);
    gtk_widget_set_halign(l, GTK_ALIGN_FILL);
    gtk_widget_set_margin_top(l, 10);
    gtk_widget_set_margin_bottom(l, 4);
    return l;
}

static GtkWidget *icon_button(const char *icon, const char *tip)
{
    GtkWidget *b = gtk_button_new_from_icon_name(icon);
    gtk_widget_add_css_class(b, "flat");
    if (tip)
        gtk_widget_set_tooltip_text(b, tip);
    return b;
}

static void log_line(App *a, const char *fmt, ...)
{
    if (!a->console_view)
        return;
    char text[768];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);
    char line[840];
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    snprintf(line, sizeof(line), "%02d:%02d:%02d  %s\n", tm.tm_hour,
             tm.tm_min, tm.tm_sec, text);
    GtkTextBuffer *buf =
        gtk_text_view_get_buffer(GTK_TEXT_VIEW(a->console_view));
    GtkTextIter end;
    gtk_text_buffer_get_end_iter(buf, &end);
    gtk_text_buffer_insert(buf, &end, line, -1);
    gtk_text_buffer_get_end_iter(buf, &end);
    gtk_text_view_scroll_to_iter(GTK_TEXT_VIEW(a->console_view), &end, 0.0,
                                 FALSE, 0.0, 0.0);
}

static void problem(App *a, const char *fmt, ...)
{
    char text[768];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);
    log_line(a, "ERROR: %s", text);
    if (a->problems_view) {
        GtkTextBuffer *buf =
            gtk_text_view_get_buffer(GTK_TEXT_VIEW(a->problems_view));
        GtkTextIter end;
        gtk_text_buffer_get_end_iter(buf, &end);
        gtk_text_buffer_insert(buf, &end, text, -1);
        gtk_text_buffer_insert(buf, &end, "\n", -1);
    }
    if (a->status_message) {
        gtk_label_set_text(GTK_LABEL(a->status_message), text);
        gtk_widget_set_tooltip_text(a->status_message, text);
    }
    /* A problem the user cannot see is a problem that will be ignored: open
     * the dock and show the Problems tab whenever one is recorded. */
    if (a->bottom_nb) {
        if (!a->bottom_open) {
            a->bottom_open = 1;
            gtk_widget_set_visible(a->bottom_nb, TRUE);
            if (a->bottom_toggle) {
                gtk_button_set_icon_name(GTK_BUTTON(a->bottom_toggle),
                                         "pan-down-symbolic");
                gtk_widget_set_tooltip_text(
                    GTK_WIDGET(a->bottom_toggle),
                    "Collapse Console / Problems / Resources");
            }
        }
        gtk_notebook_set_current_page(GTK_NOTEBOOK(a->bottom_nb), 1);
    }
}

static void status_note(App *a, const char *fmt, ...)
{
    if (!a->status_message)
        return;
    char text[768];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);
    gtk_label_set_text(GTK_LABEL(a->status_message), text);
    gtk_widget_set_tooltip_text(a->status_message, text);
}

/* Connection feedback inline on the Settings page; the Console is not visible
 * there, so a silent failure would look like nothing happened. */
static void settings_note(App *a, int ok, const char *fmt, ...)
{
    if (!a->settings_status)
        return;
    char text[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);
    gtk_label_set_text(GTK_LABEL(a->settings_status), text);
    gtk_widget_set_visible(a->settings_status, TRUE);
    gtk_widget_remove_css_class(a->settings_status, "muted");
    gtk_widget_remove_css_class(a->settings_status, "dirty");
    gtk_widget_add_css_class(a->settings_status, ok ? "muted" : "dirty");
}

static const char *conn_text(int s)
{
    switch (s) {
    case CONN_CONNECTING: return "Connecting…";
    case CONN_CONNECTED: return "Connected";
    case CONN_SYNCING: return "Syncing…";
    case CONN_SYNCED: return "Synced";
    case CONN_FAILED: return "Sync Failed";
    case CONN_VERSION: return "Daemon incompatible";
    default: return "Disconnected";
    }
}

static void panel_sync_label(App *a);

static void set_conn(App *a, int state, const char *detail)
{
    a->conn = state;
    snprintf(a->conn_detail, sizeof(a->conn_detail), "%s", detail ? detail : "");
    if (!a->conn_dot || !a->conn_label)
        return;
    gtk_widget_remove_css_class(a->conn_dot, "dot-ok");
    gtk_widget_remove_css_class(a->conn_dot, "dot-warn");
    gtk_widget_remove_css_class(a->conn_dot, "dot-err");
    gtk_widget_remove_css_class(a->conn_dot, "dot-idle");
    const char *dot = "dot-idle";
    if (state == CONN_CONNECTED || state == CONN_SYNCED)
        dot = "dot-ok";
    else if (state == CONN_CONNECTING || state == CONN_SYNCING)
        dot = "dot-warn";
    else if (state == CONN_FAILED || state == CONN_VERSION)
        dot = "dot-err";
    gtk_widget_add_css_class(a->conn_dot, dot);
    gtk_label_set_text(GTK_LABEL(a->conn_label), conn_text(state));
    gtk_widget_set_tooltip_text(a->conn_label,
                                detail && detail[0] ? detail : conn_text(state));
    if (a->status_device)
        gtk_label_set_text(GTK_LABEL(a->status_device), conn_text(state));
    if (state == CONN_FAILED)
        gtk_widget_add_css_class(a->conn_label, "dirty");
    else
        gtk_widget_remove_css_class(a->conn_label, "dirty");
    /* Panel power is a device action, not a preview setting.  Away from the
     * device the state is unknown again, so the label must not claim one. */
    if (a->panel_btn) {
        if (state != CONN_CONNECTED && state != CONN_SYNCED) {
            a->panel_on = -1;
            panel_sync_label(a);
        }
        gtk_widget_set_sensitive(a->panel_btn,
                                 state == CONN_CONNECTED ||
                                     state == CONN_SYNCED);
    }
}

/* --------------------------------------------------------------- settings */

static void settings_path(char *out, size_t n)
{
    const char *base = g_get_user_config_dir();
    snprintf(out, n, "%s/echo-nano/studio.conf", base);
}

static void settings_load(App *a)
{
    a->theme_dark = 1;
    char path[512], *data = NULL;
    settings_path(path, sizeof(path));
    if (g_file_get_contents(path, &data, NULL, NULL)) {
        char *line = data;
        while (line && *line) {
            char *nl = strchr(line, '\n');
            if (nl)
                *nl = 0;
            char *eq = strchr(line, '=');
            if (eq) {
                *eq = 0;
                const char *v = eq + 1;
                if (!strcmp(line, "theme_dark"))
                    a->theme_dark = atoi(v) != 0;
                /* host/user/port/sync_theme from older builds are ignored:
                 * the Studio controls the device it runs on, and the theme is
                 * always mirrored to that device. */
            }
            line = nl ? nl + 1 : NULL;
        }
        g_free(data);
    }
}

static void settings_save(App *a)
{
    char path[512], dir[512];
    settings_path(path, sizeof(path));
    snprintf(dir, sizeof(dir), "%s/echo-nano", g_get_user_config_dir());
    g_mkdir_with_parents(dir, 0700);
    char text[256];
    snprintf(text, sizeof(text), "theme_dark=%d\n", a->studio_dark);
    if (!g_file_set_contents(path, text, -1, NULL))
        problem(a, "Could not save Studio settings");
}

/* ------------------------------------------------------- local device I/O */

#define ECHODASHCTL "/usr/bin/echodashctl"

/* Studio must run on the Echo Nano itself.  The local daemon state directory
 * and the installed CLI are the two things a host machine cannot fake, so
 * their presence selects local control; there is deliberately no SSH path. */
static int local_device_present(void)
{
    return access(ECHODASHCTL, X_OK) == 0 &&
           access(ECHO_STATE_DIR, F_OK) == 0;
}

static int run_local(const char *command, char **out, char **err)
{
    GError *gerr = NULL;
    gint wait_status = 0;
    gchar *so = NULL, *se = NULL;
    char *argv[] = { "/bin/sh", "-c", (char *)command, NULL };
    gboolean ok = g_spawn_sync(NULL, argv, NULL, G_SPAWN_SEARCH_PATH, NULL,
                               NULL, &so, &se, &wait_status, &gerr);
    if (out)
        *out = so ? g_strdup(so) : g_strdup("");
    if (err)
        *err = se ? g_strdup(se) : g_strdup("");
    g_free(so);
    g_free(se);
    if (!ok) {
        if (err && *err)
            g_free(*err);
        if (err)
            *err = g_strdup(gerr ? gerr->message : "spawn failed");
        if (gerr)
            g_error_free(gerr);
        return -1;
    }
    return WIFEXITED(wait_status) ? WEXITSTATUS(wait_status) : -1;
}

/* run_local hands a command to /bin/sh; anything in its argv is visible in
 * the process list.  The weather API token must never be, so it goes to the
 * child on stdin instead: `echodashctl weather token -` reads exactly that. */
static int run_local_stdin(const char *command, const char *input, char **out,
                           char **err)
{
    gchar *so = NULL, *se = NULL;
    gsize so_len = 0, se_len = 0;
    char *argv[] = { "/bin/sh", "-c", (char *)command, NULL };
    GError *gerr = NULL;
    GPid pid = -1;
    int in_fd = -1, out_fd = -1, err_fd = -1;
    int status = 0;

    if (out)
        *out = NULL;
    if (err)
        *err = NULL;

    gboolean ok = g_spawn_async_with_pipes(
        NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_DO_NOT_REAP_CHILD,
        NULL, NULL, &pid, &in_fd, &out_fd, &err_fd, &gerr);
    if (!ok) {
        if (err)
            *err = g_strdup(gerr ? gerr->message : "spawn failed");
        if (gerr)
            g_error_free(gerr);
        return -1;
    }
    if (input) {
        const char *p = input;
        size_t left = strlen(input);
        while (left) {
            ssize_t w = write(in_fd, p, left);
            if (w <= 0)
                break;
            p += w;
            left -= (size_t)w;
        }
        const char nl = '\n';
        ssize_t ignored = write(in_fd, &nl, 1);
        (void)ignored;
    }
    close(in_fd);

    GIOChannel *co = g_io_channel_unix_new(out_fd);
    g_io_channel_set_encoding(co, NULL, NULL);
    g_io_channel_read_to_end(co, &so, &so_len, NULL);
    g_io_channel_unref(co);

    GIOChannel *ce = g_io_channel_unix_new(err_fd);
    g_io_channel_set_encoding(ce, NULL, NULL);
    g_io_channel_read_to_end(ce, &se, &se_len, NULL);
    g_io_channel_unref(ce);

    waitpid(pid, &status, 0);
    g_spawn_close_pid(pid);

    if (out)
        *out = g_strdup(so ? so : "");
    if (err)
        *err = g_strdup(se ? se : "");
    g_free(so);
    g_free(se);
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

/* ----------------------------------------------------------- theme / css */

/* Warm graphite and a single amber accent.  The palette is picked from the
 * bench-instrument world rather than a blue console: surfaces stay neutral,
 * colour is reserved for the power-flow diagram and the battery cell. */
static const char *css_dark =
    "window { background:#0f0e0c; color:#e9e2d7; }"
    ".nav-rail { background:#131210; border-right:1px solid #26221d; padding:10px 6px; }"
    ".nav-button { background:transparent; border:1px solid transparent;"
    "  border-radius:12px; padding:9px 4px; color:#9a9083; }"
    ".nav-button:hover { background:#1a1815; color:#ece5da; }"
    ".nav-button.active { background:#211d18; color:#e6b06a; border-color:#3a3126; }"
    ".nav-button:disabled { color:#57504a; }"
    ".workspace { background:#0f0e0c; }"
    ".side-panel { background:#131210; border-right:1px solid #26221d; }"
    ".inspector { background:#131210; border-left:1px solid #26221d; }"
    ".toolbar { background:#131210; border-bottom:1px solid #26221d; padding:8px 14px; }"
    ".subbar { background:#131210; border-bottom:1px solid #201d19; padding:6px 14px; }"
    ".canvas-area { background:#0a0908; }"
    ".bottom-panel { background:#12110f; border-top:1px solid #26221d; }"
    ".section-title { font-family:'DejaVu Sans Mono'; font-size:11px;"
    "  font-weight:600; color:#9a9083; }"
    ".page-title { font-size:16px; font-weight:600; color:#efe8dd; }"
    ".muted { color:#9a9083; }"
    ".dim { color:#6e665c; }"
    ".dirty { color:#e0a45a; }"
    ".pill { background:#1d1a16; border-radius:999px; padding:2px 9px; color:#b3a99b; }"
    ".dot-idle { color:#6e665c; } .dot-ok { color:#7cc48e; }"
    ".dot-warn { color:#e0a45a; } .dot-err { color:#e58375; }"
    ".status-strip { background:#0c0b09; border-top:1px solid #26221d; padding:5px 12px; }"
    "list { background:transparent; }"
    "list row { border-radius:8px; padding:4px 6px; }"
    "list row:selected { background:#241f19; color:#f1eae0; }"
    ".prop-label { color:#a3988a; font-size:12px; }"
    ".palette-purpose { font-size:10px; color:#7d7468; }"
    ".side-panel button, .toolbar button { color:#d7cec1; }"
    "entry, spinbutton, dropdown, button { border-radius:8px; }"
    /* Muted control surfaces: the default light Adwaita button/entry fill is
     * far too bright against the dark workspace, so every control gets a dark
     * surface and the accent appears only on the primary action. */
    "button { background-image:none; background-color:#1b1814;"
    "  border:1px solid #322c24; box-shadow:none; color:#d7cec1; }"
    "button:hover { background-color:#221e19; }"
    "button:active, button:checked { background-color:#28231d; }"
    "button:disabled { background-color:#151310; border-color:#26221d;"
    "  color:#5f574e; }"
    "button.flat { background-color:transparent; border-color:transparent; }"
    "button.flat:hover { background-color:#1c1915; }"
    "button.suggested-action { background-color:#e0a45a;"
    "  border-color:#e0a45a; color:#221605; }"
    "button.suggested-action:hover { background-color:#eab267; }"
    "button.suggested-action:disabled { background-color:#3a3226;"
    "  border-color:#3a3226; color:#8a7d68; }"
    "button.destructive-action { background-color:#3a1c17;"
    "  border-color:#5a2a22; color:#f3c7bf; }"
    "button.destructive-action:hover { background-color:#47211b; }"
    "entry, spinbutton { background-color:#12100e; border:1px solid #322c24;"
    "  color:#e9e2d7; }"
    "spinbutton button { background-color:transparent; border:none;"
    "  color:#b3a99b; }"
    "spinbutton button:hover { background-color:#221e19; }"
    "dropdown > button { background-color:#1b1814; border:1px solid #322c24;"
    "  color:#d7cec1; }"
    "notebook > header { background:#131210; }"
    "textview { background:#0a0908; color:#d7cec1; }"
    "checkbutton { color:#d7cec1; }"
    "switch { background-color:#2a251f; border:1px solid #3a332a; }"
    "switch:checked { background-color:#e0a45a; border-color:#e0a45a; }"
    "switch > slider { background-color:#e9e2d7; }"
    "switch:checked > slider { background-color:#221605; }";

/* The same warm palette on paper: off-white surfaces with the amber accent
 * darkened until it carries 4.5:1 as text and on the primary button. */
static const char *css_light =
    "window { background:#f2eee7; color:#241f19; }"
    ".nav-rail { background:#ece6dc; border-right:1px solid #d9d1c5; padding:10px 6px; }"
    ".nav-button { background:transparent; border:1px solid transparent;"
    "  border-radius:12px; padding:9px 4px; color:#6e6458; }"
    ".nav-button:hover { background:#e3dccf; color:#241f19; }"
    ".nav-button.active { background:#fffdf8; color:#8f5312; border-color:#d9c7a9; }"
    ".nav-button:disabled { color:#a9a094; }"
    ".workspace { background:#f2eee7; }"
    ".side-panel { background:#f7f3ec; border-right:1px solid #ddd5c8; }"
    ".inspector { background:#f7f3ec; border-left:1px solid #ddd5c8; }"
    ".toolbar { background:#fbf8f2; border-bottom:1px solid #ddd5c8; padding:8px 14px; }"
    ".subbar { background:#f7f3ec; border-bottom:1px solid #e4ddd2; padding:6px 14px; }"
    ".canvas-area { background:#e5ded3; }"
    ".bottom-panel { background:#f7f3ec; border-top:1px solid #ddd5c8; }"
    ".section-title { font-family:'DejaVu Sans Mono'; font-size:11px;"
    "  font-weight:600; color:#6e6458; }"
    ".page-title { font-size:16px; font-weight:600; color:#1d1914; }"
    ".muted { color:#6e6458; }"
    ".dim { color:#948b7f; }"
    ".dirty { color:#a05f0c; }"
    ".pill { background:#ece6dc; border-radius:999px; padding:2px 9px; color:#5b5246; }"
    ".dot-idle { color:#948b7f; } .dot-ok { color:#2f7d4a; }"
    ".dot-warn { color:#a05f0c; } .dot-err { color:#b03a2e; }"
    ".status-strip { background:#fbf8f2; border-top:1px solid #ddd5c8; padding:5px 12px; }"
    "list { background:transparent; }"
    "list row { border-radius:8px; padding:4px 6px; }"
    "list row:selected { background:#f0e4cf; color:#241f19; }"
    ".prop-label { color:#5f564a; font-size:12px; }"
    ".palette-purpose { font-size:10px; color:#857b6e; }"
    ".side-panel button, .toolbar button { color:#241f19; }"
    "entry, spinbutton, dropdown, button { border-radius:8px; }"
    "button { background-image:none; background-color:#fffdf8;"
    "  border:1px solid #d9d1c5; box-shadow:none; color:#241f19; }"
    "button:hover { background-color:#f6f1e8; }"
    "button:active, button:checked { background-color:#efe8db; }"
    "button:disabled { background-color:#f0ece4; border-color:#e2dbcf;"
    "  color:#a29a8d; }"
    "button.flat { background-color:transparent; border-color:transparent; }"
    "button.flat:hover { background-color:#ece5d9; }"
    "button.suggested-action { background-color:#8f5312;"
    "  border-color:#8f5312; color:#fff8ee; }"
    "button.suggested-action:hover { background-color:#a2621b; }"
    "button.suggested-action:disabled { background-color:#e6d9c4;"
    "  border-color:#e6d9c4; color:#a2917a; }"
    "button.destructive-action { background-color:#b03a2e;"
    "  border-color:#b03a2e; color:#fff7f4; }"
    "button.destructive-action:hover { background-color:#c04437; }"
    "entry, spinbutton { background-color:#fffdf8; border:1px solid #d9d1c5;"
    "  color:#241f19; }"
    "dropdown > button { background-color:#fffdf8; border:1px solid #d9d1c5;"
    "  color:#241f19; }"
    "notebook > header { background:#f7f3ec; }"
    "textview { background:#fffdf8; color:#241f19; }"
    "checkbutton { color:#241f19; }"
    "switch { background-color:#ded5c7; border:1px solid #cfc5b5; }"
    "switch:checked { background-color:#8f5312; border-color:#8f5312; }"
    "switch > slider { background-color:#fffdf8; }"
    "switch:checked > slider { background-color:#fff8ee; }";

static void apply_css(App *a)
{
    /* Keep built-in widgets (menus, scrollbars, popovers, selections) in the
     * same light/dark family as the workspace; the custom rules below only
     * refine the surfaces that need it. */
    GtkSettings *settings = gtk_settings_get_default();
    if (settings)
        g_object_set(settings, "gtk-application-prefer-dark-theme",
                     a->studio_dark, NULL);
    if (!a->css) {
        a->css = gtk_css_provider_new();
        gtk_style_context_add_provider_for_display(
            gdk_display_get_default(), GTK_STYLE_PROVIDER(a->css),
            GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    }
    gtk_css_provider_load_from_data(a->css,
                                    a->studio_dark ? css_dark : css_light, -1);
    if (a->canvas)
        gtk_widget_queue_draw(a->canvas);
}

/* ------------------------------------------------------------- model glue */

static void update_header(App *a)
{
    if (!a->page_title)
        return;
    const char *name = a->doc.doc.name[0] ? a->doc.doc.name : "No page";
    gtk_label_set_text(GTK_LABEL(a->page_title), name);
    /* Two independent facts: whether the page on disk matches the editor
     * ("Saved" / "Unsaved changes") and whether the device confirmed it
     * (the connection dot and label at the right of the toolbar). */
    gtk_label_set_text(GTK_LABEL(a->dirty_label),
                       a->doc.dirty ? "Unsaved changes" : "Saved");
    gtk_widget_remove_css_class(a->dirty_label, "dirty");
    gtk_widget_remove_css_class(a->dirty_label, "muted");
    gtk_widget_add_css_class(a->dirty_label,
                             a->doc.dirty ? "dirty" : "muted");
    if (a->undo_btn)
        gtk_widget_set_sensitive(a->undo_btn,
                                 studio_model_can_undo(&a->doc));
    if (a->redo_btn)
        gtk_widget_set_sensitive(a->redo_btn,
                                 studio_model_can_redo(&a->doc));
}

static void preview_refresh(App *a)
{
    if (a->preview && a->doc.doc.count > 0)
        studio_preview_show_screen(a->preview, &a->doc.doc);
    if (a->canvas)
        gtk_widget_queue_draw(a->canvas);
    update_header(a);
    /* Edits change the local document only.  The panel is updated when the
     * user presses Save, which saves and confirms through the daemon once. */
}

static void load_page(App *a, const char *name)
{
    char discarded[STUDIO_NAME_MAX] = "";
    if (a->doc.dirty && a->doc.doc.name[0]) {
        snprintf(discarded, sizeof(discarded), "%s", a->doc.doc.name);
        log_line(a, "Discarded unsaved edits to %s (Save was not pressed)",
                 discarded);
    }
    if (studio_model_load(&a->doc, name) != 0) {
        problem(a, "Could not open page %s", name);
        return;
    }
    a->sel = -1;
    memset(a->sel_marks, 0, sizeof(a->sel_marks));
    a->edit_open = 0;
    a->pan_x = 0;
    a->pan_y = 0;
    refresh_all(a);
    if (discarded[0])
        status_note(a, "Unsaved edits to %s were discarded", discarded);
    else
        status_note(a, "");
    log_line(a, "Opened page %s (%d components)", name, a->doc.doc.count);
}

static void begin_edit(App *a)
{
    if (a->doc.doc.name[0])
        studio_model_snapshot(&a->doc);
    a->edit_open = 1;
}

static void end_edit(App *a)
{
    a->edit_open = 0;
}

static void refresh_pages(App *a)
{
    if (!a->page_list)
        return;
    GtkWidget *child;
    while ((child = gtk_widget_get_first_child(a->page_list)))
        gtk_list_box_remove(GTK_LIST_BOX(a->page_list), child);
    a->name_count = studio_model_list(&a->doc, a->names, 64);
    for (int i = 0; i < a->name_count; i++) {
        GtkWidget *l = label_new(a->names[i], NULL);
        GtkWidget *row = gtk_list_box_row_new();
        gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), l);
        g_object_set_data_full(G_OBJECT(row), "name",
                               g_strdup(a->names[i]), g_free);
        gtk_list_box_append(GTK_LIST_BOX(a->page_list), row);
    }
    a->updating = 1;
    GtkWidget *row = gtk_widget_get_first_child(a->page_list);
    while (row) {
        const char *n = g_object_get_data(G_OBJECT(row), "name");
        if (n && !strcmp(n, a->doc.doc.name))
            gtk_list_box_select_row(GTK_LIST_BOX(a->page_list),
                                    GTK_LIST_BOX_ROW(row));
        row = gtk_widget_get_next_sibling(row);
    }
    a->updating = 0;
}

static void refresh_components(App *a)
{
    if (!a->component_list)
        return;
    GtkWidget *child;
    while ((child = gtk_widget_get_first_child(a->component_list)))
        gtk_list_box_remove(GTK_LIST_BOX(a->component_list), child);
    int order[SCREEN_MAX_WIDGETS];
    int n = a->doc.doc.count;
    for (int i = 0; i < n; i++)
        order[i] = i;
    for (int i = 0; i < n; i++)
        for (int j = i + 1; j < n; j++)
            if (a->doc.doc.widgets[order[j]].z >
                a->doc.doc.widgets[order[i]].z) {
                int t = order[i];
                order[i] = order[j];
                order[j] = t;
            }
    for (int k = 0; k < n; k++) {
        int idx = order[k];
        const ScreenWidget *w = &a->doc.doc.widgets[idx];
        char text[128];
        snprintf(text, sizeof(text), "%s%s  ·  %s",
                 w->visible ? "" : "◌ ", w->id, screen_type_name(w->type));
        GtkWidget *l = label_new(text, w->visible ? NULL : "dim");
        GtkWidget *row = gtk_list_box_row_new();
        gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), l);
        g_object_set_data(G_OBJECT(row), "idx", GINT_TO_POINTER(idx));
        gtk_list_box_append(GTK_LIST_BOX(a->component_list), row);
    }
    a->updating = 1;
    GtkWidget *row = gtk_widget_get_first_child(a->component_list);
    while (row) {
        int idx = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(row), "idx"));
        if (idx == a->sel && a->sel >= 0)
            gtk_list_box_select_row(GTK_LIST_BOX(a->component_list),
                                    GTK_LIST_BOX_ROW(row));
        row = gtk_widget_get_next_sibling(row);
    }
    a->updating = 0;
}

static void refresh_resources(App *a)
{
    if (!a->resources_view)
        return;
    GtkTextBuffer *buf =
        gtk_text_view_get_buffer(GTK_TEXT_VIEW(a->resources_view));
    GString *s = g_string_new(NULL);
    g_string_append_printf(s, "Panel        %d x %d px (RGB565, LVGL)\n",
                           WIDGET_W, WIDGET_H);
    g_string_append_printf(s, "Screen       %s\n",
                           a->doc.doc.name[0] ? a->doc.doc.name : "(none)");
    g_string_append_printf(s, "Components   %d / %d\n\n", a->doc.doc.count,
                           SCREEN_MAX_WIDGETS);
    g_string_append(s, "Data bindings available for metric / text / status:\n"
                       "  clock  clock_s  date  date_long  weekday  weekday_long\n"
                       "  month_title  cpu  ram  mem  battery  voltage  state\n"
                       "  tte  roll  pitch  yrel  temp  imu  module\n"
                       "  weather_place  weather_state  weather_desc\n"
                       "  weather_humidity  weather_wind  weather_temp_hero\n"
                       "  weather_feels  weather_rain  weather_uv  weather_aqi\n"
                       "  calendar_month  calendar_today  todo_progress\n"
                       "  todo_list  euler  gyro  accel  imu_status  attitude\n"
                       "  weather_forecast\n\n");
    g_string_append(s, "Legacy *.layout templates are kept in place and are\n"
                       "imported as new .screen pages; the originals are never\n"
                       "modified.\n");
    gtk_text_buffer_set_text(buf, s->str, -1);
    g_string_free(s, TRUE);
}

static void refresh_all(App *a)
{
    refresh_pages(a);
    refresh_components(a);
    refresh_my_widgets(a);
    update_inspector(a);
    refresh_resources(a);
    preview_refresh(a);
}

static void selection_normalize(App *a)
{
    int count = a->doc.doc.count;
    for (int i = 0; i < SCREEN_MAX_WIDGETS; i++)
        if (i >= count)
            a->sel_marks[i] = 0;
    if (a->sel >= count)
        a->sel = -1;
    int first = -1;
    for (int i = 0; i < count; i++)
        if (a->sel_marks[i]) {
            first = i;
            break;
        }
    if (a->sel >= 0 && a->sel < count)
        a->sel_marks[a->sel] = 1;
    else
        a->sel = first;
}

static int selection_count(const App *a)
{
    int n = 0;
    for (int i = 0; i < a->doc.doc.count; i++)
        if (a->sel_marks[i])
            n++;
    return n;
}

static void selection_indices(const App *a, int *idx, int *n)
{
    int c = 0;
    for (int i = 0; i < a->doc.doc.count; i++)
        if (a->sel_marks[i])
            idx[c++] = i;
    if (c == 0 && a->sel >= 0 && a->sel < a->doc.doc.count)
        idx[c++] = a->sel;
    *n = c;
}

static void sync_component_selection(App *a)
{
    a->updating = 1;
    if (a->component_list) {
        GtkWidget *row = gtk_widget_get_first_child(a->component_list);
        while (row) {
            int i = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(row), "idx"));
            if (i == a->sel)
                gtk_list_box_select_row(GTK_LIST_BOX(a->component_list),
                                        GTK_LIST_BOX_ROW(row));
            row = gtk_widget_get_next_sibling(row);
        }
    }
    a->updating = 0;
}

static void set_sel(App *a, int idx)
{
    if (idx >= a->doc.doc.count || idx < 0)
        idx = -1;
    memset(a->sel_marks, 0, sizeof(a->sel_marks));
    a->sel = idx;
    if (idx >= 0)
        a->sel_marks[idx] = 1;
    a->edit_open = 0;
    sync_component_selection(a);
    update_inspector(a);
    gtk_widget_queue_draw(a->canvas);
}

/* Ctrl+click: add or remove one widget without discarding the others. */
static void set_sel_toggle(App *a, int idx)
{
    if (idx < 0 || idx >= a->doc.doc.count)
        return;
    if (a->sel_marks[idx]) {
        a->sel_marks[idx] = 0;
        if (a->sel == idx) {
            a->sel = -1;
            for (int i = 0; i < a->doc.doc.count; i++)
                if (a->sel_marks[i]) {
                    a->sel = i;
                    break;
                }
        }
    } else {
        a->sel_marks[idx] = 1;
        a->sel = idx;
    }
    a->edit_open = 0;
    sync_component_selection(a);
    update_inspector(a);
    gtk_widget_queue_draw(a->canvas);
}

static void select_all(App *a)
{
    memset(a->sel_marks, 0, sizeof(a->sel_marks));
    for (int i = 0; i < a->doc.doc.count; i++)
        a->sel_marks[i] = 1;
    if (a->doc.doc.count > 0)
        a->sel = a->doc.doc.count - 1;
    sync_component_selection(a);
    update_inspector(a);
    gtk_widget_queue_draw(a->canvas);
}

static void threshold_text(int v, char *buf, size_t n)
{
    if (v == SCREEN_NO_THRESHOLD)
        snprintf(buf, n, "-");
    else
        snprintf(buf, n, "%d", v);
}

static int threshold_parse(const char *s)
{
    if (!s || !s[0] || !strcmp(s, "-") || !g_ascii_strcasecmp(s, "off"))
        return SCREEN_NO_THRESHOLD;
    char *end = NULL;
    long v = strtol(s, &end, 10);
    if (end == s || *end)
        return SCREEN_NO_THRESHOLD;
    if (v < -1000000) v = -1000000;
    if (v > 1000000) v = 1000000;
    return (int)v;
}

/* The data-configuration entries commit on every keystroke and then rebuild
 * the Inspector from the model.  Rewriting the entry the user is typing in
 * moves its cursor back to the start, so a two-character value arrives in
 * reverse ("30" becomes "03", "no-temp" becomes "pmet-on").  Skip the widget
 * that emitted the current change; when the Inspector is rebuilt for any
 * other reason the entry is still left alone while it owns the keyboard
 * focus.  It is normalised the next time the Inspector is rebuilt from a
 * different widget. */
static void set_entry_text_from_model(GtkWidget *entry, const char *text,
                                      GtkWidget *skip)
{
    if (entry == skip || gtk_widget_has_focus(entry))
        return;
    gtk_editable_set_text(GTK_EDITABLE(entry), text ? text : "");
}

static void update_inspector_ex(App *a, GtkWidget *skip)
{
    if (!a->inspector_box)
        return;
    selection_normalize(a);
    if (a->sel < 0 || a->sel >= a->doc.doc.count) {
        gtk_widget_set_visible(a->inspector_box, FALSE);
        gtk_widget_set_visible(a->inspector_placeholder, TRUE);
        return;
    }
    gtk_widget_set_visible(a->inspector_placeholder, FALSE);
    gtk_widget_set_visible(a->inspector_box, TRUE);
    ScreenWidget *w = &a->doc.doc.widgets[a->sel];
    const ScreenWidgetSpec *spec = screen_widget_spec(w->type);
    char buf[128];
    snprintf(buf, sizeof(buf), "%s", screen_type_name(w->type));
    gtk_label_set_text(GTK_LABEL(a->insp_type), buf);
    gtk_label_set_text(GTK_LABEL(a->insp_id), w->id);
    gtk_label_set_text(GTK_LABEL(a->insp_hint),
                       spec ? spec->description : "");
    int nsel = selection_count(a);
    if (a->insp_multi) {
        char mb[96];
        snprintf(mb, sizeof(mb), "%d components selected · editing %s",
                 nsel, w->id);
        gtk_label_set_text(GTK_LABEL(a->insp_multi), mb);
        gtk_widget_set_visible(a->insp_multi, nsel > 1);
    }
    a->updating = 1;
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(a->spin_x), w->x);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(a->spin_y), w->y);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(a->spin_w), w->w);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(a->spin_h), w->h);
    gtk_switch_set_active(GTK_SWITCH(a->visible_switch), w->visible != 0);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(a->color_dd),
                               w->color >= 0 && w->color < SCREEN_COLOR_COUNT
                                   ? w->color
                                   : 0);
    gtk_editable_set_text(GTK_EDITABLE(a->binding_entry), w->binding);
    gtk_editable_set_text(GTK_EDITABLE(a->caption_entry), w->caption);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(a->source_dd),
                               w->source >= 0 && w->source < SCREEN_SOURCE_COUNT
                                   ? w->source
                                   : 0);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(a->refresh_spin),
                              w->refresh_s);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(a->precision_spin),
                              w->precision);
    set_entry_text_from_model(a->unit_entry, w->unit, skip);
    char tb[24];
    threshold_text(w->warn_at, tb, sizeof(tb));
    set_entry_text_from_model(a->warn_entry, tb, skip);
    threshold_text(w->error_at, tb, sizeof(tb));
    set_entry_text_from_model(a->error_entry, tb, skip);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(a->stale_spin), w->stale_s);
    set_entry_text_from_model(a->offline_entry, w->offline, skip);
    /* Only show the fields this widget type actually renders.  The registry
     * records that per type, so the Inspector can never drift from the
     * shared renderer's behaviour. */
    unsigned fields = spec ? spec->fields
                           : (SCREEN_FIELD_CAPTION | SCREEN_FIELD_BINDING |
                              SCREEN_FIELD_COLOR);
    int has_caption = (fields & SCREEN_FIELD_CAPTION) != 0;
    int has_binding = (fields & SCREEN_FIELD_BINDING) != 0;
    int has_color = (fields & SCREEN_FIELD_COLOR) != 0;
    int has_data = (fields & SCREEN_FIELD_DATA) != 0;
    gtk_widget_set_visible(a->caption_row, has_caption);
    gtk_widget_set_visible(a->binding_row, has_binding);
    gtk_widget_set_visible(a->color_row, has_color);
    gtk_widget_set_visible(a->data_cfg_box, has_data);
    gtk_widget_set_visible(a->content_label,
                           has_caption || has_binding || has_color);
    a->updating = 0;
}

static void update_inspector(App *a)
{
    update_inspector_ex(a, NULL);
}

/* --------------------------------------------------------------- dialogs */

typedef struct {
    App *a;
    void (*cb)(App *, const char *);
    GtkWidget *win, *entry;
} Prompt;

static void prompt_run(Prompt *p)
{
    const char *text = gtk_editable_get_text(GTK_EDITABLE(p->entry));
    if (p->cb && text && text[0])
        p->cb(p->a, text);
    gtk_window_destroy(GTK_WINDOW(p->win));
    g_free(p);
}

static void prompt_ok(GtkWidget *b, gpointer data)
{
    (void)b;
    prompt_run(data);
}

static void prompt_cancel(GtkWidget *b, gpointer data)
{
    (void)b;
    Prompt *p = data;
    gtk_window_destroy(GTK_WINDOW(p->win));
    g_free(p);
}

static void prompt_open(App *a, const char *title, const char *initial,
                        void (*cb)(App *, const char *))
{
    Prompt *p = g_new0(Prompt, 1);
    p->a = a;
    p->cb = cb;
    p->win = gtk_window_new();
    gtk_window_set_title(GTK_WINDOW(p->win), title);
    gtk_window_set_modal(GTK_WINDOW(p->win), TRUE);
    gtk_window_set_transient_for(GTK_WINDOW(p->win), GTK_WINDOW(a->window));
    gtk_window_set_default_size(GTK_WINDOW(p->win), 360, -1);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_start(box, 14);
    gtk_widget_set_margin_end(box, 14);
    gtk_widget_set_margin_top(box, 14);
    gtk_widget_set_margin_bottom(box, 14);
    p->entry = gtk_entry_new();
    if (initial)
        gtk_editable_set_text(GTK_EDITABLE(p->entry), initial);
    gtk_widget_set_hexpand(p->entry, TRUE);
    gtk_entry_set_activates_default(GTK_ENTRY(p->entry), TRUE);
    gtk_box_append(GTK_BOX(box), p->entry);
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_set_halign(row, GTK_ALIGN_END);
    GtkWidget *cancel = gtk_button_new_with_label("Cancel");
    GtkWidget *ok = gtk_button_new_with_label("OK");
    gtk_widget_add_css_class(ok, "suggested-action");
    gtk_box_append(GTK_BOX(row), cancel);
    gtk_box_append(GTK_BOX(row), ok);
    gtk_box_append(GTK_BOX(box), row);
    gtk_window_set_child(GTK_WINDOW(p->win), box);
    gtk_window_set_default_widget(GTK_WINDOW(p->win), ok);
    g_signal_connect(ok, "clicked", G_CALLBACK(prompt_ok), p);
    g_signal_connect(cancel, "clicked", G_CALLBACK(prompt_cancel), p);
    gtk_window_present(GTK_WINDOW(p->win));
}

/* --------------------------------------------------------- confirmations */

typedef struct {
    App *a;
    GtkWidget *win;
    void (*cb)(App *);
} Confirm;

static void confirm_yes(GtkButton *b, gpointer data)
{
    (void)b;
    Confirm *c = data;
    App *a = c->a;
    void (*cb)(App *) = c->cb;
    gtk_window_destroy(GTK_WINDOW(c->win));
    g_free(c);
    if (cb)
        cb(a);
}

static void confirm_no(GtkButton *b, gpointer data)
{
    (void)b;
    Confirm *c = data;
    gtk_window_destroy(GTK_WINDOW(c->win));
    g_free(c);
}

static void confirm_open(App *a, const char *title, const char *message,
                         const char *action, void (*cb)(App *))
{
    Confirm *c = g_new0(Confirm, 1);
    c->a = a;
    c->cb = cb;
    c->win = gtk_window_new();
    gtk_window_set_title(GTK_WINDOW(c->win), title);
    gtk_window_set_modal(GTK_WINDOW(c->win), TRUE);
    gtk_window_set_transient_for(GTK_WINDOW(c->win), GTK_WINDOW(a->window));
    gtk_window_set_default_size(GTK_WINDOW(c->win), 380, -1);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_widget_set_margin_start(box, 14);
    gtk_widget_set_margin_end(box, 14);
    gtk_widget_set_margin_top(box, 14);
    gtk_widget_set_margin_bottom(box, 14);
    gtk_box_append(GTK_BOX(box), label_new(message, NULL));
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_set_halign(row, GTK_ALIGN_END);
    GtkWidget *cancel = gtk_button_new_with_label("Cancel");
    GtkWidget *ok = gtk_button_new_with_label(action);
    gtk_widget_add_css_class(ok, "destructive-action");
    gtk_box_append(GTK_BOX(row), cancel);
    gtk_box_append(GTK_BOX(row), ok);
    gtk_box_append(GTK_BOX(box), row);
    gtk_window_set_child(GTK_WINDOW(c->win), box);
    /* Enter cancels: destructive actions must be a deliberate click. */
    gtk_window_set_default_widget(GTK_WINDOW(c->win), cancel);
    g_signal_connect(ok, "clicked", G_CALLBACK(confirm_yes), c);
    g_signal_connect(cancel, "clicked", G_CALLBACK(confirm_no), c);
    gtk_window_present(GTK_WINDOW(c->win));
}

/* --------------------------------------------------------- page actions */

static void new_page_cb(App *a, const char *name)
{
    if (studio_model_create(&a->doc, name) != 0) {
        problem(a, "Could not create page %s (name invalid or already used)",
                name);
        return;
    }
    refresh_all(a);
    log_line(a, "Created page %s", name);
}

static void copy_page_cb(App *a, const char *name)
{
    if (!a->doc.doc.name[0]) {
        problem(a, "Open a page before copying it");
        return;
    }
    if (studio_model_duplicate_page(&a->doc, a->doc.doc.name, name) != 0) {
        problem(a, "Could not copy page as %s", name);
        return;
    }
    refresh_pages(a);
    log_line(a, "Copied %s to %s", a->doc.doc.name, name);
}

static void rename_page_cb(App *a, const char *name)
{
    if (!a->doc.doc.name[0])
        return;
    char old[SCREEN_NAME_MAX];
    snprintf(old, sizeof(old), "%s", a->doc.doc.name);
    if (studio_model_rename_page(&a->doc, old, name) != 0) {
        problem(a, "Could not rename %s to %s", old, name);
        return;
    }
    refresh_all(a);
    log_line(a, "Renamed %s to %s", old, name);
}

static void delete_page_cb(App *a, const char *name)
{
    if (studio_model_delete_page(&a->doc, name) != 0) {
        problem(a, "Could not delete page %s", name);
        return;
    }
    refresh_pages(a);
    if (!a->doc.doc.name[0] && a->name_count > 0)
        load_page(a, a->names[0]);
    log_line(a, "Deleted %s (kept as a timestamped backup)", name);
}

/* Confirmation callback: the deleted page is the one that was open when the
 * dialog was raised, which the model still holds in doc.name. */
static void delete_page_now(App *a)
{
    if (!a->doc.doc.name[0])
        return;
    char name[SCREEN_NAME_MAX];
    snprintf(name, sizeof(name), "%s", a->doc.doc.name);
    delete_page_cb(a, name);
}

static void page_new(GtkButton *b, gpointer data)
{
    (void)b;
    prompt_open(data, "New screen page", "page1", new_page_cb);
}

static void page_copy(GtkButton *b, gpointer data)
{
    (void)b;
    App *a = data;
    if (!a->doc.doc.name[0])
        return;
    char suggested[SCREEN_NAME_MAX + 8];
    snprintf(suggested, sizeof(suggested), "%s_copy", a->doc.doc.name);
    prompt_open(a, "Copy screen page", suggested, copy_page_cb);
}

static void page_rename(GtkButton *b, gpointer data)
{
    (void)b;
    App *a = data;
    if (!a->doc.doc.name[0])
        return;
    prompt_open(a, "Rename screen page", a->doc.doc.name, rename_page_cb);
}

static void page_delete(GtkButton *b, gpointer data)
{
    (void)b;
    App *a = data;
    if (!a->doc.doc.name[0])
        return;
    char msg[320];
    snprintf(msg, sizeof(msg),
             "Delete screen page “%s”?\n\n"
             "The page is moved to a timestamped backup next to the other "
             "pages, so it can be restored from there.",
             a->doc.doc.name);
    confirm_open(a, "Delete screen page", msg, "Delete", delete_page_now);
}

static void import_name_cb(App *a, const char *name)
{
    char warnings[512] = "";
    if (studio_model_import_legacy(&a->doc, name, a->import_path, warnings,
                                   sizeof(warnings)) != 0) {
        problem(a, "Could not import %s as %s", a->import_path, name);
        return;
    }
    refresh_all(a);
    log_line(a, "Imported legacy layout %s as page %s", a->import_path, name);
    if (warnings[0]) {
        log_line(a, "Import warnings: %s", warnings);
        if (a->problems_view) {
            GtkTextBuffer *buf =
                gtk_text_view_get_buffer(GTK_TEXT_VIEW(a->problems_view));
            GtkTextIter end;
            gtk_text_buffer_get_end_iter(buf, &end);
            char wtext[600];
            snprintf(wtext, sizeof(wtext),
                     "Import of %s:\n  %s\n", a->import_path, warnings);
            gtk_text_buffer_insert(buf, &end, wtext, -1);
        }
    }
}

static void import_response(GtkNativeDialog *dlg, int response, gpointer data)
{
    App *a = data;
    if (response == GTK_RESPONSE_ACCEPT) {
        GFile *f = gtk_file_chooser_get_file(GTK_FILE_CHOOSER(dlg));
        char *path = f ? g_file_get_path(f) : NULL;
        if (path) {
            snprintf(a->import_path, sizeof(a->import_path), "%s", path);
            char base[STUDIO_NAME_MAX];
            const char *bn = strrchr(path, '/');
            bn = bn ? bn + 1 : path;
            snprintf(base, sizeof(base), "%s", bn);
            char *dot = strrchr(base, '.');
            if (dot)
                *dot = 0;
            for (char *p = base; *p; p++) {
                if (*p >= 'A' && *p <= 'Z')
                    *p = (char)(*p - 'A' + 'a');
                if (!((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') ||
                      *p == '_' || *p == '-'))
                    *p = '_';
            }
            if (!base[0])
                snprintf(base, sizeof(base), "imported");
            prompt_open(a, "Import legacy layout as page", base,
                        import_name_cb);
        }
        g_free(path);
        if (f)
            g_object_unref(f);
    }
    g_object_unref(dlg);
}

static void import_clicked(GtkButton *b, gpointer data)
{
    (void)b;
    App *a = data;
    GtkFileChooserNative *dlg = gtk_file_chooser_native_new(
        "Import legacy .layout (read only)", GTK_WINDOW(a->window),
        GTK_FILE_CHOOSER_ACTION_OPEN, "Import", "Cancel");
    GtkFileFilter *filter = gtk_file_filter_new();
    gtk_file_filter_set_name(filter, "Legacy layouts (*.layout)");
    gtk_file_filter_add_pattern(filter, "*.layout");
    gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(dlg), filter);
    GtkFileFilter *all = gtk_file_filter_new();
    gtk_file_filter_set_name(all, "All files");
    gtk_file_filter_add_pattern(all, "*");
    gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(dlg), all);
    g_signal_connect(dlg, "response", G_CALLBACK(import_response), a);
    gtk_native_dialog_show(GTK_NATIVE_DIALOG(dlg));
}

static void page_selected(GtkListBox *lb, GtkListBoxRow *row, gpointer data)
{
    (void)lb;
    App *a = data;
    if (a->updating || !row)
        return;
    const char *name = g_object_get_data(G_OBJECT(row), "name");
    if (!name || !strcmp(name, a->doc.doc.name))
        return;
    load_page(a, name);
}

/* ------------------------------------------------------- widget actions */

/* Insert one component at a panel-space position.  A click adds at 8,8; a
 * drop adds centred on the pointer.  Both paths share the registry default
 * size and the same clamping, so the result never starts clipped. */
static int add_widget_at(App *a, int type, int x, int y)
{
    if (!a->doc.doc.name[0]) {
        problem(a, "Create or open a page first");
        return -1;
    }
    const ScreenWidgetSpec *spec = screen_widget_spec(type);
    int dw = spec ? spec->def_w : 126;
    int dh = spec ? spec->def_h : screen_type_min_height(type);
    if (dh < screen_type_min_height(type))
        dh = screen_type_min_height(type);
    if (dw > WIDGET_W)
        dw = WIDGET_W;
    if (dh > WIDGET_H)
        dh = WIDGET_H;
    if (x < 0)
        x = 0;
    if (y < 0)
        y = 0;
    if (x + dw > WIDGET_W)
        x = WIDGET_W - dw;
    if (y + dh > WIDGET_H)
        y = WIDGET_H - dh;
    begin_edit(a);
    int idx = studio_model_add_widget(&a->doc, type, x, y, dw, dh);
    if (idx < 0) {
        problem(a, "Could not add component (limit %d or no page)",
                SCREEN_MAX_WIDGETS);
        return -1;
    }
    end_edit(a);
    refresh_components(a);
    set_sel(a, idx);
    preview_refresh(a);
    log_line(a, "Added %s %s at %d,%d", a->doc.doc.widgets[idx].id,
             screen_type_name(type), x, y);
    return idx;
}

static void add_widget(GtkButton *b, gpointer data)
{
    App *a = data;
    int type = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "type"));
    add_widget_at(a, type, 8, 8);
}

static void delete_widget(GtkButton *b, gpointer data)
{
    (void)b;
    App *a = data;
    int idx[SCREEN_MAX_WIDGETS], n = 0;
    selection_indices(a, idx, &n);
    if (n == 0)
        return;
    begin_edit(a);
    char first[SCREEN_ID_MAX];
    snprintf(first, sizeof(first), "%s", a->doc.doc.widgets[idx[0]].id);
    for (int k = n - 1; k >= 0; k--)
        studio_model_remove_widget(&a->doc, idx[k]);
    end_edit(a);
    set_sel(a, -1);
    refresh_components(a);
    preview_refresh(a);
    if (n == 1)
        log_line(a, "Deleted component %s", first);
    else
        log_line(a, "Deleted %d components", n);
}

static void copy_selected(App *a)
{
    int idx[SCREEN_MAX_WIDGETS], n = 0;
    selection_indices(a, idx, &n);
    if (n == 0)
        return;
    a->clip_count = 0;
    for (int k = 0; k < n && a->clip_count < SCREEN_MAX_WIDGETS; k++)
        a->clip[a->clip_count++] = a->doc.doc.widgets[idx[k]];
    status_note(a, "Copied %d component%s — Ctrl+V to paste",
                n, n == 1 ? "" : "s");
    log_line(a, "Copied %d component%s", n, n == 1 ? "" : "s");
}

static void paste_clipboard(App *a)
{
    if (a->clip_count <= 0) {
        problem(a, "Nothing to paste — copy a component first (Ctrl+C)");
        return;
    }
    if (a->doc.doc.count >= SCREEN_MAX_WIDGETS) {
        problem(a, "Cannot paste: the page already has %d components",
                SCREEN_MAX_WIDGETS);
        return;
    }
    begin_edit(a);
    memset(a->sel_marks, 0, sizeof(a->sel_marks));
    int last = -1, pasted = 0;
    for (int i = 0; i < a->clip_count; i++) {
        int idx = studio_model_add_widget_copy(&a->doc, &a->clip[i], 4, 4);
        if (idx < 0)
            break;
        a->sel_marks[idx] = 1;
        last = idx;
        pasted++;
    }
    end_edit(a);
    if (pasted == 0) {
        problem(a, "Could not paste the clipboard");
        return;
    }
    a->sel = last;
    refresh_components(a);
    sync_component_selection(a);
    update_inspector(a);
    gtk_widget_queue_draw(a->canvas);
    preview_refresh(a);
    log_line(a, "Pasted %d component%s", pasted, pasted == 1 ? "" : "s");
}

static void duplicate_widget(GtkButton *b, gpointer data)
{
    (void)b;
    App *a = data;
    if (a->sel < 0)
        return;
    begin_edit(a);
    int idx = studio_model_duplicate_widget(&a->doc, a->sel);
    end_edit(a);
    if (idx < 0) {
        problem(a, "Could not duplicate component");
        return;
    }
    refresh_components(a);
    set_sel(a, idx);
    preview_refresh(a);
    log_line(a, "Duplicated component as %s", a->doc.doc.widgets[idx].id);
}

/* --------------------------------------------------- user widgets (store) */

static void refresh_my_widgets(App *a)
{
    if (!a->my_widget_list)
        return;
    GtkWidget *child;
    while ((child = gtk_widget_get_first_child(a->my_widget_list)))
        gtk_list_box_remove(GTK_LIST_BOX(a->my_widget_list), child);
    static char names[64][SCREEN_NAME_MAX];
    static int versions[64];
    int n = studio_widgets_list(a->widgets_dir, names, versions, 64);
    if (n <= 0) {
        GtkWidget *l = label_new("None saved yet", "dim");
        GtkWidget *row = gtk_list_box_row_new();
        gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), l);
        gtk_list_box_row_set_selectable(GTK_LIST_BOX_ROW(row), FALSE);
        gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), FALSE);
        gtk_list_box_append(GTK_LIST_BOX(a->my_widget_list), row);
        return;
    }
    for (int i = 0; i < n; i++) {
        char text[64];
        snprintf(text, sizeof(text), "%s  ·  v%d", names[i], versions[i]);
        GtkWidget *row = gtk_list_box_row_new();
        gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row),
                                   label_new(text, NULL));
        g_object_set_data_full(G_OBJECT(row), "name", g_strdup(names[i]),
                               g_free);
        gtk_list_box_append(GTK_LIST_BOX(a->my_widget_list), row);
    }
}

static void insert_my_widget(App *a, const char *name)
{
    if (!name)
        return;
    if (!a->doc.doc.name[0]) {
        problem(a, "Create or open a page first");
        return;
    }
    StudioWidget sw;
    char err[160];
    if (studio_widgets_load(a->widgets_dir, name, &sw, err, sizeof(err)) != 0) {
        problem(a, "Could not load widget %s: %s", name, err);
        return;
    }
    begin_edit(a);
    int idx = studio_model_add_widget(&a->doc, sw.widget.type, sw.widget.x,
                                      sw.widget.y, sw.widget.w, sw.widget.h);
    if (idx < 0) {
        end_edit(a);
        problem(a, "Could not insert widget (limit %d or no page)",
                SCREEN_MAX_WIDGETS);
        return;
    }
    ScreenWidget *w = &a->doc.doc.widgets[idx];
    snprintf(w->caption, sizeof(w->caption), "%s", sw.widget.caption);
    snprintf(w->binding, sizeof(w->binding), "%s", sw.widget.binding);
    w->color = sw.widget.color;
    w->visible = sw.widget.visible;
    a->doc.dirty = 1;
    end_edit(a);
    refresh_components(a);
    set_sel(a, idx);
    preview_refresh(a);
    log_line(a, "Inserted My Widget %s v%d as %s", name, sw.version, w->id);
}

static void my_widget_activated(GtkListBox *lb, GtkListBoxRow *row,
                                gpointer data)
{
    (void)lb;
    App *a = data;
    if (!row || a->updating)
        return;
    insert_my_widget(a, g_object_get_data(G_OBJECT(row), "name"));
}

static void my_widget_insert_clicked(GtkButton *b, gpointer data)
{
    (void)b;
    App *a = data;
    GtkListBoxRow *row =
        gtk_list_box_get_selected_row(GTK_LIST_BOX(a->my_widget_list));
    if (!row) {
        problem(a, "Select a My Widget to insert");
        return;
    }
    insert_my_widget(a, g_object_get_data(G_OBJECT(row), "name"));
}

static void save_widget_cb(App *a, const char *name)
{
    if (a->sel < 0 || a->sel >= a->doc.doc.count) {
        problem(a, "Select a component to save as a widget");
        return;
    }
    int version = 0;
    char err[160];
    if (studio_widgets_save(a->widgets_dir, name,
                            &a->doc.doc.widgets[a->sel], &version, err,
                            sizeof(err)) != 0) {
        problem(a, "Could not save My Widget: %s", err);
        return;
    }
    refresh_my_widgets(a);
    log_line(a, "Saved %s as My Widget %s v%d",
             a->doc.doc.widgets[a->sel].id, name, version);
}

static void save_widget_clicked(GtkButton *b, gpointer data)
{
    (void)b;
    App *a = data;
    if (a->sel < 0) {
        problem(a, "Select a component to save as a widget");
        return;
    }
    prompt_open(a, "Save as My Widget", "", save_widget_cb);
}

static void component_selected(GtkListBox *lb, GtkListBoxRow *row,
                               gpointer data)
{
    (void)lb;
    App *a = data;
    if (a->updating || !row)
        return;
    int idx = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(row), "idx"));
    set_sel(a, idx);
}

static void rect_changed(GtkSpinButton *spin, gpointer data)
{
    (void)spin;
    App *a = data;
    if (a->updating || a->sel < 0)
        return;
    int x = (int)gtk_spin_button_get_value(GTK_SPIN_BUTTON(a->spin_x));
    int y = (int)gtk_spin_button_get_value(GTK_SPIN_BUTTON(a->spin_y));
    int w = (int)gtk_spin_button_get_value(GTK_SPIN_BUTTON(a->spin_w));
    int h = (int)gtk_spin_button_get_value(GTK_SPIN_BUTTON(a->spin_h));
    if (!a->edit_open)
        begin_edit(a);
    studio_model_set_rect(&a->doc, a->sel, x, y, w, h);
    update_inspector(a);
    refresh_components(a);
    preview_refresh(a);
}

static void visible_changed(GObject *obj, GParamSpec *ps, gpointer data)
{
    (void)obj;
    (void)ps;
    App *a = data;
    if (a->updating || a->sel < 0)
        return;
    begin_edit(a);
    a->doc.doc.widgets[a->sel].visible =
        gtk_switch_get_active(GTK_SWITCH(a->visible_switch)) ? 1 : 0;
    a->doc.dirty = 1;
    end_edit(a);
    refresh_components(a);
    preview_refresh(a);
}

static void color_changed(GObject *obj, GParamSpec *ps, gpointer data)
{
    (void)obj;
    (void)ps;
    App *a = data;
    if (a->updating || a->sel < 0)
        return;
    int c = (int)gtk_drop_down_get_selected(GTK_DROP_DOWN(a->color_dd));
    begin_edit(a);
    a->doc.doc.widgets[a->sel].color = c;
    a->doc.dirty = 1;
    end_edit(a);
    preview_refresh(a);
}

static void binding_changed(GtkEditable *e, gpointer data)
{
    App *a = data;
    if (a->updating || a->sel < 0)
        return;
    const char *v = gtk_editable_get_text(e);
    begin_edit(a);
    snprintf(a->doc.doc.widgets[a->sel].binding,
             sizeof(a->doc.doc.widgets[a->sel].binding), "%s", v);
    a->doc.dirty = 1;
    end_edit(a);
    preview_refresh(a);
}

static void caption_changed(GtkEditable *e, gpointer data)
{
    App *a = data;
    if (a->updating || a->sel < 0)
        return;
    const char *v = gtk_editable_get_text(e);
    begin_edit(a);
    snprintf(a->doc.doc.widgets[a->sel].caption,
             sizeof(a->doc.doc.widgets[a->sel].caption), "%s", v);
    a->doc.dirty = 1;
    end_edit(a);
    refresh_components(a);
    preview_refresh(a);
}

/* All E4 data controls share one commit function: read the six fields
 * together so a source change can fill a default binding without a second
 * undo step. */
static void data_cfg_changed(GObject *obj, gpointer data)
{
    (void)obj;
    App *a = data;
    if (a->updating || a->sel < 0 || a->sel >= a->doc.doc.count)
        return;
    ScreenWidget *w = &a->doc.doc.widgets[a->sel];
    int source = (int)gtk_drop_down_get_selected(GTK_DROP_DOWN(a->source_dd));
    int refresh = (int)gtk_spin_button_get_value(GTK_SPIN_BUTTON(a->refresh_spin));
    int precision =
        (int)gtk_spin_button_get_value(GTK_SPIN_BUTTON(a->precision_spin));
    int stale = (int)gtk_spin_button_get_value(GTK_SPIN_BUTTON(a->stale_spin));
    const char *unit = gtk_editable_get_text(GTK_EDITABLE(a->unit_entry));
    const char *warn = gtk_editable_get_text(GTK_EDITABLE(a->warn_entry));
    const char *error = gtk_editable_get_text(GTK_EDITABLE(a->error_entry));
    const char *offline =
        gtk_editable_get_text(GTK_EDITABLE(a->offline_entry));
    if (source < 0 || source >= SCREEN_SOURCE_COUNT)
        source = SCREEN_SOURCE_AUTO;
    begin_edit(a);
    w->source = source;
    w->refresh_s = refresh;
    w->precision = precision;
    w->stale_s = stale;
    snprintf(w->unit, sizeof(w->unit), "%s", unit ? unit : "");
    snprintf(w->offline, sizeof(w->offline), "%s", offline ? offline : "");
    w->warn_at = threshold_parse(warn);
    w->error_at = threshold_parse(error);
    /* Choosing a domain when no exact field is named supplies that
     * domain's natural binding; an explicit binding is never overwritten. */
    if (source != SCREEN_SOURCE_AUTO && !w->binding[0]) {
        snprintf(w->binding, sizeof(w->binding), "%s",
                 screen_source_binding(source));
        a->updating = 1;
        gtk_editable_set_text(GTK_EDITABLE(a->binding_entry), w->binding);
        a->updating = 0;
    }
    a->doc.dirty = 1;
    end_edit(a);
    update_inspector_ex(a, GTK_WIDGET(obj));
    preview_refresh(a);
}

static void raise_widget(GtkButton *b, gpointer data)
{
    (void)b;
    App *a = data;
    if (a->sel < 0)
        return;
    begin_edit(a);
    studio_model_raise(&a->doc, a->sel);
    end_edit(a);
    refresh_components(a);
    preview_refresh(a);
}

static void lower_widget(GtkButton *b, gpointer data)
{
    (void)b;
    App *a = data;
    if (a->sel < 0)
        return;
    begin_edit(a);
    studio_model_lower(&a->doc, a->sel);
    end_edit(a);
    refresh_components(a);
    preview_refresh(a);
}

/* ---------------------------------------------------------------- canvas */

static void canvas_geometry(App *a, int w, int h, double *scale, double *ox,
                            double *oy)
{
    double margin = 42.0;
    double fit = (w - margin * 2) / WIDGET_W;
    double fith = (h - margin * 2) / WIDGET_H;
    if (fith < fit)
        fit = fith;
    if (fit < 0.3)
        fit = 0.3;
    double z = (double)a->zoom_pct / 100.0;
    *scale = fit * z;
    /* Centred panel, then the user's pan.  The pan is applied after the fit
     * so a resized window still keeps the panel visible and does not make
     * the panel "run away" on its own. */
    *ox = (w - WIDGET_W * *scale) / 2.0 + a->pan_x;
    *oy = (h - WIDGET_H * *scale) / 2.0 + a->pan_y;
}

static void canvas_reset_view(App *a)
{
    a->zoom_pct = 100;
    a->pan_x = 0;
    a->pan_y = 0;
    if (a->zoom_label)
        gtk_label_set_text(GTK_LABEL(a->zoom_label), "Zoom 100%");
    if (a->canvas)
        gtk_widget_queue_draw(a->canvas);
}

static void canvas_pan_by(App *a, double dx, double dy)
{
    /* Keep the translation bounded so the panel can never be pushed so far
     * away that the user has no reference point to drag it back. */
    a->pan_x += dx;
    a->pan_y += dy;
    if (a->pan_x > 4000) a->pan_x = 4000;
    if (a->pan_x < -4000) a->pan_x = -4000;
    if (a->pan_y > 4000) a->pan_y = 4000;
    if (a->pan_y < -4000) a->pan_y = -4000;
    gtk_widget_queue_draw(a->canvas);
}

static void map_logical(const App *a, double ox, double oy, double scale,
                        double lx, double ly, double *sx, double *sy)
{
    (void)a;
    /* The editor canvas always stays upright.  Rotation is a property of the
     * physical panel, not of the page the user is editing. */
    *sx = ox + lx * scale;
    *sy = oy + ly * scale;
}

static int hit_handle(App *a, double mx, double my, double ox, double oy,
                      double scale)
{
    if (a->sel < 0 || a->sel >= a->doc.doc.count)
        return -1;
    const ScreenWidget *w = &a->doc.doc.widgets[a->sel];
    double hx[8] = { w->x, w->x + w->w / 2.0, w->x + w->w, w->x + w->w,
                     w->x + w->w, w->x + w->w / 2.0, w->x, w->x };
    double hy[8] = { w->y, w->y, w->y, w->y + w->h / 2.0,
                     w->y + w->h, w->y + w->h, w->y + w->h,
                     w->y + w->h / 2.0 };
    for (int i = 0; i < 8; i++) {
        double sx, sy;
        map_logical(a, ox, oy, scale, hx[i], hy[i], &sx, &sy);
        if (mx >= sx - 7 && mx <= sx + 7 && my >= sy - 7 && my <= sy + 7)
            return i;
    }
    return -1;
}

static int hit_widget(App *a, double lx, double ly)
{
    int best = -1, bestz = -100000;
    for (int i = 0; i < a->doc.doc.count; i++) {
        const ScreenWidget *w = &a->doc.doc.widgets[i];
        if (!w->visible)
            continue;
        if (lx >= w->x && lx <= w->x + w->w && ly >= w->y &&
            ly <= w->y + w->h && w->z > bestz) {
            best = i;
            bestz = w->z;
        }
    }
    return best;
}

static void to_logical(App *a, double mx, double my, double ox, double oy,
                       double scale, int *lx, int *ly)
{
    (void)a;
    double x = (mx - ox) / scale;
    double y = (my - oy) / scale;
    *lx = (int)(x + 0.5);
    *ly = (int)(y + 0.5);
}

/* ---------------------------------------------------- palette drag & drop */

#define PALETTE_DRAG_PREFIX "echo-widget:"

static GdkContentProvider *palette_drag_prepare(GtkDragSource *src,
                                                double x, double y,
                                                gpointer data)
{
    (void)src;
    (void)x;
    (void)y;
    const ScreenWidgetSpec *spec = data;
    if (!spec)
        return NULL;
    char payload[48];
    snprintf(payload, sizeof(payload), PALETTE_DRAG_PREFIX "%d", spec->type);
    return gdk_content_provider_new_typed(G_TYPE_STRING, payload);
}

static gboolean canvas_drop(GtkDropTarget *target, const GValue *value,
                            double x, double y, gpointer data)
{
    (void)target;
    App *a = data;
    a->drop_hover = 0;
    gtk_widget_queue_draw(a->canvas);
    if (!G_VALUE_HOLDS_STRING(value))
        return FALSE;
    const char *payload = g_value_get_string(value);
    if (!payload || strncmp(payload, PALETTE_DRAG_PREFIX,
                            strlen(PALETTE_DRAG_PREFIX)))
        return FALSE;
    int type = atoi(payload + strlen(PALETTE_DRAG_PREFIX));
    int w = gtk_widget_get_width(a->canvas);
    int h = gtk_widget_get_height(a->canvas);
    double scale, ox, oy;
    canvas_geometry(a, w, h, &scale, &ox, &oy);
    int lx, ly;
    to_logical(a, x, y, ox, oy, scale, &lx, &ly);
    const ScreenWidgetSpec *spec = screen_widget_spec(type);
    if (!spec)
        return FALSE;
    /* Place the dropped item centred on the pointer, then clamp so it lands
     * fully inside the 142x428 panel. */
    return add_widget_at(a, type, lx - spec->def_w / 2,
                         ly - spec->def_h / 2) >= 0;
}

static gboolean canvas_drop_enter(GtkDropTarget *target, double x, double y,
                                  gpointer data)
{
    (void)target;
    (void)x;
    (void)y;
    App *a = data;
    a->drop_hover = 1;
    gtk_widget_queue_draw(a->canvas);
    return TRUE;
}

static void canvas_drop_leave(GtkDropTarget *target, gpointer data)
{
    (void)target;
    App *a = data;
    a->drop_hover = 0;
    gtk_widget_queue_draw(a->canvas);
}

static void draw_canvas(GtkDrawingArea *area, cairo_t *cr, int width,
                        int height, gpointer data)
{
    (void)area;
    App *a = data;
    double scale, ox, oy;
    canvas_geometry(a, width, height, &scale, &ox, &oy);

    if (a->studio_dark)
        cairo_set_source_rgb(cr, 0.027, 0.039, 0.055);
    else
        cairo_set_source_rgb(cr, 0.875, 0.898, 0.922);
    cairo_paint(cr);

    double dw = WIDGET_W * scale, dh = WIDGET_H * scale;
    double radius = 10.0;
    /* shadow */
    cairo_set_source_rgba(cr, 0, 0, 0, 0.30);
    cairo_rectangle(cr, ox - 5, oy - 5, dw + 10, dh + 10);
    cairo_fill(cr);
    cairo_set_source_rgb(cr, a->studio_dark ? 0.12 : 0.16,
                         a->studio_dark ? 0.14 : 0.18,
                         a->studio_dark ? 0.16 : 0.20);
    cairo_new_sub_path(cr);
    cairo_arc(cr, ox + dw - radius, oy + radius, radius, -G_PI / 2, 0);
    cairo_arc(cr, ox + dw - radius, oy + dh - radius, radius, 0, G_PI / 2);
    cairo_arc(cr, ox + radius, oy + dh - radius, radius, G_PI / 2, G_PI);
    cairo_arc(cr, ox + radius, oy + radius, radius, G_PI, 3 * G_PI / 2);
    cairo_close_path(cr);
    cairo_fill(cr);

    if (a->preview) {
        const uint8_t *px = studio_preview_pixels(a->preview);
        if (px) {
            cairo_surface_t *s = cairo_image_surface_create_for_data(
                (unsigned char *)px, CAIRO_FORMAT_ARGB32, WIDGET_W, WIDGET_H,
                WIDGET_W * 4);
            cairo_save(cr);
            cairo_rectangle(cr, ox, oy, dw, dh);
            cairo_clip(cr);
            cairo_translate(cr, ox, oy);
            cairo_scale(cr, scale, scale);
            /* The preview never flips: it shows the page in its logical
             * orientation even when the physical panel is rotated. */
            cairo_set_source_surface(cr, s, 0, 0);
            cairo_paint(cr);
            cairo_restore(cr);
            cairo_surface_destroy(s);
        }
    }

    /* Grid and alignment guides are overlay-only: they are drawn from the
     * logical coordinate system and never modify a stored widget rectangle. */
    if (a->grid_on && scale > 0.2) {
        cairo_save(cr);
        cairo_set_line_width(cr, 1.0);
        for (int gx = 10; gx < WIDGET_W; gx += 10) {
            double sx, sy;
            map_logical(a, ox, oy, scale, gx, 0, &sx, &sy);
            int major = (gx % 50) == 0;
            cairo_set_source_rgba(cr, 0.55, 0.72, 0.90,
                                  major ? 0.22 : 0.10);
            cairo_move_to(cr, sx, oy);
            cairo_line_to(cr, sx, oy + dh);
            cairo_stroke(cr);
        }
        for (int gy = 10; gy < WIDGET_H; gy += 10) {
            double sx, sy;
            map_logical(a, ox, oy, scale, 0, gy, &sx, &sy);
            int major = (gy % 50) == 0;
            cairo_set_source_rgba(cr, 0.55, 0.72, 0.90,
                                  major ? 0.22 : 0.10);
            cairo_move_to(cr, ox, sy);
            cairo_line_to(cr, ox + dw, sy);
            cairo_stroke(cr);
        }
        /* Centre lines and live alignment guides for the primary widget. */
        cairo_set_source_rgba(cr, 0.85, 0.45, 0.90, 0.45);
        double cx0, cy0, cx1, cy1;
        map_logical(a, ox, oy, scale, WIDGET_W / 2.0, 0, &cx0, &cy0);
        map_logical(a, ox, oy, scale, WIDGET_W / 2.0, WIDGET_H, &cx1, &cy1);
        cairo_move_to(cr, cx0, cy0);
        cairo_line_to(cr, cx1, cy1);
        map_logical(a, ox, oy, scale, 0, WIDGET_H / 2.0, &cx0, &cy0);
        map_logical(a, ox, oy, scale, WIDGET_W, WIDGET_H / 2.0, &cx1, &cy1);
        cairo_move_to(cr, cx0, cy0);
        cairo_line_to(cr, cx1, cy1);
        cairo_stroke(cr);
        if (a->sel >= 0 && a->sel < a->doc.doc.count) {
            const ScreenWidget *w = &a->doc.doc.widgets[a->sel];
            double vx[3] = { w->x, w->x + w->w / 2.0, w->x + w->w };
            double vy[3] = { w->y, w->y + w->h / 2.0, w->y + w->h };
            int found_x = -1, found_y = -1;
            for (int j = 0; j < a->doc.doc.count && found_x < 0; j++) {
                if (j == a->sel || !a->doc.doc.widgets[j].visible)
                    continue;
                const ScreenWidget *o = &a->doc.doc.widgets[j];
                double oxs[3] = { o->x, o->x + o->w / 2.0, o->x + o->w };
                for (int p = 0; p < 3 && found_x < 0; p++)
                    for (int q = 0; q < 3 && found_x < 0; q++)
                        if (fabs(vx[p] - oxs[q]) < 1.5)
                            found_x = (int)(oxs[q] + 0.5);
            }
            for (int j = 0; j < a->doc.doc.count && found_y < 0; j++) {
                if (j == a->sel || !a->doc.doc.widgets[j].visible)
                    continue;
                const ScreenWidget *o = &a->doc.doc.widgets[j];
                double oys[3] = { o->y, o->y + o->h / 2.0, o->y + o->h };
                for (int p = 0; p < 3 && found_y < 0; p++)
                    for (int q = 0; q < 3 && found_y < 0; q++)
                        if (fabs(vy[p] - oys[q]) < 1.5)
                            found_y = (int)(oys[q] + 0.5);
            }
            cairo_set_source_rgba(cr, 0.95, 0.35, 0.75, 0.85);
            if (found_x >= 0) {
                double sx, sy;
                map_logical(a, ox, oy, scale, found_x, 0, &sx, &sy);
                cairo_move_to(cr, sx, oy);
                cairo_line_to(cr, sx, oy + dh);
                cairo_stroke(cr);
            }
            if (found_y >= 0) {
                double sx, sy;
                map_logical(a, ox, oy, scale, 0, found_y, &sx, &sy);
                cairo_move_to(cr, ox, sy);
                cairo_line_to(cr, ox + dw, sy);
                cairo_stroke(cr);
            }
        }
        cairo_restore(cr);
    }

    /* Panel outline and safe area: the NV3007 bezel clips the outermost
     * pixels, so show the 2 px margin every design should stay inside.
     * These guides are pure overlay and never change widget coordinates. */
    cairo_set_line_width(cr, 1.0);
    cairo_set_source_rgba(cr, 0.55, 0.75, 1.0, 0.55);
    cairo_rectangle(cr, ox + 0.5, oy + 0.5, dw - 1, dh - 1);
    cairo_stroke(cr);
    double inset = SAFE_MARGIN * scale;
    double dashes[2] = { 4.0, 4.0 };
    cairo_set_dash(cr, dashes, 2, 0);
    cairo_set_source_rgba(cr, 0.95, 0.65, 0.2, 0.8);
    cairo_rectangle(cr, ox + inset, oy + inset, dw - 2 * inset,
                    dh - 2 * inset);
    cairo_stroke(cr);
    cairo_set_dash(cr, NULL, 0, 0);

    if (a->drop_hover) {
        cairo_set_line_width(cr, 2.0);
        cairo_set_source_rgba(cr, 0.30, 0.78, 0.52, 0.95);
        cairo_rectangle(cr, ox + 1, oy + 1, dw - 2, dh - 2);
        cairo_stroke(cr);
    }

    /* Secondary members of a multi-selection get a thin outline; only the
     * primary carries resize handles. */
    for (int i = 0; i < a->doc.doc.count; i++) {
        if (!a->sel_marks[i] || i == a->sel)
            continue;
        const ScreenWidget *m = &a->doc.doc.widgets[i];
        double mx0, my0, mx1, my1;
        map_logical(a, ox, oy, scale, m->x, m->y, &mx0, &my0);
        map_logical(a, ox, oy, scale, m->x + m->w, m->y + m->h, &mx1,
                    &my1);
        cairo_set_line_width(cr, 1.0);
        cairo_set_source_rgba(cr, 0.29, 0.66, 1.0, 0.60);
        cairo_rectangle(cr, mx0, my0, mx1 - mx0, my1 - my0);
        cairo_stroke(cr);
    }

    /* selection frame and handles */
    if (a->sel >= 0 && a->sel < a->doc.doc.count) {
        const ScreenWidget *w = &a->doc.doc.widgets[a->sel];
        double cx[4] = { w->x, w->x + w->w, w->x + w->w, w->x };
        double cy[4] = { w->y, w->y, w->y + w->h, w->y + w->h };
        cairo_set_line_width(cr, 1.5);
        cairo_set_source_rgba(cr, 0.29, 0.66, 1.0, 0.95);
        for (int i = 0; i < 4; i++) {
            double x0, y0, x1, y1;
            map_logical(a, ox, oy, scale, cx[i], cy[i], &x0, &y0);
            map_logical(a, ox, oy, scale, cx[(i + 1) % 4], cy[(i + 1) % 4],
                        &x1, &y1);
            if (i == 0)
                cairo_move_to(cr, x0, y0);
            cairo_line_to(cr, x1, y1);
        }
        cairo_close_path(cr);
        cairo_stroke(cr);
        double hx[8] = { w->x, w->x + w->w / 2.0, w->x + w->w, w->x + w->w,
                         w->x + w->w, w->x + w->w / 2.0, w->x, w->x };
        double hy[8] = { w->y, w->y, w->y, w->y + w->h / 2.0,
                         w->y + w->h, w->y + w->h, w->y + w->h,
                         w->y + w->h / 2.0 };
        for (int i = 0; i < 8; i++) {
            double sx, sy;
            map_logical(a, ox, oy, scale, hx[i], hy[i], &sx, &sy);
            cairo_set_source_rgb(cr, 1, 1, 1);
            cairo_rectangle(cr, sx - 3.5, sy - 3.5, 7, 7);
            cairo_fill(cr);
            cairo_set_source_rgb(cr, 0.16, 0.47, 0.85);
            cairo_rectangle(cr, sx - 3.5, sy - 3.5, 7, 7);
            cairo_stroke(cr);
        }
    }
}

static void drag_update(App *a, double mx, double my)
{
    int w, h;
    w = gtk_widget_get_width(a->canvas);
    h = gtk_widget_get_height(a->canvas);
    double scale, ox, oy;
    canvas_geometry(a, w, h, &scale, &ox, &oy);
    int lx, ly;
    to_logical(a, mx, my, ox, oy, scale, &lx, &ly);
    if (lx == a->drag_cur_x && ly == a->drag_cur_y)
        return;
    a->drag_cur_x = lx;
    a->drag_cur_y = ly;
    int dx = lx - a->drag_press_x;
    int dy = ly - a->drag_press_y;
    if (!a->drag_snapshot && (dx || dy)) {
        begin_edit(a);
        a->drag_snapshot = 1;
    }
    int x = a->orig_x, y = a->orig_y, rw = a->orig_w, rh = a->orig_h;
    if (a->drag_mode == 1) {
        /* The panel edge is a design guide, not a barrier.  A component may
         * be moved outside the 142 x 428 display; the panel simply clips the
         * part that is outside instead of raising a warning. */
        x = a->orig_x + dx;
        y = a->orig_y + dy;
    } else if (a->drag_mode == 2) {
        int x0 = a->orig_x, y0 = a->orig_y;
        int x1 = a->orig_x + a->orig_w, y1 = a->orig_y + a->orig_h;
        switch (a->drag_handle) {
        case 0: x0 += dx; y0 += dy; break;
        case 1: y0 += dy; break;
        case 2: x1 += dx; y0 += dy; break;
        case 3: x1 += dx; break;
        case 4: x1 += dx; y1 += dy; break;
        case 5: y1 += dy; break;
        case 6: x0 += dx; y1 += dy; break;
        case 7: x0 += dx; break;
        }
        /* Resizing is allowed to cross the panel edge as well.  Only a
         * minimum editable size is enforced so the widget never collapses
         * into an impossible rectangle. */
        if (x1 - x0 < 8) {
            if (a->drag_handle == 0 || a->drag_handle == 6 ||
                a->drag_handle == 7)
                x0 = x1 - 8;
            else
                x1 = x0 + 8;
        }
        if (y1 - y0 < 8) {
            if (a->drag_handle == 0 || a->drag_handle == 1 ||
                a->drag_handle == 2)
                y0 = y1 - 8;
            else
                y1 = y0 + 8;
        }
        x = x0;
        y = y0;
        rw = x1 - x0;
        rh = y1 - y0;
    }
    int changed = studio_model_set_rect(&a->doc, a->sel, x, y, rw, rh);
    if (changed) {
        a->drag_moved = 1;
        update_inspector(a);
        preview_refresh(a);
    }
}

/* --------------------------------------------------- calendar interaction
 *
 * The panel has no input device, so a calendar page is driven through
 * `echodashctl calendar view/select` (which writes calendar.view, the same
 * state the daemon reads).  Studio offers the same actions on double-click so
 * month switching and date selection can be demonstrated while designing:
 *   - double-click the month header  -> back to the current month
 *   - double-click < / > in the nav  -> previous / next month
 *   - double-click a day in the grid -> select that date
 * Single clicks still select and drag widgets, so editing is unaffected. */
static int studio_cal_days(int year, int month)
{
    static const int days[12] = {31, 28, 31, 30, 31, 30,
                                 31, 31, 30, 31, 30, 31};
    if (month < 1 || month > 12)
        return 30;
    if (month == 2 && (year % 4 == 0) &&
        (year % 100 != 0 || year % 400 == 0))
        return 29;
    return days[month - 1];
}

/* 0 = Sunday, matching the renderer's grid. */
static int studio_cal_first_wday(int year, int month)
{
    int y = year, m = month;
    if (m < 3) {
        m += 12;
        y--;
    }
    int k = y % 100, j = y / 100;
    int h = (1 + (13 * (m + 1)) / 5 + k + k / 4 + j / 4 + 5 * j) % 7;
    return (h + 6) % 7;
}

static void calendar_preview_refresh(App *a, int y, int m, int d)
{
    if (!a->preview)
        return;
    static const char *mon_long[12] = {"JANUARY", "FEBRUARY", "MARCH",
                                       "APRIL",   "MAY",      "JUNE",
                                       "JULY",    "AUGUST",   "SEPTEMBER",
                                       "OCTOBER", "NOVEMBER", "DECEMBER"};
    static const char *mon_short[12] = {"JAN", "FEB", "MAR", "APR", "MAY",
                                        "JUN", "JUL", "AUG", "SEP", "OCT",
                                        "NOV", "DEC"};
    static const char *wday_short[7] = {"SUN", "MON", "TUE", "WED",
                                        "THU", "FRI", "SAT"};
    if (y < 1970 || y > 2100 || m < 1 || m > 12)
        return;
    int dim = studio_cal_days(y, m);
    if (d < 1 || d > dim)
        d = 1;
    DashboardSnapshot s;
    studio_preview_get_snapshot(a->preview, &s);
    s.calendar.view_year = y;
    s.calendar.view_month = m;
    s.calendar.selected_day = d;
    s.calendar.selected_is_today =
        (y == s.date_year && m == s.date_month && d == s.date_day);
    snprintf(s.calendar.view_month_label, sizeof(s.calendar.view_month_label),
             "%s %d", mon_long[m - 1], y);
    int wday = (studio_cal_first_wday(y, m) + d - 1) % 7;
    snprintf(s.calendar.selected_label, sizeof(s.calendar.selected_label),
             "%s, %s %d", wday_short[wday], mon_short[m - 1], d);
    /* The preview's sample agenda lives in November 2026; other months and
     * dates show the empty state rather than borrowing another day's events. */
    int have = (y == 2026 && m == 11);
    int cnt = have ? s.calendar.day_agenda_count[d] : 0;
    if (cnt > ECHO_CAL_AGENDA_MAX)
        cnt = ECHO_CAL_AGENDA_MAX;
    s.calendar.selected_count = cnt;
    for (int i = 0; i < ECHO_CAL_AGENDA_MAX; i++) {
        if (i < cnt && have)
            s.calendar.selected[i] = s.calendar.day_agenda[d][i];
        else
            memset(&s.calendar.selected[i], 0, sizeof(s.calendar.selected[i]));
    }
    studio_preview_set_snapshot(a->preview, &s);
}

static int calendar_click(App *a, int idx, int lx, int ly)
{
    if (!a->preview)
        return 0;
    const ScreenWidget *sw = &a->doc.doc.widgets[idx];
    DashboardSnapshot s;
    studio_preview_get_snapshot(a->preview, &s);
    int y = s.calendar.view_year ? s.calendar.view_year : s.date_year;
    int m = s.calendar.view_month ? s.calendar.view_month : s.date_month;
    int d = s.calendar.selected_day ? s.calendar.selected_day : s.date_day;

    if (sw->type == SCREEN_CAL_HEADER) {
        run_local(ECHODASHCTL " calendar reset", NULL, NULL);
        calendar_preview_refresh(a, s.date_year, s.date_month, s.date_day);
        status_note(a, "Calendar back to the current month");
        return 1;
    }
    if (sw->type == SCREEN_CAL_NAV) {
        int prev = lx < sw->x + sw->w / 2;
        m += prev ? -1 : 1;
        if (m < 1) {
            m = 12;
            y--;
        } else if (m > 12) {
            m = 1;
            y++;
        }
        if (y < 1970 || y > 2100) {
            status_note(a, "Calendar month out of range");
            return 1;
        }
        char cmd[160];
        snprintf(cmd, sizeof(cmd), "%s calendar view %04d-%02d", ECHODASHCTL,
                 y, m);
        run_local(cmd, NULL, NULL);
        int nd = (y == s.date_year && m == s.date_month) ? s.date_day : 1;
        calendar_preview_refresh(a, y, m, nd);
        status_note(a, "Calendar showing %04d-%02d", y, m);
        return 1;
    }
    if (sw->type == SCREEN_CAL_GRID || sw->type == SCREEN_MONTH_GRID ||
        sw->type == SCREEN_CAL_DATE_CELL) {
        int day = d;
        if (sw->type != SCREEN_CAL_DATE_CELL) {
            int header = sw->type == SCREEN_MONTH_GRID ? 12 : 0;
            int row_h = (sw->h - header) / 6;
            if (row_h < 12)
                row_h = 12;
            int cw = sw->w / 7;
            int cy = ly - sw->y - header;
            int cx = lx - sw->x;
            if (cw <= 0 || cy < 0 || cx < 0 || cx >= cw * 7)
                return 1;
            int i = (cy / row_h) * 7 + cx / cw;
            if (i < 0 || i > 41)
                return 1;
            int dd = i - studio_cal_first_wday(y, m) + 1;
            if (dd < 1 || dd > studio_cal_days(y, m))
                return 1;
            day = dd;
        }
        char cmd[200];
        snprintf(cmd, sizeof(cmd),
                 "%s calendar view %04d-%02d && %s calendar select %d",
                 ECHODASHCTL, y, m, ECHODASHCTL, day);
        run_local(cmd, NULL, NULL);
        calendar_preview_refresh(a, y, m, day);
        status_note(a, "Calendar selected %04d-%02d-%02d", y, m, day);
        return 1;
    }
    return 0;
}

static void canvas_pressed(GtkGestureClick *g, int n, double x, double y,
                           gpointer data)
{
    (void)g;
    (void)n;
    App *a = data;
    gtk_widget_grab_focus(a->canvas);
    int w = gtk_widget_get_width(a->canvas);
    int h = gtk_widget_get_height(a->canvas);
    double scale, ox, oy;
    canvas_geometry(a, w, h, &scale, &ox, &oy);
    int handle = hit_handle(a, x, y, ox, oy, scale);
    int lx, ly;
    to_logical(a, x, y, ox, oy, scale, &lx, &ly);
    /* Double-clicking the empty background resets zoom and pan; this is the
     * quick way back if the view was moved by hand. */
    if (n == 2 && handle < 0 && hit_widget(a, lx, ly) < 0) {
        canvas_reset_view(a);
        a->drag_mode = 0;
        return;
    }
    /* Double-click on a calendar control drives the month/date preview
     * without disturbing the widget's own selection or drag. */
    if (n == 2 && handle < 0) {
        int idx = hit_widget(a, lx, ly);
        if (idx >= 0 && idx < a->doc.doc.count && calendar_click(a, idx, lx, ly)) {
            a->drag_mode = 0;
            return;
        }
    }
    GdkModifierType mods =
        gtk_event_controller_get_current_event_state(GTK_EVENT_CONTROLLER(g));
    int ctrl = (mods & GDK_CONTROL_MASK) != 0;
    if (handle >= 0) {
        const ScreenWidget *sw = &a->doc.doc.widgets[a->sel];
        a->drag_mode = 2;
        a->drag_handle = handle;
        a->orig_x = sw->x;
        a->orig_y = sw->y;
        a->orig_w = sw->w;
        a->orig_h = sw->h;
    } else {
        int idx = hit_widget(a, lx, ly);
        if (ctrl && idx >= 0) {
            set_sel_toggle(a, idx);
            a->drag_mode = 0;
            return;
        }
        set_sel(a, idx);
        if (idx < 0) {
            a->drag_mode = 0;
            return;
        }
        const ScreenWidget *sw = &a->doc.doc.widgets[idx];
        a->drag_mode = 1;
        a->orig_x = sw->x;
        a->orig_y = sw->y;
        a->orig_w = sw->w;
        a->orig_h = sw->h;
    }
    a->drag_press_x = a->drag_cur_x = lx;
    a->drag_press_y = a->drag_cur_y = ly;
    a->drag_moved = 0;
    a->drag_snapshot = 0;
}

static void canvas_released(GtkGestureClick *g, int n, double x, double y,
                            gpointer data)
{
    (void)g;
    (void)n;
    (void)x;
    (void)y;
    App *a = data;
    if (a->drag_mode && a->drag_snapshot) {
        end_edit(a);
        refresh_components(a);
        log_line(a, "%s %s to %d,%d %dx%d",
                 a->drag_mode == 1 ? "Moved" : "Resized",
                 a->doc.doc.widgets[a->sel].id,
                 a->doc.doc.widgets[a->sel].x, a->doc.doc.widgets[a->sel].y,
                 a->doc.doc.widgets[a->sel].w, a->doc.doc.widgets[a->sel].h);
    }
    a->drag_mode = 0;
    a->drag_snapshot = 0;
}

static void canvas_motion(GtkEventControllerMotion *c, double x, double y,
                          gpointer data)
{
    (void)c;
    App *a = data;
    if (a->pan_mode) {
        canvas_pan_by(a, x - a->pan_last_x, y - a->pan_last_y);
        a->pan_last_x = x;
        a->pan_last_y = y;
        return;
    }
    if (a->drag_mode)
        drag_update(a, x, y);
}

/* Middle-button drag pans the view.  The panel itself is always drawn from
 * the same fitted geometry, so panning only changes what part of the canvas
 * the user is looking at; it never changes widget coordinates. */
static void canvas_pan_pressed(GtkGestureClick *g, int n, double x, double y,
                               gpointer data)
{
    (void)g;
    (void)n;
    App *a = data;
    if (a->drag_mode)
        return;
    a->pan_mode = 1;
    a->pan_last_x = x;
    a->pan_last_y = y;
    gtk_widget_set_cursor_from_name(a->canvas, "grabbing");
    status_note(a, "Panning view — middle-drag; release to stop");
}

static void canvas_pan_released(GtkGestureClick *g, int n, double x, double y,
                                gpointer data)
{
    (void)g;
    (void)n;
    (void)x;
    (void)y;
    App *a = data;
    if (!a->pan_mode)
        return;
    a->pan_mode = 0;
    gtk_widget_set_cursor(a->canvas, NULL);
    status_note(a, "");
}

static void grid_toggled(GtkToggleButton *b, gpointer data)
{
    App *a = data;
    a->grid_on = gtk_toggle_button_get_active(b) ? 1 : 0;
    gtk_widget_queue_draw(a->canvas);
}

static gboolean canvas_scroll(GtkEventControllerScroll *c, double dx,
                              double dy, gpointer data)
{
    (void)dx;
    App *a = data;
    /* A drag or a pan owns the pointer; stray wheel/touchpad events must not
     * zoom the panel out from under the gesture the user is performing. */
    if (a->drag_mode || a->pan_mode)
        return FALSE;
    if (dy == 0)
        return FALSE;
    /* Alt gives a fine step; the zoom is a preview scale only and never
     * changes the stored pixel coordinates. */
    GdkModifierType mods =
        gtk_event_controller_get_current_event_state(GTK_EVENT_CONTROLLER(c));
    int step = (mods & GDK_ALT_MASK) ? 2 : 10;
    int next = a->zoom_pct + (dy < 0 ? step : -step);
    if (next < 50)
        next = 50;
    if (next > 400)
        next = 400;
    a->zoom_pct = next;
    if (a->zoom_label) {
        char b[32];
        snprintf(b, sizeof(b), "Zoom %d%%", a->zoom_pct);
        gtk_label_set_text(GTK_LABEL(a->zoom_label), b);
    }
    gtk_widget_queue_draw(a->canvas);
    return TRUE;
}

/* ------------------------------------------------------------- keyboard */

static gboolean key_pressed(GtkEventControllerKey *c, guint keyval,
                            guint keycode, GdkModifierType state,
                            gpointer data)
{
    (void)c;
    (void)keycode;
    App *a = data;
    GtkWidget *focus = gtk_window_get_focus(GTK_WINDOW(a->window));
    int editable = focus && GTK_IS_EDITABLE(focus);
    if (editable && !(state & GDK_CONTROL_MASK))
        return FALSE;
    /* Text editing keeps its own clipboard/select-all shortcuts. */
    if (editable && (state & GDK_CONTROL_MASK) &&
        (keyval == GDK_KEY_c || keyval == GDK_KEY_v ||
         keyval == GDK_KEY_a || keyval == GDK_KEY_x))
        return FALSE;
    gboolean ctrl = (state & GDK_CONTROL_MASK) != 0;
    gboolean shift = (state & GDK_SHIFT_MASK) != 0;

    if (ctrl && keyval == GDK_KEY_s) {
        if (studio_model_save(&a->doc) == 0) {
            log_line(a, "Saved %s", a->doc.doc.name);
            refresh_all(a);
            sync_start(a);
        } else {
            problem(a, "Save failed (check name and permissions)");
        }
        return TRUE;
    }
    if (ctrl && (keyval == GDK_KEY_z || keyval == GDK_KEY_Z)) {
        if (shift) {
            if (studio_model_redo(&a->doc) == 0)
                log_line(a, "Redo");
        } else if (studio_model_undo(&a->doc) == 0) {
            log_line(a, "Undo");
        }
        if (a->sel >= a->doc.doc.count)
            a->sel = -1;
        /* Undo/redo can renumber widgets; a multi-selection must not keep
         * pointing at unrelated components. */
        memset(a->sel_marks, 0, sizeof(a->sel_marks));
        if (a->sel >= 0)
            a->sel_marks[a->sel] = 1;
        refresh_all(a);
        return TRUE;
    }
    if (ctrl && keyval == GDK_KEY_y) {
        studio_model_redo(&a->doc);
        if (a->sel >= a->doc.doc.count)
            a->sel = -1;
        memset(a->sel_marks, 0, sizeof(a->sel_marks));
        if (a->sel >= 0)
            a->sel_marks[a->sel] = 1;
        refresh_all(a);
        return TRUE;
    }
    if (ctrl && keyval == GDK_KEY_d) {
        duplicate_widget(NULL, a);
        return TRUE;
    }
    if (ctrl && keyval == GDK_KEY_c) {
        copy_selected(a);
        return TRUE;
    }
    if (ctrl && keyval == GDK_KEY_v) {
        paste_clipboard(a);
        return TRUE;
    }
    if (ctrl && keyval == GDK_KEY_a) {
        select_all(a);
        return TRUE;
    }
    if (ctrl && keyval == GDK_KEY_0) {
        canvas_reset_view(a);
        return TRUE;
    }
    if (!ctrl && (keyval == GDK_KEY_Delete || keyval == GDK_KEY_BackSpace)) {
        delete_widget(NULL, a);
        return TRUE;
    }
    if (!ctrl && keyval == GDK_KEY_Escape) {
        set_sel(a, -1);
        return TRUE;
    }
    if (!ctrl && a->sel >= 0 &&
        (keyval == GDK_KEY_Left || keyval == GDK_KEY_Right ||
         keyval == GDK_KEY_Up || keyval == GDK_KEY_Down)) {
        int step = shift ? 10 : 1;
        int idx[SCREEN_MAX_WIDGETS], n = 0;
        selection_indices(a, idx, &n);
        if (n == 0)
            return TRUE;
        begin_edit(a);
        for (int k = 0; k < n; k++) {
            ScreenWidget *w = &a->doc.doc.widgets[idx[k]];
            int x = w->x, y = w->y;
            if (keyval == GDK_KEY_Left) x -= step;
            if (keyval == GDK_KEY_Right) x += step;
            if (keyval == GDK_KEY_Up) y -= step;
            if (keyval == GDK_KEY_Down) y += step;
            studio_model_set_rect(&a->doc, idx[k], x, y, w->w, w->h);
        }
        end_edit(a);
        update_inspector(a);
        preview_refresh(a);
        return TRUE;
    }
    return FALSE;
}

/* -------------------------------------------------------------- preview timer */

static gboolean tick_cb(gpointer data)
{
    App *a = data;
    if (a->preview && studio_preview_tick(a->preview))
        gtk_widget_queue_draw(a->canvas);
    return G_SOURCE_CONTINUE;
}

/* ------------------------------------------------------------- connection */

/* Reads the daemon's protocol record, its package version and the service
 * state, so a broken chain reports which link broke instead of a generic
 * "connection problem". */
static gboolean test_connection(App *a, gboolean report)
{
    if (!a->local_device) {
        if (a->settings_device)
            gtk_label_set_text(GTK_LABEL(a->settings_device),
                               "Local device: not found on this machine");
        set_conn(a, CONN_FAILED, "Run Studio on the Echo Nano device");
        if (report)
            problem(a, "This Studio build must run on the Echo Nano device; "
                       "/usr/bin/echodashctl is not available here.");
        settings_note(a, 0, "Local device not found — run Studio on the Echo "
                            "Nano itself (echodashctl is missing).");
        return FALSE;
    }
    set_conn(a, CONN_CONNECTING, "Contacting the local display daemon");
    if (report)
        status_note(a, "Reading the local device…");
    char *out = NULL, *err = NULL;
    int rc = run_local(
        "printf 'SERVICE='; systemctl is-active echo-nano-display 2>/dev/null "
        "|| true; "
        "printf 'VERSION='; dpkg-query -W -f='${Version}' echo-nano-display "
        "2>/dev/null || echo unknown; "
        "echo; " ECHODASHCTL " screen info",
        &out, &err);
    if (rc != 0) {
        char detail[160];
        snprintf(detail, sizeof(detail), "%s",
                 err && err[0] ? err : "local echodashctl failed");
        char *nl = strchr(detail, '\n');
        if (nl) *nl = 0;
        set_conn(a, CONN_FAILED, detail);
        if (report)
            problem(a, "Local device check failed: %s", detail);
        settings_note(a, 0, "Local device check failed: %s", detail);
        g_free(out);
        g_free(err);
        return FALSE;
    }
    const char *text = out ? out : "";
    char service[32] = "", version[64] = "";
    char *v = strstr(text, "SERVICE=");
    if (v) {
        snprintf(service, sizeof(service), "%s", v + 8);
        char *nl = strchr(service, '\n');
        if (nl) *nl = 0;
    }
    v = strstr(text, "VERSION=");
    if (v) {
        snprintf(version, sizeof(version), "%s", v + 8);
        char *nl = strchr(version, '\n');
        if (nl) *nl = 0;
    }
    snprintf(a->version, sizeof(a->version), "%s",
             version[0] ? version : "unknown");
    if (a->settings_device)
        gtk_label_set_text(GTK_LABEL(a->settings_device),
                           "Local device: /usr/bin/echodashctl on this machine");
    if (a->settings_version) {
        char vtext[96];
        snprintf(vtext, sizeof(vtext), "Local daemon: %s", a->version);
        gtk_label_set_text(GTK_LABEL(a->settings_version), vtext);
    }
    if (a->status_version) {
        char vtext[96];
        snprintf(vtext, sizeof(vtext), "Local daemon %s", a->version);
        gtk_label_set_text(GTK_LABEL(a->status_version), vtext);
    }

    if (!strstr(text, "SCREEN_INFO=1")) {
        fprintf(stderr, "studio: daemon probe missing SCREEN_INFO (rc=%d)\n"
                        "--- probe stdout ---\n%s\n--- probe stderr ---\n%s\n",
                rc, text, err ? err : "");
        log_line(a, "Daemon probe returned no SCREEN_INFO (rc=%d); output: %s",
                 rc, text);
        set_conn(a, CONN_VERSION,
                 "this daemon has no screen info command; update the package");
        if (report)
            problem(a, "Daemon %s predates the screen protocol handshake. "
                       "Install the current echo-nano-display package.",
                    a->version);
        settings_note(a, 0, "Daemon %s has no screen protocol handshake — "
                            "update the DEB.", a->version);
        g_free(out);
        g_free(err);
        return FALSE;
    }
    int api = -1, format = -1;
    const char *p = strstr(text, "API=");
    if (p)
        api = atoi(p + 4);
    p = strstr(text, "FORMAT=");
    if (p)
        format = atoi(p + 7); /* "FORMAT=" is seven characters */
    a->api_version = api;
    a->format_version = format;
    if (api < 1 || format != SCREEN_MODEL_VERSION) {
        char detail[160];
        snprintf(detail, sizeof(detail),
                 "protocol mismatch: Studio format %d, daemon API %d format %d",
                 SCREEN_MODEL_VERSION, api, format);
        fprintf(stderr, "studio: %s\n--- probe stdout ---\n%s\n", detail, text);
        log_line(a, "%s (probe output: %s)", detail, text);
        set_conn(a, CONN_VERSION, detail);
        if (report)
            problem(a, "Studio and daemon disagree on the screen protocol "
                       "(%s). Reinstall the matching package.", detail);
        settings_note(a, 0, "Protocol mismatch — %s", detail);
        g_free(out);
        g_free(err);
        return FALSE;
    }

    const char *state = strstr(text, "STATE=");
    char statebuf[32] = "";
    if (state) {
        snprintf(statebuf, sizeof(statebuf), "%s", state + 6);
        char *nl = strchr(statebuf, '\n');
        if (nl) *nl = 0;
    }
    int svc_active = service[0] && strstr(service, "active");
    if (!svc_active) {
        set_conn(a, CONN_FAILED,
                 "echo-nano-display.service is not running");
        if (report)
            problem(a, "echo-nano-display.service is '%s'. The panel is not "
                       "being rendered; start it with: sudo systemctl start "
                       "echo-nano-display", service[0] ? service : "unknown");
        settings_note(a, 0, "The display service is %s — nothing is driving "
                            "the panel.",
                      service[0] ? service : "not running");
        if (a->settings_diag) {
            char d[512];
            snprintf(d, sizeof(d),
                     "Service      %s\nDaemon       %s\nAPI          %d\n"
                     "Format       %d\nScreen state %s",
                     service, a->version, api, format, statebuf);
            gtk_label_set_text(GTK_LABEL(a->settings_diag), d);
        }
        g_free(out);
        g_free(err);
        return FALSE;
    }

    set_conn(a, CONN_CONNECTED, "Local screen apply is available");
    if (a->settings_diag) {
        char d[512];
        snprintf(d, sizeof(d),
                 "Service      %s\nDaemon       %s\nAPI          %d\n"
                 "Format       %d\nScreen state %s\nLast sync    %s\n"
                 "Last result  %s",
                 service, a->version, api, format, statebuf,
                 a->last_sync[0] ? a->last_sync : "never",
                 a->last_result[0] ? a->last_result : "—");
        gtk_label_set_text(GTK_LABEL(a->settings_diag), d);
    }
    if (report) {
        status_note(a, "Local device ready");
        log_line(a, "Connected to the local device, package %s (API %d, "
                    "screen format %d)", a->version, api, format);
        const char *name = strstr(text, "NAME=");
        if (name && a->status_screen) {
            char line[96];
            snprintf(line, sizeof(line), "Active: %s", name + 5);
            char *nl = strchr(line, '\n');
            if (nl) *nl = 0;
            gtk_label_set_text(GTK_LABEL(a->status_screen), line);
        }
    }
    settings_note(a, 1, "Local device ready — daemon %s, screen format %d",
                  a->version, format);
    g_free(out);
    g_free(err);
    return TRUE;
}

/* ------------------------------------------------------------ live sync */

static void sync_stamp(App *a)
{
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    snprintf(a->last_sync, sizeof(a->last_sync), "%02d:%02d:%02d",
             tm.tm_hour, tm.tm_min, tm.tm_sec);
    if (a->status_sync) {
        char text[96];
        snprintf(text, sizeof(text), "Last sync %s", a->last_sync);
        gtk_label_set_text(GTK_LABEL(a->status_sync), text);
    }
}

/* One sentence naming what actually failed, so "Sync Failed" is never the
 * whole story.  The daemon's own rejection text wins over our guess. */
static void extract_failure(const char *out, const char *err, char *detail,
                            size_t n)
{
    snprintf(detail, n, "the device did not confirm the screen");
    const char *e = out ? strstr(out, "Apply rejected:") : NULL;
    if (!e && err)
        e = strstr(err, "Apply rejected:");
    if (e) {
        snprintf(detail, n, "%s", e + 15);
    } else {
        const char *bad = out ? strstr(out, "Invalid screen:") : NULL;
        if (!bad && err)
            bad = strstr(err, "Invalid screen:");
        if (bad)
            snprintf(detail, n, "%s", bad + 15);
        else if (err && strstr(err, "No confirmation"))
            snprintf(detail, n, "the display daemon did not confirm within "
                                "15 s; the previous screen was restored");
        else if (err && strstr(err, "Cannot take the screen transaction lock"))
            snprintf(detail, n, "another screen transaction is still running");
        else if (err && strstr(err, "Cannot install"))
            snprintf(detail, n, "the screen file could not be installed "
                                "(permissions or disk)");
        else if (err && err[0])
            snprintf(detail, n, "%s", err);
    }
    for (char *p = detail; *p; p++)
        if (*p == '\n')
            *p = ' ';
}

static void sync_finish(GObject *src, GAsyncResult *res, gpointer data)
{
    App *a = data;
    GSubprocess *p = G_SUBPROCESS(src);
    GError *gerr = NULL;
    GBytes *ob = NULL, *eb = NULL;
    char *out = NULL, *errout = NULL;
    g_subprocess_communicate_finish(p, res, &ob, &eb, &gerr);
    if (ob) {
        gsize n = 0;
        const char *d = g_bytes_get_data(ob, &n);
        out = g_strndup(d ? d : "", n);
    }
    if (eb) {
        gsize n = 0;
        const char *d = g_bytes_get_data(eb, &n);
        errout = g_strndup(d ? d : "", n);
    }
    if (ob)
        g_bytes_unref(ob);
    if (eb)
        g_bytes_unref(eb);
    a->sync_running = 0;
    a->apply_proc = NULL;
    if (gerr) {
        problem(a, "Daemon call failed: %s", gerr->message);
        g_error_free(gerr);
    }
    if (a->shutting_down) {
        g_free(out);
        g_free(errout);
        g_object_unref(p);
        return;
    }

    int ok = out && strstr(out, "APPLY_RESULT=ok");
    log_line(a, "Device replied%s", out && out[0] ? ":" : "");
    if (out && out[0])
        log_line(a, "%s", g_strstrip(out));
    if (errout && errout[0])
        log_line(a, "stderr: %s", g_strstrip(errout));

    sync_stamp(a);
    if (ok) {
        set_conn(a, CONN_SYNCED, "Confirmed by the local display daemon");
        snprintf(a->last_result, sizeof(a->last_result),
                 "Synced at %s", a->last_sync);
        status_note(a, "Synced — the device confirmed the new screen");
        if (a->status_screen) {
            char b[160];
            snprintf(b, sizeof(b), "Active: %s", a->doc.doc.name);
            gtk_label_set_text(GTK_LABEL(a->status_screen), b);
        }
        log_line(a, "Sync confirmed by the local display daemon");
    } else {
        char detail[128];
        extract_failure(out, errout, detail, sizeof(detail));
        set_conn(a, CONN_FAILED, detail);
        snprintf(a->last_result, sizeof(a->last_result), "Failed at %s: %s",
                 a->last_sync, detail);
        problem(a, "Sync failed: %s", detail);
        problem(a, "Your edits are still here; the device kept its previous "
                   "screen. Nothing was overwritten.");
        status_note(a, "Sync failed — the previous device screen is still "
                       "active");
    }
    g_free(out);
    g_free(errout);
    g_object_unref(p);
    if (a->apply_tmp[0])
        unlink(a->apply_tmp);
    a->apply_tmp[0] = 0;

    if (a->sync_pending) {
        a->sync_pending = 0;
        sync_start(a);
    }
}

/* Runs exactly one device transaction.  Every edit made while it runs sets
 * sync_pending instead of starting a second one, so a newer request can never
 * race an older rollback. */
static void sync_start(App *a)
{
    if (a->shutting_down)
        return;
    if (a->sync_running) {
        a->sync_pending = 1;
        return;
    }
    if (!a->doc.doc.name[0]) {
        set_conn(a, CONN_DISCONNECTED, "No page open");
        return;
    }
    if (!a->local_device) {
        set_conn(a, CONN_FAILED, "Run Studio on the Echo Nano device");
        return;
    }
    /* Never claim a sync without a daemon to receive it. */
    char *svc = NULL, *svcerr = NULL;
    int src = run_local("systemctl is-active echo-nano-display 2>/dev/null",
                        &svc, &svcerr);
    g_free(svcerr);
    int active = src == 0 && svc && strstr(svc, "active");
    g_free(svc);
    if (!active) {
        set_conn(a, CONN_FAILED,
                 "echo-nano-display.service is not running");
        problem(a, "Cannot sync: echo-nano-display.service is not active. "
                   "The panel has no renderer right now.");
        return;
    }
    if (studio_model_save(&a->doc) != 0) {
        set_conn(a, CONN_FAILED, "the page could not be saved locally");
        problem(a, "Cannot sync: the page could not be saved to %s",
                a->screens_dir);
        return;
    }
    update_header(a);
    refresh_pages(a);

    char errbuf[192];
    snprintf(a->apply_tmp, sizeof(a->apply_tmp),
             "/tmp/echo-studio-apply-%ld.screen", (long)getpid());
    if (screen_doc_save_atomic(a->apply_tmp, &a->doc.doc, errbuf,
                               sizeof(errbuf)) < 0) {
        a->apply_tmp[0] = 0;
        set_conn(a, CONN_FAILED, "local validation failed");
        problem(a, "Cannot write the validated document: %s", errbuf);
        return;
    }

    set_conn(a, CONN_SYNCING, "Installing the screen document");
    status_note(a, "Syncing %s to the device…", a->doc.doc.name);
    GError *gerr = NULL;
    GSubprocess *p = g_subprocess_new(
        G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_PIPE,
        &gerr, ECHODASHCTL, "screen", "apply", a->apply_tmp, NULL);
    if (!p) {
        set_conn(a, CONN_FAILED, "cannot start echodashctl");
        problem(a, "Cannot start %s: %s", ECHODASHCTL,
                gerr ? gerr->message : "unknown error");
        if (gerr)
            g_error_free(gerr);
        unlink(a->apply_tmp);
        a->apply_tmp[0] = 0;
        return;
    }
    a->apply_proc = p;
    a->sync_running = 1;
    g_subprocess_communicate_async(p, NULL, NULL, sync_finish, a);
}

/* --------------------------------------------------------------- theme */

static void theme_apply_local(App *a)
{
    apply_css(a);
    if (a->preview)
        studio_preview_set_theme(a->preview, a->studio_dark);
    if (a->theme_btn)
        gtk_button_set_label(GTK_BUTTON(a->theme_btn),
                             a->studio_dark ? "Dark" : "Light");
    if (a->settings_theme_btn)
        gtk_button_set_label(GTK_BUTTON(a->settings_theme_btn),
                             a->studio_dark ? "Switch to light theme"
                                            : "Switch to dark theme");
    gtk_widget_queue_draw(a->canvas);
    if (a->battery)
        studio_battery_set_dark(a->battery, a->studio_dark);
}

/* One control for both sides: the GTK shell, the LVGL preview and the panel
 * flip together, immediately, using the same light/dark value. */
static void theme_toggled(GtkButton *b, gpointer data)
{
    (void)b;
    App *a = data;
    if (a->updating)
        return;
    a->studio_dark = !a->studio_dark;
    settings_save(a);
    theme_apply_local(a);
    if (!a->local_device) {
        log_line(a, "Theme switched to %s (preview only)",
                 a->studio_dark ? "dark" : "light");
        return;
    }
    char *out = NULL, *err = NULL;
    char cmd[96];
    snprintf(cmd, sizeof(cmd), ECHODASHCTL " dark %d", a->studio_dark);
    int rc = run_local(cmd, &out, &err);
    if (rc == 0) {
        log_line(a, "Theme %s on Studio, preview and device",
                 a->studio_dark ? "dark" : "light");
    } else {
        set_conn(a, CONN_FAILED, "theme was not accepted by the device");
        problem(a, "Theme changed in Studio but the local device did not "
                   "accept it: %s", err && err[0] ? err : "command failed");
    }
    g_free(out);
    g_free(err);
}


/* The rotation control shows the angle the device reports.  Only the physical
 * panel flips; the editor canvas always stays upright.  "Synced" is shown only
 * after echodashctl reports a frame-completed confirmation from the daemon; a
 * refusal or timeout restores the old angle. */
static void rotation_ui(App *a)
{
    if (a->rot_label)
        gtk_label_set_text(GTK_LABEL(a->rot_label),
                           a->rotation180 ? "180°" : "0°");
    if (a->rot_btn)
        gtk_widget_set_tooltip_text(
            a->rot_btn,
            a->rotation180
                ? "Panel angle 180°. Click to rotate the panel to 0°."
                : "Panel angle 0°. Click to rotate the panel to 180°.");
    if (a->settings_rot_btn)
        gtk_button_set_label(GTK_BUTTON(a->settings_rot_btn),
                             a->rotation180 ? "Rotate panel to 0°"
                                            : "Rotate panel to 180°");
    gtk_widget_queue_draw(a->canvas);
}

static void rotation_detail(const char *out, const char *errout, char *detail,
                            size_t n)
{
    snprintf(detail, n, "the display daemon did not confirm the rotation");
    const char *s = errout && errout[0] ? errout : out;
    if (s) {
        const char *p = strstr(s, "ROTATE_RESULT=error");
        if (p) {
            p += strlen("ROTATE_RESULT=error");
            while (*p == '\n' || *p == ' ' || *p == '\t')
                p++;
            if (*p)
                snprintf(detail, n, "%s", p);
        } else if (errout && errout[0]) {
            snprintf(detail, n, "%s", errout);
        }
    }
    for (char *p = detail; *p; p++)
        if (*p == '\n' || *p == '\r')
            *p = ' ';
}

/* Best effort, silent: after a failed rotation the panel may still be at the
 * requested angle (for example if only the confirmation was lost), so ask for
 * the previous angle again.  The visible state stays "Sync Failed" until a
 * real confirmation arrives from a user action. */
static void rotation_restore_done(GObject *src, GAsyncResult *res,
                                  gpointer data)
{
    (void)data;
    GError *e = NULL;
    g_subprocess_wait_finish(G_SUBPROCESS(src), res, &e);
    if (e)
        g_error_free(e);
    g_object_unref(src);
}

static void rotation_restore(App *a, int angle)
{
    GError *e = NULL;
    GSubprocess *p = g_subprocess_new(
        G_SUBPROCESS_FLAGS_STDOUT_SILENCE | G_SUBPROCESS_FLAGS_STDERR_SILENCE,
        &e, ECHODASHCTL, "rotate", angle ? "180" : "0", NULL);
    if (!p) {
        if (e)
            g_error_free(e);
        return;
    }
    log_line(a, "Restoring the panel angle to %d°", angle);
    g_subprocess_wait_async(p, NULL, rotation_restore_done, a);
}

static void rotate_finish(GObject *src, GAsyncResult *res, gpointer data)
{
    App *a = data;
    GSubprocess *p = G_SUBPROCESS(src);
    GError *gerr = NULL;
    GBytes *ob = NULL, *eb = NULL;
    char *out = NULL, *errout = NULL;
    g_subprocess_communicate_finish(p, res, &ob, &eb, &gerr);
    if (ob) {
        gsize n = 0;
        const char *d = g_bytes_get_data(ob, &n);
        out = g_strndup(d ? d : "", n);
    }
    if (eb) {
        gsize n = 0;
        const char *d = g_bytes_get_data(eb, &n);
        errout = g_strndup(d ? d : "", n);
    }
    if (ob)
        g_bytes_unref(ob);
    if (eb)
        g_bytes_unref(eb);
    a->rot_busy = 0;
    a->rot_proc = NULL;
    if (a->rot_btn)
        gtk_widget_set_sensitive(a->rot_btn, TRUE);
    if (gerr) {
        problem(a, "Rotation call failed: %s", gerr->message);
        g_error_free(gerr);
    }
    if (a->shutting_down) {
        g_free(out);
        g_free(errout);
        g_object_unref(p);
        return;
    }
    int ok = out && strstr(out, "ROTATE_RESULT=ok");
    if (ok) {
        set_conn(a, CONN_SYNCED, "Panel rotation confirmed");
        status_note(a, "Panel rotated to %d° — confirmed by the display daemon",
                    a->rotation180 ? 180 : 0);
        snprintf(a->last_result, sizeof(a->last_result),
                 "Rotation %d° confirmed at %s", a->rotation180 ? 180 : 0,
                 a->last_sync[0] ? a->last_sync : "now");
        log_line(a, "Panel rotation %d° confirmed by the display daemon",
                 a->rotation180 ? 180 : 0);
    } else {
        char detail[160];
        rotation_detail(out, errout, detail, sizeof(detail));
        a->rotation180 = a->rot_prev;
        rotation_ui(a);
        set_conn(a, CONN_FAILED, detail);
        problem(a, "Rotation failed: %s", detail);
        problem(a, "Studio restored %d°; the panel was not changed.",
                a->rotation180 ? 180 : 0);
        status_note(a, "Rotation failed — Studio restored %d°",
                    a->rotation180 ? 180 : 0);
        rotation_restore(a, a->rotation180 ? 180 : 0);
    }
    if (out && out[0])
        log_line(a, "%s", g_strstrip(out));
    if (errout && errout[0])
        log_line(a, "stderr: %s", g_strstrip(errout));
    g_free(out);
    g_free(errout);
    g_object_unref(p);
}

static void rotate_clicked(GtkButton *b, gpointer data)
{
    (void)b;
    App *a = data;
    if (a->rot_busy)
        return;
    if (!a->local_device) {
        problem(a, "Rotation needs the local display daemon; this Studio is "
                   "not running on the Echo Nano device");
        return;
    }
    int want = a->rotation180 ? 0 : 180;
    a->rot_prev = a->rotation180;
    a->rotation180 = want == 180;
    rotation_ui(a);
    char detail[96];
    snprintf(detail, sizeof(detail), "Confirming the panel at %d°", want);
    set_conn(a, CONN_SYNCING, detail);
    status_note(a, "Rotating the panel to %d°…", want);
    log_line(a, "Requesting panel rotation %d°", want);

    GError *gerr = NULL;
    GSubprocess *p = g_subprocess_new(
        G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_PIPE,
        &gerr, ECHODASHCTL, "rotate", want == 180 ? "180" : "0", NULL);
    if (!p) {
        a->rotation180 = a->rot_prev;
        rotation_ui(a);
        set_conn(a, CONN_FAILED, "cannot start echodashctl");
        problem(a, "Cannot start %s: %s", ECHODASHCTL,
                gerr ? gerr->message : "unknown error");
        if (gerr)
            g_error_free(gerr);
        return;
    }
    a->rot_proc = p;
    a->rot_busy = 1;
    if (a->rot_btn)
        gtk_widget_set_sensitive(a->rot_btn, FALSE);
    g_subprocess_communicate_async(p, NULL, NULL, rotate_finish, a);
}

/* Reads the angle the daemon last confirmed.  On a fresh daemon this can be
 * "pending" for the first frame; the stored angle is still authoritative. */
static void rotation_read(App *a)
{
    if (!a->local_device)
        return;
    char *out = NULL, *err = NULL;
    int rc = run_local(ECHODASHCTL " rotate status", &out, &err);
    if (rc == 0 && out) {
        const char *p = strstr(out, "rotation=");
        const char *s = strstr(out, "state=");
        int rot = p ? atoi(p + 9) : -1;
        char state[32] = "";
        if (s) {
            const char *e = strchr(s, '\n');
            size_t n = e ? (size_t)(e - (s + 6)) : 0;
            if (n >= sizeof(state))
                n = sizeof(state) - 1;
            memcpy(state, s + 6, n);
            state[n] = 0;
        }
        if (rot == 0 || rot == 180) {
            a->rotation180 = rot == 180;
            rotation_ui(a);
            log_line(a, "Panel angle is %d° (%s)", rot,
                     state[0] ? state : "unknown");
        }
    }
    g_free(out);
    g_free(err);
}

/* Panel state is only known after a successful command: -1 means unknown, so
 * the control reads "Panel" instead of claiming the display is on or off. */
static void panel_sync_label(App *a)
{
    if (!a->panel_btn)
        return;
    const char *label = a->panel_on < 0 ? "Panel"
                        : a->panel_on   ? "Panel On"
                                        : "Panel Off";
    gtk_button_set_label(GTK_BUTTON(a->panel_btn), label);
}

static void panel_clicked(GtkButton *b, gpointer data)
{
    (void)b;
    App *a = data;
    if (a->conn != CONN_CONNECTED && a->conn != CONN_SYNCED) {
        problem(a, "The local display daemon is not ready yet");
        return;
    }
    char *out = NULL, *err = NULL;
    /* The button shows the state we last set, so the command switches to the
     * opposite one; an unknown state resolves to switching the panel on. */
    int want = a->panel_on == 1 ? 0 : 1;
    int rc = run_local(want ? ECHODASHCTL " on" : ECHODASHCTL " off",
                       &out, &err);
    if (rc != 0) {
        problem(a, "Panel command failed: %s", err && err[0] ? err : "error");
        g_free(out);
        g_free(err);
        return;
    }
    a->panel_on = want;
    panel_sync_label(a);
    log_line(a, "Panel %s", want ? "on" : "off");
    g_free(out);
    g_free(err);
}

/* -------------------------------------------------------------- settings UI */

static void test_clicked(GtkButton *b, gpointer data)
{
    (void)b;
    App *a = data;
    test_connection(a, TRUE);
}

static void logs_clicked(GtkButton *b, gpointer data)
{
    (void)b;
    App *a = data;
    char *out = NULL, *err = NULL;
    int rc = run_local("journalctl -u echo-nano-display -n 40 --no-pager "
                       "-o cat 2>/dev/null",
                       &out, &err);
    if (rc != 0 || !out || !out[0]) {
        problem(a, "Could not read the display service log%s%s",
                err && err[0] ? ": " : "",
                err && err[0] ? g_strstrip(err) : "");
    } else {
        log_line(a, "Recent echo-nano-display log:");
        log_line(a, "%s", g_strstrip(out));
        status_note(a, "Recent display-service log written to Console");
    }
    g_free(out);
    g_free(err);
}

/* ---------------------------------------------------------------- builders */

static GtkWidget *prop_row(const char *label, GtkWidget *field)
{
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *l = label_new(label, "prop-label");
    gtk_widget_set_size_request(l, 62, -1);
    if (GTK_IS_SWITCH(field)) {
        /* A GtkSwitch is a compact control; expanding it turns the whole row
         * into a giant blue pill.  Keep it at its natural size. */
        gtk_widget_set_halign(field, GTK_ALIGN_START);
        gtk_widget_set_valign(field, GTK_ALIGN_CENTER);
    } else {
        gtk_widget_set_hexpand(field, TRUE);
    }
    gtk_box_append(GTK_BOX(row), l);
    gtk_box_append(GTK_BOX(row), field);
    return row;
}

static GtkWidget *build_nav(App *a)
{
    GtkWidget *rail = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_add_css_class(rail, "nav-rail");
    gtk_widget_set_size_request(rail, 84, -1);
    struct {
        const char *icon;
        const char *text;
        GtkWidget **slot;
        const char *tip;
        gboolean enabled;
    } items[] = {
        { "video-display-symbolic", "Screen", &a->nav_screen, "Screen design", TRUE },
        { "battery-symbolic", "Battery", &a->nav_battery,
          "Battery, charger and power management", TRUE },
        { "applications-system-symbolic", "Modules",
          &a->nav_modules,
          "Modules & Apps · planned for the next phase", FALSE },
        { "preferences-system-symbolic", "Settings", &a->nav_settings,
          "Connection and Studio settings", TRUE },
    };
    for (int i = 0; i < 4; i++) {
        if (i == 3) {
            GtkWidget *sp = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
            gtk_widget_set_vexpand(sp, TRUE);
            gtk_box_append(GTK_BOX(rail), sp);
        }
        GtkWidget *b = gtk_button_new();
        gtk_widget_add_css_class(b, "nav-button");
        GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 3);
        GtkWidget *img = gtk_image_new_from_icon_name(items[i].icon);
        gtk_image_set_pixel_size(GTK_IMAGE(img), 20);
        GtkWidget *l = gtk_label_new(items[i].text);
        gtk_label_set_justify(GTK_LABEL(l), GTK_JUSTIFY_CENTER);
        gtk_box_append(GTK_BOX(box), img);
        gtk_box_append(GTK_BOX(box), l);
        if (!items[i].enabled) {
            GtkWidget *soon = label_new("Soon", "dim");
            gtk_widget_add_css_class(soon, "caption");
            gtk_box_append(GTK_BOX(box), soon);
        }
        gtk_button_set_child(GTK_BUTTON(b), box);
        gtk_widget_set_sensitive(b, items[i].enabled);
        gtk_widget_set_tooltip_text(b, items[i].tip);
        *items[i].slot = b;
        gtk_box_append(GTK_BOX(rail), b);
    }
    return rail;
}

static GtkWidget *build_page_panel(App *a)
{
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(box, "side-panel");
    gtk_widget_set_size_request(box, 280, -1);
    GtkWidget *head = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_widget_set_margin_start(head, 10);
    gtk_widget_set_margin_end(head, 8);
    gtk_widget_set_margin_top(head, 8);
    GtkWidget *title = section_label("Pages");
    gtk_widget_set_hexpand(title, TRUE);
    gtk_box_append(GTK_BOX(head), title);
    GtkWidget *add = icon_button("list-add-symbolic", "New page");
    GtkWidget *copy = icon_button("edit-copy-symbolic", "Copy current page");
    GtkWidget *ren = icon_button("document-edit-symbolic", "Rename current page");
    GtkWidget *del = icon_button("user-trash-symbolic", "Delete current page");
    GtkWidget *imp = icon_button("document-open-symbolic",
                                 "Import a legacy .layout as a new page");
    gtk_box_append(GTK_BOX(head), imp);
    gtk_box_append(GTK_BOX(head), add);
    gtk_box_append(GTK_BOX(head), copy);
    gtk_box_append(GTK_BOX(head), ren);
    gtk_box_append(GTK_BOX(head), del);
    gtk_box_append(GTK_BOX(box), head);
    g_signal_connect(imp, "clicked", G_CALLBACK(import_clicked), a);
    g_signal_connect(add, "clicked", G_CALLBACK(page_new), a);
    g_signal_connect(copy, "clicked", G_CALLBACK(page_copy), a);
    g_signal_connect(ren, "clicked", G_CALLBACK(page_rename), a);
    g_signal_connect(del, "clicked", G_CALLBACK(page_delete), a);

    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_widget_set_size_request(scroll, -1, 150);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),
                                   GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    a->page_list = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(a->page_list),
                                    GTK_SELECTION_SINGLE);
    g_signal_connect(a->page_list, "row-selected",
                     G_CALLBACK(page_selected), a);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), a->page_list);
    gtk_box_append(GTK_BOX(box), scroll);

    GtkWidget *head2 = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_widget_set_margin_start(head2, 10);
    gtk_widget_set_margin_end(head2, 8);
    GtkWidget *title2 = section_label("Components");
    gtk_widget_set_hexpand(title2, TRUE);
    gtk_box_append(GTK_BOX(head2), title2);
    gtk_box_append(GTK_BOX(box), head2);

    GtkWidget *scroll2 = gtk_scrolled_window_new();
    gtk_widget_set_size_request(scroll2, -1, 150);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll2),
                                   GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    a->component_list = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(a->component_list),
                                    GTK_SELECTION_SINGLE);
    g_signal_connect(a->component_list, "row-selected",
                     G_CALLBACK(component_selected), a);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll2),
                                  a->component_list);
    gtk_box_append(GTK_BOX(box), scroll2);

    GtkWidget *myhead = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_widget_set_margin_start(myhead, 10);
    gtk_widget_set_margin_end(myhead, 8);
    GtkWidget *mytitle = section_label("My widgets");
    gtk_widget_set_hexpand(mytitle, TRUE);
    GtkWidget *mysave = icon_button("document-save-symbolic",
                                    "Save the selected component as a "
                                    "reusable widget");
    GtkWidget *myinsert = icon_button("list-add-symbolic",
                                      "Insert the selected My Widget");
    gtk_box_append(GTK_BOX(myhead), mytitle);
    gtk_box_append(GTK_BOX(myhead), myinsert);
    gtk_box_append(GTK_BOX(myhead), mysave);
    gtk_box_append(GTK_BOX(box), myhead);
    g_signal_connect(mysave, "clicked", G_CALLBACK(save_widget_clicked), a);
    g_signal_connect(myinsert, "clicked",
                     G_CALLBACK(my_widget_insert_clicked), a);

    GtkWidget *myscroll = gtk_scrolled_window_new();
    gtk_widget_set_size_request(myscroll, -1, 80);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(myscroll),
                                   GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    a->my_widget_list = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(a->my_widget_list),
                                    GTK_SELECTION_SINGLE);
    g_signal_connect(a->my_widget_list, "row-activated",
                     G_CALLBACK(my_widget_activated), a);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(myscroll),
                                  a->my_widget_list);
    gtk_box_append(GTK_BOX(box), myscroll);

    GtkWidget *addhead = section_label("Add component");
    gtk_widget_set_margin_start(addhead, 10);
    gtk_box_append(GTK_BOX(box), addhead);
    GtkWidget *addhint = label_new("Click to add at 8,8 · drag to place",
                                   "dim");
    gtk_widget_set_margin_start(addhint, 12);
    gtk_box_append(GTK_BOX(box), addhint);
    /* The palette is generated from the widget registry, grouped by
     * category, so it cannot list a type the renderer does not know. */
    for (int cat = SCREEN_CAT_BASE; cat <= SCREEN_CAT_ADVANCED; cat++) {
        int any = 0;
        for (int i = 0; i < screen_widget_spec_count(); i++) {
            const ScreenWidgetSpec *spec = screen_widget_spec_at(i);
            if (spec && spec->category == cat)
                any = 1;
        }
        if (!any)
            continue;
        GtkWidget *catlabel = label_new(screen_widget_category_name(cat), "dim");
        gtk_widget_set_margin_start(catlabel, 12);
        gtk_widget_set_margin_top(catlabel, 4);
        gtk_box_append(GTK_BOX(box), catlabel);

        GtkWidget *flow = gtk_flow_box_new();
        gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(flow), GTK_SELECTION_NONE);
        gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(flow), 2);
        gtk_flow_box_set_min_children_per_line(GTK_FLOW_BOX(flow), 2);
        gtk_widget_set_margin_start(flow, 8);
        gtk_widget_set_margin_end(flow, 8);
        for (int i = 0; i < screen_widget_spec_count(); i++) {
            const ScreenWidgetSpec *spec = screen_widget_spec_at(i);
            if (!spec || spec->category != cat)
                continue;
            GtkWidget *b = gtk_button_new();
            gtk_widget_add_css_class(b, "flat");
            gtk_widget_add_css_class(b, "palette-entry");
            gtk_widget_set_size_request(b, 124, -1);
            GtkWidget *bb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 1);
            GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 5);
            GtkWidget *img = gtk_image_new_from_icon_name(spec->icon);
            gtk_image_set_pixel_size(GTK_IMAGE(img), 16);
            GtkWidget *l = gtk_label_new(spec->label);
            gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
            gtk_box_append(GTK_BOX(row), img);
            gtk_box_append(GTK_BOX(row), l);
            gtk_box_append(GTK_BOX(bb), row);
            /* Purpose is visible, not only in the tooltip: the palette is
             * the first place someone learns what a widget is for. */
            GtkWidget *purpose = gtk_label_new(spec->description);
            gtk_label_set_xalign(GTK_LABEL(purpose), 0.0f);
            gtk_label_set_wrap(GTK_LABEL(purpose), TRUE);
            gtk_label_set_lines(GTK_LABEL(purpose), 2);
            gtk_label_set_ellipsize(GTK_LABEL(purpose), PANGO_ELLIPSIZE_END);
            gtk_widget_set_size_request(purpose, 108, -1);
            gtk_widget_add_css_class(purpose, "palette-purpose");
            gtk_box_append(GTK_BOX(bb), purpose);
            gtk_button_set_child(GTK_BUTTON(b), bb);
            gtk_widget_set_tooltip_text(
                b, "Click to add, or drag onto the canvas");
            g_object_set_data(G_OBJECT(b), "type", GINT_TO_POINTER(spec->type));
            g_signal_connect(b, "clicked", G_CALLBACK(add_widget), a);
            /* Drag the same entry onto the canvas to place it under the
             * pointer instead of at the default corner position. */
            GtkDragSource *ds = gtk_drag_source_new();
            gtk_drag_source_set_actions(ds, GDK_ACTION_COPY);
            g_object_set_data(G_OBJECT(ds), "spec", (gpointer)spec);
            g_signal_connect(ds, "prepare", G_CALLBACK(palette_drag_prepare),
                             (gpointer)spec);
            gtk_widget_add_controller(b, GTK_EVENT_CONTROLLER(ds));
            gtk_flow_box_append(GTK_FLOW_BOX(flow), b);
        }
        gtk_box_append(GTK_BOX(box), flow);
    }
    /* The panel holds four stacked sections; at 232 px wide and a small
     * window they do not all fit, so the whole panel scrolls instead of
     * squeezing the component list to two rows. */
    GtkWidget *panel_scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(panel_scroll),
                                   GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(panel_scroll), box);
    gtk_widget_set_size_request(panel_scroll, 280, -1);
    return panel_scroll;
}

static GtkWidget *build_canvas_area(App *a)
{
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(box, "workspace");
    gtk_widget_set_hexpand(box, TRUE);
    gtk_widget_set_vexpand(box, TRUE);

    GtkWidget *sub = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_widget_add_css_class(sub, "subbar");
    GtkWidget *size = label_new("142 × 428  ·  Screen v2", "muted");
    gtk_widget_set_hexpand(size, TRUE);
    gtk_box_append(GTK_BOX(sub), size);

    /* Rotation is a real panel action, so the control names the current
     * angle and carries a rotate glyph instead of looking like a zoom option. */
    GtkWidget *rotbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 5);
    GtkWidget *roticon =
        gtk_image_new_from_icon_name("object-rotate-right-symbolic");
    gtk_image_set_pixel_size(GTK_IMAGE(roticon), 16);
    a->rot_label = gtk_label_new("0°");
    gtk_box_append(GTK_BOX(rotbox), roticon);
    gtk_box_append(GTK_BOX(rotbox), a->rot_label);
    a->rot_btn = gtk_button_new();
    gtk_button_set_child(GTK_BUTTON(a->rot_btn), rotbox);
    gtk_widget_add_css_class(a->rot_btn, "flat");
    gtk_widget_set_tooltip_text(a->rot_btn,
                                "Panel angle 0°. Click to rotate the panel "
                                "to 180°.");
    g_signal_connect(a->rot_btn, "clicked", G_CALLBACK(rotate_clicked), a);
    gtk_box_append(GTK_BOX(sub), a->rot_btn);

    a->panel_btn = gtk_button_new_with_label("Panel");
    gtk_widget_add_css_class(a->panel_btn, "flat");
    gtk_widget_set_tooltip_text(
        a->panel_btn,
        "Device display power. Clicking blanks or restores the panel; the "
        "label shows the state after a successful command.");
    g_signal_connect(a->panel_btn, "clicked", G_CALLBACK(panel_clicked), a);
    gtk_widget_set_sensitive(a->panel_btn, a->conn == CONN_CONNECTED);
    gtk_box_append(GTK_BOX(sub), a->panel_btn);

    a->grid_btn = gtk_toggle_button_new();
    GtkWidget *grid_icon =
        gtk_image_new_from_icon_name("view-grid-symbolic");
    gtk_image_set_pixel_size(GTK_IMAGE(grid_icon), 16);
    gtk_button_set_child(GTK_BUTTON(a->grid_btn), grid_icon);
    gtk_widget_add_css_class(a->grid_btn, "flat");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(a->grid_btn), TRUE);
    gtk_widget_set_tooltip_text(
        a->grid_btn,
        "10 px grid, panel centre lines and live alignment guides. Overlay "
        "only — widget coordinates are unchanged.");
    g_signal_connect(a->grid_btn, "toggled", G_CALLBACK(grid_toggled), a);
    gtk_box_append(GTK_BOX(sub), a->grid_btn);

    a->zoom_label = label_new("Zoom 100%", "muted");
    gtk_box_append(GTK_BOX(sub), a->zoom_label);
    gtk_box_append(GTK_BOX(box), sub);

    a->canvas = gtk_drawing_area_new();
    gtk_widget_add_css_class(a->canvas, "canvas-area");
    gtk_widget_set_hexpand(a->canvas, TRUE);
    gtk_widget_set_vexpand(a->canvas, TRUE);
    gtk_widget_set_focusable(a->canvas, TRUE);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(a->canvas), draw_canvas, a,
                                   NULL);
    GtkGesture *click = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(click), 1);
    g_signal_connect(click, "pressed", G_CALLBACK(canvas_pressed), a);
    g_signal_connect(click, "released", G_CALLBACK(canvas_released), a);
    gtk_widget_add_controller(a->canvas, GTK_EVENT_CONTROLLER(click));
    /* Middle-button drag is the standard canvas pan and is separate from the
     * left-button selection/drag gesture. */
    GtkGesture *pan = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(pan), 2);
    g_signal_connect(pan, "pressed", G_CALLBACK(canvas_pan_pressed), a);
    g_signal_connect(pan, "released", G_CALLBACK(canvas_pan_released), a);
    gtk_widget_add_controller(a->canvas, GTK_EVENT_CONTROLLER(pan));
    gtk_widget_set_tooltip_text(
        a->canvas,
        "Drag components directly. Middle-drag to pan the view, wheel to "
        "zoom, double-click the empty background to reset the view. "
        "Components may extend past the panel; the panel clips them.");
    GtkEventController *motion = gtk_event_controller_motion_new();
    g_signal_connect(motion, "motion", G_CALLBACK(canvas_motion), a);
    gtk_widget_add_controller(a->canvas, motion);
    GtkEventController *scroll = gtk_event_controller_scroll_new(
        GTK_EVENT_CONTROLLER_SCROLL_VERTICAL |
        GTK_EVENT_CONTROLLER_SCROLL_HORIZONTAL);
    g_signal_connect(scroll, "scroll", G_CALLBACK(canvas_scroll), a);
    gtk_widget_add_controller(a->canvas, scroll);
    GtkDropTarget *drop = gtk_drop_target_new(G_TYPE_STRING, GDK_ACTION_COPY);
    g_signal_connect(drop, "enter", G_CALLBACK(canvas_drop_enter), a);
    g_signal_connect(drop, "leave", G_CALLBACK(canvas_drop_leave), a);
    g_signal_connect(drop, "drop", G_CALLBACK(canvas_drop), a);
    gtk_widget_add_controller(a->canvas, GTK_EVENT_CONTROLLER(drop));
    gtk_box_append(GTK_BOX(box), a->canvas);
    return box;
}

static GtkWidget *build_inspector(App *a)
{
    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_widget_add_css_class(scroll, "inspector");
    gtk_widget_set_size_request(scroll, 268, -1);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),
                                   GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    GtkWidget *wrap = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_margin_start(wrap, 12);
    gtk_widget_set_margin_end(wrap, 12);
    gtk_widget_set_margin_top(wrap, 10);
    gtk_widget_set_margin_bottom(wrap, 12);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), wrap);

    gtk_box_append(GTK_BOX(wrap), section_label("Inspector"));
    a->inspector_placeholder =
        label_new("Select a component on the canvas or in the tree.",
                  "muted");
    gtk_box_append(GTK_BOX(wrap), a->inspector_placeholder);

    a->inspector_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_box_append(GTK_BOX(wrap), a->inspector_box);
    GtkWidget *head = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    a->insp_type = label_new("", "page-title");
    a->insp_id = label_new("", "pill");
    gtk_box_append(GTK_BOX(head), a->insp_type);
    gtk_box_append(GTK_BOX(head), a->insp_id);
    gtk_box_append(GTK_BOX(a->inspector_box), head);
    a->insp_hint = label_new("", "muted");
    gtk_box_append(GTK_BOX(a->inspector_box), a->insp_hint);
    a->insp_multi = label_new("", "muted");
    gtk_widget_set_visible(a->insp_multi, FALSE);
    gtk_box_append(GTK_BOX(a->inspector_box), a->insp_multi);

    a->content_label = section_label("Content");
    gtk_box_append(GTK_BOX(a->inspector_box), a->content_label);
    a->caption_entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(a->caption_entry), "Caption");
    g_signal_connect(a->caption_entry, "changed",
                     G_CALLBACK(caption_changed), a);
    a->caption_row = prop_row("Caption", a->caption_entry);
    gtk_box_append(GTK_BOX(a->inspector_box), a->caption_row);

    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 6);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 8);
    gtk_box_append(GTK_BOX(a->inspector_box), section_label("Geometry"));
    a->spin_x = gtk_spin_button_new_with_range(-8192, 8192, 1);
    a->spin_y = gtk_spin_button_new_with_range(-8192, 8192, 1);
    a->spin_w = gtk_spin_button_new_with_range(8, 16384, 1);
    a->spin_h = gtk_spin_button_new_with_range(8, 16384, 1);
    const char *names[4] = { "X", "Y", "W", "H" };
    GtkWidget *fields[4] = { a->spin_x, a->spin_y, a->spin_w, a->spin_h };
    for (int i = 0; i < 4; i++) {
        gtk_widget_set_hexpand(fields[i], TRUE);
        gtk_spin_button_set_numeric(GTK_SPIN_BUTTON(fields[i]), TRUE);
        gtk_grid_attach(GTK_GRID(grid), label_new(names[i], "prop-label"),
                        (i % 2) * 2, i / 2, 1, 1);
        gtk_grid_attach(GTK_GRID(grid), fields[i], (i % 2) * 2 + 1, i / 2,
                        1, 1);
        g_signal_connect(fields[i], "value-changed",
                         G_CALLBACK(rect_changed), a);
    }
    gtk_box_append(GTK_BOX(a->inspector_box), grid);

    gtk_box_append(GTK_BOX(a->inspector_box), section_label("Style"));
    const char *colors[] = { "Auto", "Text", "Muted", "Accent",
                             "OK",   "Warn", "Error", NULL };
    a->color_dd = gtk_drop_down_new_from_strings(colors);
    g_signal_connect(a->color_dd, "notify::selected",
                     G_CALLBACK(color_changed), a);
    a->color_row = prop_row("Color", a->color_dd);
    gtk_box_append(GTK_BOX(a->inspector_box), a->color_row);

    gtk_box_append(GTK_BOX(a->inspector_box), section_label("Data"));
    a->binding_entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(a->binding_entry),
                                   "cpu, ram, battery, roll…");
    g_signal_connect(a->binding_entry, "changed",
                     G_CALLBACK(binding_changed), a);
    a->binding_row = prop_row("Binding", a->binding_entry);
    gtk_box_append(GTK_BOX(a->inspector_box), a->binding_row);

    a->data_cfg_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_box_append(GTK_BOX(a->data_cfg_box), section_label("Data config"));
    const char *sources[] = { "Auto", "System", "IMU", "Clock", "Module",
                              NULL };
    a->source_dd = gtk_drop_down_new_from_strings(sources);
    gtk_widget_set_tooltip_text(
        a->source_dd,
        "Data domain. A blank binding takes the domain default; an explicit "
        "binding always names the exact field.");
    g_signal_connect(a->source_dd, "notify::selected",
                     G_CALLBACK(data_cfg_changed), a);
    gtk_box_append(GTK_BOX(a->data_cfg_box),
                   prop_row("Source", a->source_dd));

    a->refresh_spin = gtk_spin_button_new_with_range(0, 3600, 1);
    gtk_spin_button_set_numeric(GTK_SPIN_BUTTON(a->refresh_spin), TRUE);
    gtk_widget_set_tooltip_text(
        a->refresh_spin,
        "Minimum seconds between data refreshes for this component (0 = "
        "every snapshot).");
    g_signal_connect(a->refresh_spin, "value-changed",
                     G_CALLBACK(data_cfg_changed), a);
    gtk_box_append(GTK_BOX(a->data_cfg_box),
                   prop_row("Refresh s", a->refresh_spin));

    a->precision_spin = gtk_spin_button_new_with_range(-1, 3, 1);
    gtk_spin_button_set_numeric(GTK_SPIN_BUTTON(a->precision_spin), TRUE);
    gtk_widget_set_tooltip_text(a->precision_spin,
                                "Decimals for numeric values; -1 = automatic.");
    g_signal_connect(a->precision_spin, "value-changed",
                     G_CALLBACK(data_cfg_changed), a);
    gtk_box_append(GTK_BOX(a->data_cfg_box),
                   prop_row("Decimals", a->precision_spin));

    a->unit_entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(a->unit_entry),
                                   "auto, °C, °F, %, V, mV");
    g_signal_connect(a->unit_entry, "changed",
                     G_CALLBACK(data_cfg_changed), a);
    gtk_box_append(GTK_BOX(a->data_cfg_box),
                   prop_row("Unit", a->unit_entry));

    a->warn_entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(a->warn_entry),
                                   "value or '-'");
    gtk_widget_set_tooltip_text(a->warn_entry,
                                "Colour WARN when the displayed value is >= "
                                "this; '-' disables it.");
    g_signal_connect(a->warn_entry, "changed",
                     G_CALLBACK(data_cfg_changed), a);
    gtk_box_append(GTK_BOX(a->data_cfg_box),
                   prop_row("Warn at", a->warn_entry));

    a->error_entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(a->error_entry),
                                   "value or '-'");
    gtk_widget_set_tooltip_text(a->error_entry,
                                "Colour ERROR when the displayed value is >= "
                                "this; '-' disables it.");
    g_signal_connect(a->error_entry, "changed",
                     G_CALLBACK(data_cfg_changed), a);
    gtk_box_append(GTK_BOX(a->data_cfg_box),
                   prop_row("Error at", a->error_entry));

    a->stale_spin = gtk_spin_button_new_with_range(0, 3600, 1);
    gtk_spin_button_set_numeric(GTK_SPIN_BUTTON(a->stale_spin), TRUE);
    gtk_widget_set_tooltip_text(
        a->stale_spin,
        "After this many seconds without a new snapshot the value is shown "
        "as STALE (0 = off).");
    g_signal_connect(a->stale_spin, "value-changed",
                     G_CALLBACK(data_cfg_changed), a);
    gtk_box_append(GTK_BOX(a->data_cfg_box),
                   prop_row("Stale s", a->stale_spin));

    a->offline_entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(a->offline_entry),
                                   "NO DATA");
    gtk_widget_set_tooltip_text(a->offline_entry,
                                "Text shown when the bound source has no "
                                "data; blank uses --.");
    g_signal_connect(a->offline_entry, "changed",
                     G_CALLBACK(data_cfg_changed), a);
    gtk_box_append(GTK_BOX(a->data_cfg_box),
                   prop_row("Offline", a->offline_entry));
    gtk_box_append(GTK_BOX(a->inspector_box), a->data_cfg_box);

    gtk_box_append(GTK_BOX(a->inspector_box), section_label("Layer"));
    a->visible_switch = gtk_switch_new();
    g_signal_connect(a->visible_switch, "notify::active",
                     G_CALLBACK(visible_changed), a);
    gtk_box_append(GTK_BOX(a->inspector_box),
                   prop_row("Visible", a->visible_switch));
    GtkWidget *zrow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *up = gtk_button_new_with_label("Bring forward");
    GtkWidget *down = gtk_button_new_with_label("Send back");
    gtk_widget_set_hexpand(up, TRUE);
    gtk_widget_set_hexpand(down, TRUE);
    g_signal_connect(up, "clicked", G_CALLBACK(raise_widget), a);
    g_signal_connect(down, "clicked", G_CALLBACK(lower_widget), a);
    gtk_box_append(GTK_BOX(zrow), up);
    gtk_box_append(GTK_BOX(zrow), down);
    gtk_box_append(GTK_BOX(a->inspector_box), zrow);

    GtkWidget *actions = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    a->dup_widget_btn = gtk_button_new_with_label("Duplicate");
    a->del_widget_btn = gtk_button_new_with_label("Delete");
    gtk_widget_add_css_class(a->del_widget_btn, "destructive-action");
    gtk_widget_set_hexpand(a->dup_widget_btn, TRUE);
    gtk_widget_set_hexpand(a->del_widget_btn, TRUE);
    g_signal_connect(a->dup_widget_btn, "clicked",
                     G_CALLBACK(duplicate_widget), a);
    g_signal_connect(a->del_widget_btn, "clicked",
                     G_CALLBACK(delete_widget), a);
    gtk_box_append(GTK_BOX(actions), a->dup_widget_btn);
    gtk_box_append(GTK_BOX(actions), a->del_widget_btn);
    gtk_box_append(GTK_BOX(a->inspector_box), actions);

    gtk_widget_set_visible(a->inspector_box, FALSE);
    return scroll;
}

static void bottom_toggle_clicked(GtkButton *b, gpointer data)
{
    (void)b;
    App *a = data;
    a->bottom_open = !a->bottom_open;
    gtk_widget_set_visible(a->bottom_nb, a->bottom_open);
    gtk_button_set_icon_name(GTK_BUTTON(a->bottom_toggle),
                             a->bottom_open ? "pan-down-symbolic"
                                            : "pan-up-symbolic");
    gtk_widget_set_tooltip_text(GTK_WIDGET(a->bottom_toggle),
                                a->bottom_open
                                    ? "Collapse Console / Problems / Resources"
                                    : "Expand Console / Problems / Resources");
}

static GtkWidget *build_bottom(App *a)
{
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(box, "bottom-panel");

    GtkWidget *head = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_add_css_class(head, "subbar");
    gtk_widget_set_margin_start(head, 8);
    gtk_widget_set_margin_end(head, 6);
    GtkWidget *title = section_label("Console · Problems · Resources");
    gtk_widget_set_hexpand(title, TRUE);
    gtk_box_append(GTK_BOX(head), title);
    a->bottom_toggle = icon_button("pan-up-symbolic",
                                   "Expand Console / Problems / Resources");
    g_signal_connect(a->bottom_toggle, "clicked",
                     G_CALLBACK(bottom_toggle_clicked), a);
    gtk_box_append(GTK_BOX(head), a->bottom_toggle);
    gtk_box_append(GTK_BOX(box), head);

    GtkWidget *nb = gtk_notebook_new();
    a->bottom_nb = nb;
    gtk_notebook_set_tab_pos(GTK_NOTEBOOK(nb), GTK_POS_TOP);
    gtk_widget_set_size_request(nb, -1, 150);
    /* Fill the whole dock; otherwise the console keeps only its natural
     * three-line height and leaves dead space above the status strip. */
    gtk_widget_set_vexpand(nb, TRUE);
    a->console_view = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(a->console_view), FALSE);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(a->console_view), TRUE);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(a->console_view),
                                GTK_WRAP_WORD_CHAR);
    GtkWidget *s1 = gtk_scrolled_window_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(s1), a->console_view);
    gtk_notebook_append_page(GTK_NOTEBOOK(nb), s1,
                             gtk_label_new("Console"));
    a->problems_view = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(a->problems_view), FALSE);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(a->problems_view),
                                GTK_WRAP_WORD_CHAR);
    GtkWidget *s2 = gtk_scrolled_window_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(s2), a->problems_view);
    gtk_notebook_append_page(GTK_NOTEBOOK(nb), s2,
                             gtk_label_new("Problems"));
    a->resources_view = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(a->resources_view), FALSE);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(a->resources_view), TRUE);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(a->resources_view),
                                GTK_WRAP_WORD_CHAR);
    GtkWidget *s3 = gtk_scrolled_window_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(s3), a->resources_view);
    gtk_notebook_append_page(GTK_NOTEBOOK(nb), s3,
                             gtk_label_new("Resources"));
    gtk_box_append(GTK_BOX(box), nb);
    /* Collapsed by default: the workspace keeps the full height until the
     * user asks for the output dock. */
    gtk_widget_set_visible(nb, a->bottom_open);

    GtkWidget *strip = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 16);
    gtk_widget_add_css_class(strip, "status-strip");
    a->status_message = label_new("", "muted");
    gtk_widget_set_hexpand(a->status_message, TRUE);
    /* A long message must never increase the window's minimum width: doing
     * so resizes the window, reshuffles the panes and makes the centred
     * panel appear to slide sideways.  Ellipsize instead. */
    gtk_label_set_ellipsize(GTK_LABEL(a->status_message), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars(GTK_LABEL(a->status_message), 48);
    gtk_box_append(GTK_BOX(strip), a->status_message);
    a->status_device = label_new("Disconnected", "muted");
    a->status_version = label_new("Device unknown", "muted");
    a->status_screen = label_new("", "muted");
    a->status_sync = label_new("Last sync never", "muted");
    GtkWidget *status_ellipsis[] = { a->status_device, a->status_version,
                                     a->status_screen, a->status_sync };
    for (size_t i = 0; i < G_N_ELEMENTS(status_ellipsis); i++) {
        gtk_label_set_ellipsize(GTK_LABEL(status_ellipsis[i]),
                                PANGO_ELLIPSIZE_END);
        gtk_label_set_max_width_chars(GTK_LABEL(status_ellipsis[i]), 24);
    }
    gtk_box_append(GTK_BOX(strip), a->status_device);
    gtk_box_append(GTK_BOX(strip), a->status_version);
    gtk_box_append(GTK_BOX(strip), a->status_screen);
    gtk_box_append(GTK_BOX(strip), a->status_sync);
    gtk_box_append(GTK_BOX(box), strip);
    return box;
}

static void save_clicked(GtkButton *b, gpointer data)
{
    (void)b;
    App *a = data;
    if (!a->doc.doc.name[0]) {
        problem(a, "No page is open");
        return;
    }
    if (studio_model_save(&a->doc) == 0) {
        log_line(a, "Saved %s", a->doc.doc.name);
        refresh_all(a);
        /* Saving is not syncing: still confirm through the daemon. */
        sync_start(a);
    } else {
        problem(a, "Save failed (check the page name and permissions)");
    }
}

static void undo_clicked(GtkButton *b, gpointer data)
{
    (void)b;
    App *a = data;
    if (studio_model_undo(&a->doc) != 0)
        return;
    if (a->sel >= a->doc.doc.count)
        a->sel = -1;
    refresh_all(a);
    log_line(a, "Undo");
}

static void redo_clicked(GtkButton *b, gpointer data)
{
    (void)b;
    App *a = data;
    if (studio_model_redo(&a->doc) != 0)
        return;
    if (a->sel >= a->doc.doc.count)
        a->sel = -1;
    refresh_all(a);
    log_line(a, "Redo");
}

static GtkWidget *build_toolbar(App *a)
{
    GtkWidget *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_add_css_class(bar, "toolbar");
    a->page_title = label_new("", "page-title");
    gtk_box_append(GTK_BOX(bar), a->page_title);
    a->dirty_label = label_new("", "muted");
    gtk_box_append(GTK_BOX(bar), a->dirty_label);

    GtkWidget *sp = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_hexpand(sp, TRUE);
    gtk_box_append(GTK_BOX(bar), sp);

    /* A save action should be unmistakable: the floppy glyph plus the word,
     * not a bare arrow that reads as "download". */
    GtkWidget *savebox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 5);
    GtkWidget *saveicon =
        gtk_image_new_from_icon_name("document-save-symbolic");
    gtk_image_set_pixel_size(GTK_IMAGE(saveicon), 16);
    gtk_box_append(GTK_BOX(savebox), saveicon);
    gtk_box_append(GTK_BOX(savebox), gtk_label_new("Save"));
    a->save_btn = gtk_button_new();
    gtk_button_set_child(GTK_BUTTON(a->save_btn), savebox);
    gtk_widget_add_css_class(a->save_btn, "flat");
    gtk_widget_set_tooltip_text(
        a->save_btn, "Save the page to disk and sync it to the panel (Ctrl+S). "
                     "This is not an export or download.");
    a->undo_btn = icon_button("edit-undo-symbolic", "Undo (Ctrl+Z)");
    a->redo_btn = icon_button("edit-redo-symbolic", "Redo (Ctrl+Shift+Z)");
    gtk_box_append(GTK_BOX(bar), a->save_btn);
    gtk_box_append(GTK_BOX(bar), a->undo_btn);
    gtk_box_append(GTK_BOX(bar), a->redo_btn);
    g_signal_connect(a->save_btn, "clicked", G_CALLBACK(save_clicked), a);
    g_signal_connect(a->undo_btn, "clicked", G_CALLBACK(undo_clicked), a);
    g_signal_connect(a->redo_btn, "clicked", G_CALLBACK(redo_clicked), a);

    /* One theme control drives the GTK shell, the LVGL preview and the
     * panel.  The label names the mode that is currently active. */
    a->theme_btn = gtk_button_new_with_label(a->studio_dark ? "Dark" : "Light");
    gtk_widget_add_css_class(a->theme_btn, "flat");
    gtk_widget_set_tooltip_text(a->theme_btn,
                                "Switch Studio, the preview and the device "
                                "between light and dark together");
    g_signal_connect(a->theme_btn, "clicked", G_CALLBACK(theme_toggled), a);
    gtk_box_append(GTK_BOX(bar), a->theme_btn);

    GtkWidget *connbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    a->conn_dot = label_new("●", "dot-idle");
    a->conn_label = label_new("Disconnected", "muted");
    gtk_box_append(GTK_BOX(connbox), a->conn_dot);
    gtk_box_append(GTK_BOX(connbox), a->conn_label);
    gtk_box_append(GTK_BOX(bar), connbox);
    return bar;
}

static GtkWidget *build_screen_workspace(App *a)
{
    GtkWidget *outer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_box_append(GTK_BOX(outer), build_toolbar(a));
    GtkWidget *paned = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_widget_set_vexpand(paned, TRUE);
    gtk_paned_set_start_child(GTK_PANED(paned), build_page_panel(a));
    gtk_paned_set_resize_start_child(GTK_PANED(paned), FALSE);
    gtk_paned_set_shrink_start_child(GTK_PANED(paned), FALSE);
    GtkWidget *center = gtk_paned_new(GTK_ORIENTATION_VERTICAL);
    gtk_paned_set_start_child(GTK_PANED(center), build_canvas_area(a));
    gtk_paned_set_resize_start_child(GTK_PANED(center), TRUE);
    gtk_paned_set_shrink_start_child(GTK_PANED(center), FALSE);
    gtk_paned_set_end_child(GTK_PANED(center), build_bottom(a));
    gtk_paned_set_resize_end_child(GTK_PANED(center), FALSE);
    gtk_paned_set_shrink_end_child(GTK_PANED(center), TRUE);
    gtk_paned_set_position(GTK_PANED(center), 570);
    gtk_paned_set_end_child(GTK_PANED(paned), center);
    gtk_paned_set_position(GTK_PANED(paned), 280);
    /* Inspector is a sibling of the center column inside a third pane. */
    GtkWidget *row = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_widget_set_vexpand(row, TRUE);
    gtk_paned_set_start_child(GTK_PANED(row), paned);
    gtk_paned_set_end_child(GTK_PANED(row), build_inspector(a));
    gtk_paned_set_resize_end_child(GTK_PANED(row), FALSE);
    gtk_paned_set_shrink_end_child(GTK_PANED(row), FALSE);
    gtk_paned_set_position(GTK_PANED(row), 900);
    gtk_box_append(GTK_BOX(outer), row);
    return outer;
}

/* Local presentation settings (settings.conf).  They belong to the device,
 * not to Studio's own preferences, so both reading and writing go through
 * echodashctl; the daemon and the weather provider re-read the file. */
static void settings_local_load(App *a)
{
    if (!a->local_device) {
        if (a->settings_local_status)
            gtk_label_set_text(GTK_LABEL(a->settings_local_status),
                               "Local settings need the Echo Nano device.");
        return;
    }
    char *out = NULL, *err = NULL;
    int rc = run_local(ECHODASHCTL " settings get", &out, &err);
    char page[32] = "", timefmt[8] = "24h", datefmt[8] = "ymd",
         units[12] = "metric";
    int refresh = 600;
    if (rc == 0 && out) {
        char *line = out;
        while (line && *line) {
            char *nl = strchr(line, '\n');
            if (nl)
                *nl = 0;
            if (!strncmp(line, "default_page=", 13))
                snprintf(page, sizeof(page), "%s", line + 13);
            else if (!strncmp(line, "refresh_seconds=", 16))
                refresh = atoi(line + 16);
            else if (!strncmp(line, "time_format=", 12))
                snprintf(timefmt, sizeof(timefmt), "%s", line + 12);
            else if (!strncmp(line, "date_format=", 12))
                snprintf(datefmt, sizeof(datefmt), "%s", line + 12);
            else if (!strncmp(line, "units=", 6))
                snprintf(units, sizeof(units), "%s", line + 6);
            line = nl ? nl + 1 : NULL;
        }
    }
    if (a->settings_default_dd) {
        /* The default page is one of the editable documents in PAGES. */
        char names[64][STUDIO_NAME_MAX];
        int n = studio_model_list(&a->doc, names, 64);
        int sel = 0;
        for (int i = 0; i < n; i++)
            if (!strcmp(names[i], page))
                sel = i + 1;
        gtk_drop_down_set_selected(GTK_DROP_DOWN(a->settings_default_dd), sel);
    }
    if (a->settings_refresh_spin) {
        int minutes = refresh / 60;
        if (minutes < 1)
            minutes = 1;
        if (minutes > 1440)
            minutes = 1440;
        gtk_spin_button_set_value(GTK_SPIN_BUTTON(a->settings_refresh_spin),
                                  minutes);
    }
    if (a->settings_time_dd)
        gtk_drop_down_set_selected(GTK_DROP_DOWN(a->settings_time_dd),
                                   strcmp(timefmt, "12h") ? 0 : 1);
    if (a->settings_date_dd)
        gtk_drop_down_set_selected(GTK_DROP_DOWN(a->settings_date_dd),
                                   !strcmp(datefmt, "dmy")   ? 1
                                   : !strcmp(datefmt, "mdy") ? 2
                                                             : 0);
    if (a->settings_units_dd)
        gtk_drop_down_set_selected(GTK_DROP_DOWN(a->settings_units_dd),
                                   !strcmp(units, "imperial") ? 1 : 0);
    if (a->settings_local_status) {
        gtk_label_set_text(GTK_LABEL(a->settings_local_status),
                           rc == 0 ? "Read from the device's settings.conf."
                                   : "Could not read the device settings.");
        gtk_widget_remove_css_class(a->settings_local_status, "dirty");
        if (rc != 0)
            gtk_widget_add_css_class(a->settings_local_status, "dirty");
    }
    g_free(out);
    g_free(err);
}

static int settings_set_one(App *a, const char *key, const char *value)
{
    gchar *qk = g_shell_quote(key);
    gchar *qv = g_shell_quote(value);
    char *cmd = g_strdup_printf("%s settings set %s %s", ECHODASHCTL, qk, qv);
    char *out = NULL, *err = NULL;
    int rc = run_local(cmd, &out, &err);
    if (rc != 0)
        problem(a, "Could not save %s: %s", key,
                err && *err ? err : "echodashctl rejected the value");
    g_free(cmd);
    g_free(qk);
    g_free(qv);
    g_free(out);
    g_free(err);
    return rc;
}

static void settings_local_save(App *a)
{
    if (!a->local_device) {
        problem(a, "Local settings need the Echo Nano device.");
        return;
    }
    int sel = a->settings_default_dd
                  ? (int)gtk_drop_down_get_selected(
                        GTK_DROP_DOWN(a->settings_default_dd))
                  : 0;
    char names[64][STUDIO_NAME_MAX];
    int n = studio_model_list(&a->doc, names, 64);
    const char *page = sel > 0 && sel <= n ? names[sel - 1] : "";
    int minutes = a->settings_refresh_spin
                      ? (int)gtk_spin_button_get_value(
                            GTK_SPIN_BUTTON(a->settings_refresh_spin))
                      : 10;
    char seconds[24];
    snprintf(seconds, sizeof(seconds), "%d", minutes * 60);
    static const char *const tf[] = { "24h", "12h" };
    static const char *const df[] = { "ymd", "dmy", "mdy" };
    static const char *const un[] = { "metric", "imperial" };
    int tsel = a->settings_time_dd
                   ? (int)gtk_drop_down_get_selected(
                         GTK_DROP_DOWN(a->settings_time_dd))
                   : 0;
    int dsel = a->settings_date_dd
                   ? (int)gtk_drop_down_get_selected(
                         GTK_DROP_DOWN(a->settings_date_dd))
                   : 0;
    int usel = a->settings_units_dd
                   ? (int)gtk_drop_down_get_selected(
                         GTK_DROP_DOWN(a->settings_units_dd))
                   : 0;
    int rc = settings_set_one(a, "default_page", page);
    rc |= settings_set_one(a, "refresh_seconds", seconds);
    rc |= settings_set_one(a, "time_format", tf[tsel < 2 ? tsel : 0]);
    rc |= settings_set_one(a, "date_format", df[dsel < 3 ? dsel : 0]);
    rc |= settings_set_one(a, "units", un[usel < 2 ? usel : 0]);
    if (a->settings_local_status) {
        gtk_label_set_text(GTK_LABEL(a->settings_local_status),
                           rc == 0 ? "Saved on the device. Time/date and units "
                                     "apply on the next sample; the weather "
                                     "period applies to the next schedule."
                                   : "Some local settings were not saved.");
        gtk_widget_remove_css_class(a->settings_local_status, "muted");
        gtk_widget_remove_css_class(a->settings_local_status, "dirty");
        gtk_widget_add_css_class(a->settings_local_status,
                                 rc == 0 ? "muted" : "dirty");
    }
    if (rc == 0)
        log_line(a, "Local settings saved: page=%s, refresh=%s s, %s, %s, %s",
                 page[0] ? page : "last", seconds, tf[tsel < 2 ? tsel : 0],
                 df[dsel < 3 ? dsel : 0], un[usel < 2 ? usel : 0]);
}

static void settings_local_save_clicked(GtkButton *b, gpointer data)
{
    (void)b;
    settings_local_save(data);
}

/* Weather location lives in the daemon's state directory, not in Studio's
 * config: it describes this device and the daemon reads it directly.  The
 * page shows what the device currently uses, and changing it goes through
 * echodashctl so the same validation runs as on the command line. */
static void settings_weather_load(App *a)
{
    char mode[16] = "auto", place[40] = "";
    double lat = 0, lon = 0;
    char *data = NULL;
    if (g_file_get_contents(ECHO_STATE_DIR "/weather.conf", &data, NULL, NULL)) {
        char *line = data;
        while (line && *line) {
            char *nl = strchr(line, '\n');
            if (nl)
                *nl = 0;
            if (!strncmp(line, "mode=", 5))
                snprintf(mode, sizeof(mode), "%s", line + 5);
            else if (!strncmp(line, "latitude=", 9))
                lat = atof(line + 9);
            else if (!strncmp(line, "longitude=", 10))
                lon = atof(line + 10);
            else if (!strncmp(line, "place=", 6))
                snprintf(place, sizeof(place), "%s", line + 6);
            line = nl ? nl + 1 : NULL;
        }
        g_free(data);
    }
    if (a->weather_auto_radio) {
        int manual = !strcmp(mode, "manual");
        gtk_check_button_set_active(GTK_CHECK_BUTTON(a->weather_auto_radio),
                                    manual ? FALSE : TRUE);
        gtk_check_button_set_active(GTK_CHECK_BUTTON(a->weather_manual_radio),
                                    manual ? TRUE : FALSE);
        char buf[32];
        snprintf(buf, sizeof(buf), lat ? "%.4f" : "", lat);
        gtk_editable_set_text(GTK_EDITABLE(a->weather_lat), buf);
        snprintf(buf, sizeof(buf), lon ? "%.4f" : "", lon);
        gtk_editable_set_text(GTK_EDITABLE(a->weather_lon), buf);
        gtk_editable_set_text(GTK_EDITABLE(a->weather_place), place);
    }
    settings_weather_status(a);
}

static void settings_weather_status(App *a)
{
    if (!a->settings_weather_status)
        return;
    char *out = NULL, *err = NULL;
    int rc = run_local(ECHODASHCTL " weather status 2>&1", &out, &err);
    char state[32] = "", place[40] = "", temp[32] = "", updated[32] = "";
    char provider[24] = "caiyun", token[24] = "", last_success[32] = "";
    char mode[16] = "", coordsys[16] = "", error[128] = "";
    if (out) {
        char *line = out;
        while (line && *line) {
            char *nl = strchr(line, '\n');
            if (nl)
                *nl = 0;
            if (!strncmp(line, "state=", 6))
                snprintf(state, sizeof(state), "%s", line + 6);
            else if (!strncmp(line, "place=", 6))
                snprintf(place, sizeof(place), "%s", line + 6);
            else if (!strncmp(line, "temp=", 5))
                snprintf(temp, sizeof(temp), "%s", line + 5);
            else if (!strncmp(line, "updated=", 8))
                snprintf(updated, sizeof(updated), "%s", line + 8);
            else if (!strncmp(line, "provider=", 9))
                snprintf(provider, sizeof(provider), "%s", line + 9);
            else if (!strncmp(line, "token=", 6))
                snprintf(token, sizeof(token), "%s", line + 6);
            else if (!strncmp(line, "last_success=", 13))
                snprintf(last_success, sizeof(last_success), "%s", line + 13);
            else if (!strncmp(line, "mode=", 5))
                snprintf(mode, sizeof(mode), "%s", line + 5);
            else if (!strncmp(line, "coordsys=", 9))
                snprintf(coordsys, sizeof(coordsys), "%s", line + 9);
            else if (!strncmp(line, "error=", 6))
                snprintf(error, sizeof(error), "%s", line + 6);
            line = nl ? nl + 1 : NULL;
        }
    }
    char text[320];
    if (rc == 0 && state[0]) {
        snprintf(text, sizeof(text), "%s · %s · token %s%s%s%s%s%s%s", provider,
                 state, token[0] ? token : "unknown",
                 temp[0] ? " · " : "", temp,
                 updated[0] ? " · updated " : "", updated,
                 error[0] && strcmp(state, "LIVE") ? " · " : "",
                 error[0] && strcmp(state, "LIVE") ? error : "");
    } else {
        snprintf(text, sizeof(text), "Weather unavailable: %s",
                 error[0] ? error : (err && *err ? err : "no reply"));
    }
    gtk_label_set_text(GTK_LABEL(a->settings_weather_status), text);
    gtk_widget_remove_css_class(a->settings_weather_status, "muted");
    gtk_widget_remove_css_class(a->settings_weather_status, "dirty");
    gtk_widget_add_css_class(a->settings_weather_status,
                             rc == 0 && !strcmp(state, "LIVE") ? "muted"
                                                                : "dirty");

    if (a->weather_location_label) {
        char loc[160];
        snprintf(loc, sizeof(loc), "Location  %s · %s%s%s",
                 place[0] ? place : "not resolved yet",
                 !strcmp(mode, "manual") ? "manual" : "automatic",
                 coordsys[0] ? " · " : "", coordsys);
        gtk_label_set_text(GTK_LABEL(a->weather_location_label), loc);
    }
    if (a->weather_last_success) {
        char last[96];
        if (last_success[0])
            snprintf(last, sizeof(last), "Last successful update  %s",
                     last_success);
        else
            snprintf(last, sizeof(last), "Last successful update  never");
        gtk_label_set_text(GTK_LABEL(a->weather_last_success), last);
    }
    g_free(out);
    g_free(err);
}

/* The daemon applies a weather change on its next one-second loop, and a
 * fetch can take a few more seconds.  Poll for a bounded time so the
 * section shows the applied reading rather than the previous one. */
static void weather_status_poll(App *a)
{
    char *before = g_strdup(
        gtk_label_get_text(GTK_LABEL(a->settings_weather_status)));
    settings_weather_status(a);
    for (int i = 0; i < 16; i++) {
        if (g_strcmp0(before, gtk_label_get_text(
                                 GTK_LABEL(a->settings_weather_status))) != 0)
            break;
        g_usleep(250000);
        settings_weather_status(a);
    }
    g_free(before);
}

static void weather_refresh_clicked(GtkButton *b, gpointer data)
{
    App *a = data;
    (void)b;
    run_local(ECHODASHCTL " weather refresh", NULL, NULL);
    weather_status_poll(a);
}

static void weather_apply_clicked(GtkButton *b, gpointer data)
{
    App *a = data;
    (void)b;
    if (gtk_check_button_get_active(GTK_CHECK_BUTTON(a->weather_auto_radio))) {
        char *out = NULL, *err = NULL;
        int rc = run_local(ECHODASHCTL " weather auto", &out, &err);
        if (rc != 0)
            problem(a, "Could not switch weather to automatic: %s",
                    err && *err ? err : "echodashctl failed");
        g_free(out);
        g_free(err);
    } else {
        const char *lat = gtk_editable_get_text(GTK_EDITABLE(a->weather_lat));
        const char *lon = gtk_editable_get_text(GTK_EDITABLE(a->weather_lon));
        const char *place =
            gtk_editable_get_text(GTK_EDITABLE(a->weather_place));
        if (!lat[0] || !lon[0]) {
            settings_note(a, 0, "Manual weather needs both latitude and longitude.");
            return;
        }
        gchar *qlat = g_shell_quote(lat);
        gchar *qlon = g_shell_quote(lon);
        gchar *qplace = g_shell_quote(place && place[0] ? place : "");
        char *cmd = g_strdup_printf("%s weather set %s %s %s",
                                    ECHODASHCTL, qlat, qlon, qplace);
        char *out = NULL, *err = NULL;
        int rc = run_local(cmd, &out, &err);
        if (rc != 0)
            problem(a, "Could not save weather location: %s",
                    err && *err ? err : "echodashctl failed");
        g_free(cmd);
        g_free(qlat);
        g_free(qlon);
        g_free(qplace);
        g_free(out);
        g_free(err);
    }
    weather_status_poll(a);
}

/* --------------------------------------------------- weather API key (Studio)
 *
 * The stored key is write-only from Studio's point of view: the entry starts
 * empty, is applied through stdin so it never appears in any process argv,
 * and is wiped from the widget as soon as it has been handed over.  Neither
 * the daemon nor or this window ever prints the value back. */
static void weather_token_show_toggled(GtkToggleButton *b, gpointer data)
{
    App *a = data;
    gboolean shown = gtk_toggle_button_get_active(b);
    gtk_entry_set_visibility(GTK_ENTRY(a->weather_token_entry), shown);
    gtk_button_set_label(GTK_BUTTON(b), shown ? "Hide" : "Show");
}

static void weather_token_note(App *a, const char *text, int good)
{
    if (!a->weather_token_status)
        return;
    gtk_label_set_text(GTK_LABEL(a->weather_token_status), text);
    gtk_widget_remove_css_class(a->weather_token_status, "muted");
    gtk_widget_remove_css_class(a->weather_token_status, "dirty");
    gtk_widget_add_css_class(a->weather_token_status, good ? "muted" : "dirty");
}

static void weather_token_save_clicked(GtkButton *b, gpointer data)
{
    App *a = data;
    (void)b;
    const char *raw =
        gtk_editable_get_text(GTK_EDITABLE(a->weather_token_entry));
    char token[96];
    snprintf(token, sizeof(token), "%s", raw ? raw : "");
    size_t n = strlen(token);
    while (n && (token[n - 1] == '\n' || token[n - 1] == '\r' ||
                 token[n - 1] == ' ' || token[n - 1] == '\t'))
        token[--n] = 0;
    if (!n) {
        weather_token_note(a, "Enter the Caiyun API token first.", 0);
        return;
    }
    char *out = NULL, *err = NULL;
    int rc = run_local_stdin(ECHODASHCTL " weather token -", token, &out, &err);
    memset(token, 0, sizeof(token));
    gtk_editable_set_text(GTK_EDITABLE(a->weather_token_entry), "");
    gtk_entry_set_visibility(GTK_ENTRY(a->weather_token_entry), FALSE);
    if (a->weather_token_show_btn) {
        gtk_toggle_button_set_active(
            GTK_TOGGLE_BUTTON(a->weather_token_show_btn), FALSE);
        gtk_button_set_label(GTK_BUTTON(a->weather_token_show_btn), "Show");
    }
    if (rc != 0) {
        char msg[256];
        snprintf(msg, sizeof(msg), "Token not saved: %s",
                 err && *err ? err : "echodashctl failed");
        weather_token_note(a, msg, 0);
    } else {
        weather_token_note(a, "Token saved (stored 0640, never displayed).",
                           1);
    }
    g_free(out);
    g_free(err);
    weather_status_poll(a);
}

static void weather_token_clear_clicked(GtkButton *b, gpointer data)
{
    App *a = data;
    (void)b;
    char *out = NULL, *err = NULL;
    int rc = run_local(ECHODASHCTL " weather token clear", &out, &err);
    if (rc != 0) {
        char msg[256];
        snprintf(msg, sizeof(msg), "Could not clear the token: %s",
                 err && *err ? err : "echodashctl failed");
        weather_token_note(a, msg, 0);
    } else {
        weather_token_note(a, "Token cleared; weather is UNCONFIGURED.", 1);
    }
    g_free(out);
    g_free(err);
    weather_status_poll(a);
}

/* "Test connection" makes one real Caiyun request.  curl can take up to its
 * timeout, so it runs on a worker thread and the label is updated from the
 * main loop; the window never blocks on the network. */
typedef struct {
    App *a;
    char *text;
    int good;
} WeatherTestResult;

static gboolean weather_test_done(gpointer p)
{
    WeatherTestResult *r = p;
    weather_token_note(r->a, r->text, r->good);
    settings_weather_status(r->a);
    g_free(r->text);
    g_free(r);
    return G_SOURCE_REMOVE;
}

static gpointer weather_test_thread(gpointer p)
{
    App *a = p;
    char *out = NULL, *err = NULL;
    int rc = run_local(ECHODASHCTL " weather test 2>&1", &out, &err);
    WeatherTestResult *r = g_new0(WeatherTestResult, 1);
    r->a = a;
    r->good = rc == 0;
    char clean[220];
    const char *src = out && *out ? out : (err && *err ? err : "no reply");
    snprintf(clean, sizeof(clean), "%s", src);
    for (char *q = clean; *q; q++)
        if (*q == '\n' || *q == '\r')
            *q = ' ';
    char *end = clean + strlen(clean);
    while (end > clean && end[-1] == ' ')
        *--end = 0;
    char msg[256];
    snprintf(msg, sizeof(msg), "%s%s",
             r->good ? "Test result: " : "Test failed: ", clean);
    r->text = g_strdup(msg);
    g_idle_add(weather_test_done, r);
    g_free(out);
    g_free(err);
    return NULL;
}

static void weather_test_clicked(GtkButton *b, gpointer data)
{
    App *a = data;
    (void)b;
    weather_token_note(a, "Contacting Caiyun…", 1);
    g_thread_unref(g_thread_new("weather-test", weather_test_thread, a));
}

static GtkWidget *build_settings(App *a)
{
    GtkWidget *scroll = gtk_scrolled_window_new();
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_widget_set_margin_start(box, 28);
    gtk_widget_set_margin_end(box, 28);
    gtk_widget_set_margin_top(box, 22);
    gtk_widget_set_margin_bottom(box, 22);
    /* A settings form reads badly when its entries stretch the full window;
     * keep the content on a comfortable fixed column. */
    gtk_widget_set_halign(box, GTK_ALIGN_START);
    gtk_widget_set_size_request(box, 620, -1);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), box);

    gtk_box_append(GTK_BOX(box), label_new("Settings", "page-title"));
    gtk_box_append(GTK_BOX(box),
                   label_new("Everything here is local to this Echo Nano. "
                             "Studio saves pages under your home directory and "
                             "synchronises the panel through the installed "
                             "echodashctl; it never writes the daemon, the "
                             "templates or the IMU calibration.",
                             "muted"));

    gtk_box_append(GTK_BOX(box), section_label("General"));
    gtk_box_append(GTK_BOX(box),
                   label_new("The theme button in the toolbar switches Studio, "
                             "the LVGL preview and the panel together, and is "
                             "saved automatically.", "muted"));
    gtk_box_append(GTK_BOX(box),
                   label_new("Live sync: an edit updates the canvas, then after "
                             "700 ms of quiet it is saved, validated and applied. "
                             "One screen transaction runs at a time; newer edits "
                             "coalesce. A failed apply leaves your edit in place "
                             "and keeps the last confirmed screen on the panel.",
                             "muted"));

    gtk_box_append(GTK_BOX(box), section_label("Display"));
    gtk_box_append(GTK_BOX(box),
                   label_new("Panel        NV3007, 142 × 428 visible pixels\n"
                             "GRAM         168 × 428 (X offset 12)\n"
                             "Bus          SPI3 / spidev3.0, RGB565\n"
                             "Renderer     LVGL 9.3 through echo-nano-display",
                             "muted"));
    GtkWidget *dactions = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    a->settings_theme_btn = gtk_button_new_with_label("Switch theme");
    g_signal_connect(a->settings_theme_btn, "clicked",
                     G_CALLBACK(theme_toggled), a);
    gtk_box_append(GTK_BOX(dactions), a->settings_theme_btn);
    a->settings_rot_btn = gtk_button_new_with_label("Rotate panel");
    g_signal_connect(a->settings_rot_btn, "clicked",
                     G_CALLBACK(rotate_clicked), a);
    gtk_box_append(GTK_BOX(dactions), a->settings_rot_btn);
    gtk_box_append(GTK_BOX(box), dactions);
    gtk_box_append(GTK_BOX(box),
                   label_new("Both actions use the same device transaction as "
                             "the toolbar and are confirmed by the display "
                             "daemon.", "dim"));

    gtk_box_append(GTK_BOX(box), section_label("Local"));
    gtk_box_append(GTK_BOX(box),
                   label_new("These values live in /var/lib/echo-nano/"
                             "settings.conf on this device; weather location "
                             "stays in weather.conf.", "muted"));
    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 12);
    gtk_grid_attach(GTK_GRID(grid), label_new("Default page", "muted"), 0, 0,
                    1, 1);
    GtkStringList *page_names = gtk_string_list_new(NULL);
    gtk_string_list_append(page_names, "Last page");
    {
        char docs[64][STUDIO_NAME_MAX];
        int n = studio_model_list(&a->doc, docs, 64);
        for (int i = 0; i < n; i++)
            gtk_string_list_append(page_names, docs[i]);
    }
    a->settings_default_dd = gtk_drop_down_new(G_LIST_MODEL(page_names), NULL);
    gtk_widget_set_size_request(a->settings_default_dd, 180, -1);
    gtk_grid_attach(GTK_GRID(grid), a->settings_default_dd, 1, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), label_new("Weather refresh (minutes)",
                                              "muted"),
                    2, 0, 1, 1);
    a->settings_refresh_spin =
        gtk_spin_button_new_with_range(1, 1440, 1);
    gtk_grid_attach(GTK_GRID(grid), a->settings_refresh_spin, 3, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), label_new("Time format", "muted"), 0, 1,
                    1, 1);
    GtkStringList *time_names = gtk_string_list_new(NULL);
    gtk_string_list_append(time_names, "24-hour");
    gtk_string_list_append(time_names, "12-hour");
    a->settings_time_dd = gtk_drop_down_new(G_LIST_MODEL(time_names), NULL);
    gtk_grid_attach(GTK_GRID(grid), a->settings_time_dd, 1, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), label_new("Date format", "muted"), 2, 1,
                    1, 1);
    GtkStringList *date_names = gtk_string_list_new(NULL);
    gtk_string_list_append(date_names, "YYYY-MM-DD");
    gtk_string_list_append(date_names, "DD/MM/YYYY");
    gtk_string_list_append(date_names, "MM/DD/YYYY");
    a->settings_date_dd = gtk_drop_down_new(G_LIST_MODEL(date_names), NULL);
    gtk_grid_attach(GTK_GRID(grid), a->settings_date_dd, 3, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), label_new("Units", "muted"), 0, 2, 1, 1);
    GtkStringList *unit_names = gtk_string_list_new(NULL);
    gtk_string_list_append(unit_names, "Metric (°C, km/h)");
    gtk_string_list_append(unit_names, "Imperial (°F, mph)");
    a->settings_units_dd = gtk_drop_down_new(G_LIST_MODEL(unit_names), NULL);
    gtk_widget_set_size_request(a->settings_units_dd, 180, -1);
    gtk_grid_attach(GTK_GRID(grid), a->settings_units_dd, 1, 2, 1, 1);
    gtk_box_append(GTK_BOX(box), grid);
    GtkWidget *lactions = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *lsave = gtk_button_new_with_label("Save local settings");
    gtk_widget_add_css_class(lsave, "suggested-action");
    g_signal_connect(lsave, "clicked", G_CALLBACK(settings_local_save_clicked),
                     a);
    gtk_box_append(GTK_BOX(lactions), lsave);
    gtk_box_append(GTK_BOX(box), lactions);
    a->settings_local_status =
        label_new("Local settings not read yet.", "muted");
    gtk_box_append(GTK_BOX(box), a->settings_local_status);

    gtk_box_append(GTK_BOX(box), section_label("Location"));
    gtk_box_append(GTK_BOX(box),
                   label_new("Weather location is stored on this device in "
                             "/var/lib/echo-nano/weather.conf and read by the "
                             "display service.", "muted"));
    a->weather_auto_radio = gtk_check_button_new_with_label(
        "Automatic (approximate, from the public network address)");
    a->weather_manual_radio = gtk_check_button_new_with_label(
        "Manual coordinates");
    gtk_check_button_set_group(GTK_CHECK_BUTTON(a->weather_manual_radio),
                               GTK_CHECK_BUTTON(a->weather_auto_radio));
    gtk_box_append(GTK_BOX(box), a->weather_auto_radio);
    gtk_box_append(GTK_BOX(box), a->weather_manual_radio);
    GtkWidget *coords = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(coords), 6);
    gtk_grid_set_column_spacing(GTK_GRID(coords), 10);
    gtk_grid_attach(GTK_GRID(coords), label_new("Latitude", "muted"), 0, 0, 1, 1);
    a->weather_lat = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(a->weather_lat), "e.g. 31.2304");
    gtk_widget_set_size_request(a->weather_lat, 160, -1);
    gtk_grid_attach(GTK_GRID(coords), a->weather_lat, 1, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(coords), label_new("Longitude", "muted"), 2, 0, 1, 1);
    a->weather_lon = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(a->weather_lon), "e.g. 121.4737");
    gtk_widget_set_size_request(a->weather_lon, 160, -1);
    gtk_grid_attach(GTK_GRID(coords), a->weather_lon, 3, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(coords), label_new("Place name", "muted"), 0, 1, 1, 1);
    a->weather_place = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(a->weather_place), "e.g. Shanghai");
    gtk_grid_attach(GTK_GRID(coords), a->weather_place, 1, 1, 3, 1);
    gtk_box_append(GTK_BOX(box), coords);

    gtk_box_append(GTK_BOX(box), section_label("Weather"));
    gtk_box_append(GTK_BOX(box),
                   label_new("Provider   Caiyun Weather (彩云天气) · API v2.6 · "
                             "free-tier realtime and daily endpoints only",
                             "muted"));
    GtkWidget *tgrid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(tgrid), 6);
    gtk_grid_set_column_spacing(GTK_GRID(tgrid), 8);
    gtk_grid_attach(GTK_GRID(tgrid), label_new("API token", "muted"), 0, 0, 1,
                    1);
    a->weather_token_entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(a->weather_token_entry),
                                   "paste the Caiyun token (hidden)");
    gtk_entry_set_visibility(GTK_ENTRY(a->weather_token_entry), FALSE);
    gtk_widget_set_size_request(a->weather_token_entry, 280, -1);
    gtk_grid_attach(GTK_GRID(tgrid), a->weather_token_entry, 1, 0, 1, 1);
    a->weather_token_show_btn = gtk_toggle_button_new_with_label("Show");
    g_signal_connect(a->weather_token_show_btn, "toggled",
                     G_CALLBACK(weather_token_show_toggled), a);
    gtk_grid_attach(GTK_GRID(tgrid), a->weather_token_show_btn, 2, 0, 1, 1);
    gtk_box_append(GTK_BOX(box), tgrid);
    gtk_box_append(GTK_BOX(box),
                   label_new("The saved token is write-only here: it is sent "
                             "to the daemon on stdin (never argv), stored in "
                             "/var/lib/echo-nano/weather.conf with mode 0640, "
                             "and never printed back.", "dim"));
    GtkWidget *tokens = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *tsave = gtk_button_new_with_label("Save token");
    gtk_widget_add_css_class(tsave, "suggested-action");
    g_signal_connect(tsave, "clicked", G_CALLBACK(weather_token_save_clicked),
                     a);
    gtk_box_append(GTK_BOX(tokens), tsave);
    GtkWidget *ttest = gtk_button_new_with_label("Test connection");
    g_signal_connect(ttest, "clicked", G_CALLBACK(weather_test_clicked), a);
    gtk_box_append(GTK_BOX(tokens), ttest);
    GtkWidget *tclear = gtk_button_new_with_label("Clear token");
    g_signal_connect(tclear, "clicked", G_CALLBACK(weather_token_clear_clicked),
                     a);
    gtk_box_append(GTK_BOX(tokens), tclear);
    gtk_box_append(GTK_BOX(box), tokens);
    a->weather_token_status = label_new("", "muted");
    gtk_box_append(GTK_BOX(box), a->weather_token_status);

    a->settings_weather_status =
        label_new("Weather state not read yet.", "muted");
    gtk_box_append(GTK_BOX(box), a->settings_weather_status);
    a->weather_location_label = label_new("Location  not read yet.", "muted");
    gtk_box_append(GTK_BOX(box), a->weather_location_label);
    a->weather_last_success =
        label_new("Last successful update  not read yet.", "muted");
    gtk_box_append(GTK_BOX(box), a->weather_last_success);
    GtkWidget *wactions = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *wapply = gtk_button_new_with_label("Save location");
    gtk_widget_add_css_class(wapply, "suggested-action");
    g_signal_connect(wapply, "clicked", G_CALLBACK(weather_apply_clicked), a);
    gtk_box_append(GTK_BOX(wactions), wapply);
    GtkWidget *wrefresh = gtk_button_new_with_label("Refresh now");
    g_signal_connect(wrefresh, "clicked", G_CALLBACK(weather_refresh_clicked), a);
    gtk_box_append(GTK_BOX(wactions), wrefresh);
    gtk_box_append(GTK_BOX(box), wactions);
    gtk_box_append(GTK_BOX(box), label_new("Weather data by Caiyun", "dim"));

    gtk_box_append(GTK_BOX(box), section_label("System"));
    a->settings_device = label_new("Checking the local display daemon…", "muted");
    gtk_box_append(GTK_BOX(box), a->settings_device);
    a->settings_version = label_new("Local daemon: unknown", "muted");
    gtk_box_append(GTK_BOX(box), a->settings_version);
    a->settings_diag = label_new("Diagnostics not read yet.", "dim");
    gtk_box_append(GTK_BOX(box), a->settings_diag);

    GtkWidget *actions = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *test = gtk_button_new_with_label("Refresh device");
    gtk_widget_add_css_class(test, "suggested-action");
    g_signal_connect(test, "clicked", G_CALLBACK(test_clicked), a);
    gtk_box_append(GTK_BOX(actions), test);
    GtkWidget *logs = gtk_button_new_with_label("Show recent log");
    g_signal_connect(logs, "clicked", G_CALLBACK(logs_clicked), a);
    gtk_box_append(GTK_BOX(actions), logs);
    gtk_box_append(GTK_BOX(box), actions);
    a->settings_status = label_new("", "muted");
    gtk_widget_set_visible(a->settings_status, FALSE);
    gtk_box_append(GTK_BOX(box), a->settings_status);

    gtk_box_append(GTK_BOX(box), section_label("About"));
    gtk_box_append(GTK_BOX(box),
                   label_new("Echo Nano Studio  ·  Echo Nano 2.0\n"
                             "Screen format v2, local device control\n"
                             "License: project-licensed, see the repository",
                             "muted"));
    settings_weather_load(a);
    settings_local_load(a);
    return scroll;
}

static gboolean nav_switch(GtkButton *b, gpointer data)
{
    App *a = data;
    const char *page = g_object_get_data(G_OBJECT(b), "page");
    if (!page)
        return FALSE;
    gtk_stack_set_visible_child_name(GTK_STACK(a->stack), page);
    gtk_widget_remove_css_class(a->nav_screen, "active");
    gtk_widget_remove_css_class(a->nav_battery, "active");
    gtk_widget_remove_css_class(a->nav_settings, "active");
    gtk_widget_add_css_class(GTK_WIDGET(b), "active");
    if (!strcmp(page, "screen"))
        refresh_all(a);
    else if (!strcmp(page, "battery"))
        studio_battery_refresh(a->battery);
    return FALSE;
}

/* ---------------------------------------------------------------- app */

/* Page documents written by the pre-redesign Studio defaults.  An existing
 * file is upgraded only when its tokens still match one of these exactly, so
 * a page the user has edited or replaced is never overwritten.  The old text
 * is kept here instead of being derived from the new defaults on purpose:
 * the comparison is a precise "this page is still the untouched old
 * template" test. */
static const char *legacy_builtin(const char *name)
{
    if (!strcmp(name, "clock"))
        return "# echo-screen 2\n"
               "screen clock\n"
               "rev 1\n"
               "w clock clock 0 70 142 80 1 0 clock - auto\n"
               "w date text 0 156 142 22 1 1 date - auto\n"
               "w weekday text 0 180 142 22 1 2 weekday - auto\n"
               "w source text 0 402 142 16 1 3 - RTC  ·  LOCAL muted\n";
    if (!strcmp(name, "weather"))
        return "# echo-screen 2\n"
               "screen weather\n"
               "rev 2\n"
               "w hero weather 6 22 130 168 1 0 weather_temp WEATHER auto\n"
               "w div1 divider 6 194 130 8 1 1 - - auto\n"
               "w hum metric 6 204 130 32 1 2 weather_humidity Humidity auto\n"
               "w wind metric 6 240 130 34 1 3 weather_wind Wind auto\n"
               "w upd metric 6 276 130 32 1 4 weather_updated Updated auto\n"
               "w note text 6 336 130 30 1 6 weather_error - muted\n";
    if (!strcmp(name, "todo"))
        return "# echo-screen 2\n"
               "screen todo\n"
               "rev 1\n"
               "w title text 0 0 142 20 1 0 - TODAY text\n"
               "w date text 0 20 142 20 1 1 date - auto\n"
               "w progress text 0 46 142 24 1 2 - 0 / 0 accent\n"
               "w empty text 4 84 134 22 1 3 - NO TASKS auto\n"
               "w source text 0 402 142 16 1 4 - LOCAL TASKS muted\n";
    if (!strcmp(name, "calendar"))
        return "# echo-screen 2\n"
               "screen calendar\n"
               "rev 1\n"
               "w date text 0 0 142 20 1 0 date - auto\n"
               "w weekday text 0 20 142 20 1 1 weekday - auto\n"
               "w today section 4 48 134 20 1 2 - TODAY auto\n"
               "w rule divider 4 70 134 8 1 3 - - auto\n"
               "w empty text 4 84 134 22 1 4 - NO EVENTS muted\n"
               "w source text 0 402 142 16 1 5 - SCHEDULE  ·  LOCAL muted\n";
    if (!strcmp(name, "imu"))
        return "# echo-screen 2\n"
               "screen imu\n"
               "rev 1\n"
               "w state status 100 0 42 18 1 0 imu - auto\n"
               "w attitude attitude 0 22 142 104 1 1 - ATTITUDE auto\n"
               "w roll metric 4 130 66 40 1 2 roll ROLL auto\n"
               "w pitch metric 72 130 66 40 1 3 pitch PITCH auto\n"
               "w yrel metric 4 176 66 40 1 4 yrel YAW REL auto\n"
               "w temp metric 72 176 66 40 1 5 temp TEMP auto\n"
               "w source text 4 402 134 16 1 6 - MPU6500  ·  NO MAG muted\n";
    return NULL;
}

static gboolean token_space(char c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

static gboolean same_tokens(const char *a, const char *b)
{
    for (;;) {
        while (token_space(*a))
            a++;
        while (token_space(*b))
            b++;
        if (!*a || !*b)
            return !*a && !*b;
        const char *ae = a, *be = b;
        while (*ae && !token_space(*ae))
            ae++;
        while (*be && !token_space(*be))
            be++;
        size_t al = (size_t)(ae - a), bl = (size_t)(be - b);
        if (al != bl || memcmp(a, b, al) != 0)
            return FALSE;
        a = ae;
        b = be;
    }
}

/* Every page is a real, editable .screen document in PAGES.  A missing
 * built-in page is seeded once; an existing file is never touched, so a
 * page the user has edited (or deleted) is not overwritten.  The one
 * exception is a file that is byte-for-token identical to an old built-in
 * template: that page was never customised, so it is upgraded in place to
 * the redesigned template (with a backup next to it). */
static void seed_screens(App *a)
{
    static const char *const builtin[] = {
        "dashboard", "weather", "clock", "calendar", "todo", "imu",
    };
    for (size_t i = 0; i < G_N_ELEMENTS(builtin); i++) {
        char path[STUDIO_DIR_MAX + 64];
        snprintf(path, sizeof(path), "%s/%s.screen", a->screens_dir,
                 builtin[i]);
        if (access(path, F_OK) == 0) {
            const char *legacy = legacy_builtin(builtin[i]);
            char *data = NULL;
            gsize len = 0;
            gboolean upgrade =
                legacy && g_file_get_contents(path, &data, &len, NULL) &&
                same_tokens(data, legacy);
            g_free(data);
            if (!upgrade)
                continue;
            char backup[STUDIO_DIR_MAX + 96];
            snprintf(backup, sizeof(backup), "%s.pre-template-v2", path);
            if (access(backup, F_OK) != 0) {
                char *old = NULL;
                gsize old_len = 0;
                if (g_file_get_contents(path, &old, &old_len, NULL)) {
                    g_file_set_contents(backup, old, (gssize)old_len, NULL);
                    g_free(old);
                }
            }
            log_line(a, "Upgraded built-in page %s to the redesigned "
                        "template (backup: %s)", builtin[i], backup);
        }
        ScreenDoc doc;
        if (screen_doc_builtin(builtin[i], &doc) != 0)
            continue;
        char err[192] = "";
        if (screen_doc_save_atomic(path, &doc, err, sizeof(err)) < 0)
            fprintf(stderr, "studio: cannot seed %s: %s\n", path, err);
    }
}

static void app_activate(GtkApplication *app, gpointer data)
{
    App *a = data;
    (void)app;
    /* GApplication routes every later launch to this primary instance and
     * calls "activate" again.  Reuse the window instead of opening a second
     * editor that would fight over the same panel. */
    if (a->window) {
        gtk_window_unminimize(GTK_WINDOW(a->window));
        gtk_window_present(GTK_WINDOW(a->window));
        g_printerr("studio: activate request received; raised existing window "
                   "(pid %ld)\n", (long)getpid());
        log_line(a, "Second launch requested: raised the existing window");
        return;
    }
    a->window = gtk_application_window_new(a->app);
    gtk_window_set_title(GTK_WINDOW(a->window), APP_TITLE);
    gtk_window_set_default_size(GTK_WINDOW(a->window), 1280, 840);
    gtk_widget_set_size_request(GTK_WIDGET(a->window), 1024, 680);

    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_window_set_child(GTK_WINDOW(a->window), root);
    gtk_box_append(GTK_BOX(root), build_nav(a));

    a->stack = gtk_stack_new();
    gtk_stack_set_transition_type(GTK_STACK(a->stack),
                                  GTK_STACK_TRANSITION_TYPE_NONE);
    gtk_widget_set_hexpand(a->stack, TRUE);
    gtk_box_append(GTK_BOX(root), a->stack);
    gtk_stack_add_named(GTK_STACK(a->stack), build_screen_workspace(a),
                        "screen");
    a->battery = studio_battery_new();
    a->battery_page = studio_battery_widget(a->battery);
    gtk_stack_add_named(GTK_STACK(a->stack), a->battery_page, "battery");
    gtk_stack_add_named(GTK_STACK(a->stack), build_settings(a), "settings");
    g_object_set_data(G_OBJECT(a->nav_screen), "page", "screen");
    g_object_set_data(G_OBJECT(a->nav_battery), "page", "battery");
    g_object_set_data(G_OBJECT(a->nav_settings), "page", "settings");
    g_signal_connect(a->nav_screen, "clicked", G_CALLBACK(nav_switch), a);
    g_signal_connect(a->nav_battery, "clicked", G_CALLBACK(nav_switch), a);
    g_signal_connect(a->nav_settings, "clicked", G_CALLBACK(nav_switch), a);
    gtk_stack_set_visible_child_name(GTK_STACK(a->stack), "screen");
    gtk_widget_add_css_class(a->nav_screen, "active");

    /* Start on a named workspace when ECHO_STUDIO_PAGE asks for one.  Used by
     * the screenshot/acceptance runs and by anyone who wants Studio to open
     * straight on the Battery page; unknown values keep the default. */
    {
        const char *start = g_getenv("ECHO_STUDIO_PAGE");
        if (start && *start &&
            gtk_stack_get_child_by_name(GTK_STACK(a->stack), start)) {
            gtk_stack_set_visible_child_name(GTK_STACK(a->stack), start);
            gtk_widget_remove_css_class(a->nav_screen, "active");
            if (!strcmp(start, "battery")) {
                gtk_widget_add_css_class(a->nav_battery, "active");
                studio_battery_refresh(a->battery);
            } else if (!strcmp(start, "settings")) {
                gtk_widget_add_css_class(a->nav_settings, "active");
            } else {
                gtk_widget_add_css_class(a->nav_screen, "active");
            }
        }
    }

    GtkEventController *key = gtk_event_controller_key_new();
    g_signal_connect(key, "key-pressed", G_CALLBACK(key_pressed), a);
    gtk_widget_add_controller(a->window, key);

    a->tick_id = g_timeout_add(50, tick_cb, a);
    apply_css(a);

    /* Load the active screen or the first available page. */
    char path[STUDIO_DIR_MAX + 64];
    snprintf(path, sizeof(path), "%s/active.screen", a->screens_dir);
    if (access(path, F_OK) == 0)
        studio_model_load(&a->doc, "active");
    if (!a->doc.doc.name[0]) {
        /* Dashboard is the home page; other pages open from PAGES. */
        snprintf(path, sizeof(path), "%s/dashboard.screen", a->screens_dir);
        if (access(path, F_OK) == 0)
            studio_model_load(&a->doc, "dashboard");
        else {
            int n = studio_model_list(&a->doc, a->names, 64);
            if (n > 0)
                studio_model_load(&a->doc, a->names[0]);
            else
                studio_model_create(&a->doc, "dashboard");
        }
    }
    a->zoom_pct = 100;
    a->grid_on = 1;
    a->studio_dark = a->theme_dark;
    a->rotation180 = 0;
    a->rot_prev = 0;
    a->panel_on = -1; /* unknown until a command is confirmed by the device */
    a->sel = -1;
    set_conn(a, CONN_DISCONNECTED, "Not connected");
    refresh_all(a);
    /* Apply the persisted theme to the CSS, the switch and the LVGL preview
     * together, instead of relying on the defaults used while building. */
    theme_apply_local(a);
    if (a->local_device) {
        test_connection(a, FALSE);
        /* The panel angle survives a Studio restart because it lives in the
         * daemon's config; read it back instead of starting at 0°. */
        rotation_read(a);
    } else {
        set_conn(a, CONN_FAILED, "Start Studio on the Echo Nano device");
    }
    log_line(a, "%s ready — screen directory %s", APP_TITLE, a->screens_dir);
    log_line(a, "Ctrl+S save · Ctrl+Z undo · Ctrl+Shift+Z redo · arrows nudge "
                "· wheel zoom · Ctrl+0 reset zoom");
    gtk_window_present(GTK_WINDOW(a->window));
}

static void app_startup(GtkApplication *app, gpointer data)
{
    (void)app;
    App *a = data;
    a->studio_dark = 1;
    a->local_device = local_device_present();
    settings_load(a);
    /* The window is built after this point, so the persisted theme has to be
     * known now; otherwise the first frame uses the dark CSS and the switch
     * starts in the wrong position. */
    a->studio_dark = a->theme_dark;
    snprintf(a->screens_dir, sizeof(a->screens_dir), "%s/echo-nano/screens",
             g_get_user_data_dir());
    g_mkdir_with_parents(a->screens_dir, 0775);
    if (studio_widgets_dir(a->widgets_dir, sizeof(a->widgets_dir)) != 0)
        snprintf(a->widgets_dir, sizeof(a->widgets_dir),
                 "%s/echo-nano/studio/widgets", g_get_user_config_dir());
    g_mkdir_with_parents(a->widgets_dir, 0775);
    studio_model_init(&a->doc, a->screens_dir);
    seed_screens(a);
    a->preview = studio_preview_create(NULL);
    if (!a->preview)
        fprintf(stderr, "studio: LVGL preview could not start\n");
}

static void app_shutdown(GtkApplication *app, gpointer data)
{
    (void)app;
    App *a = data;
    a->shutting_down = 1;
    if (a->tick_id)
        g_source_remove(a->tick_id);
    if (a->apply_proc) {
        g_subprocess_force_exit(a->apply_proc);
        a->apply_proc = NULL;
    }
    if (a->rot_proc) {
        g_subprocess_force_exit(a->rot_proc);
        a->rot_proc = NULL;
    }
    if (a->apply_tmp[0]) {
        unlink(a->apply_tmp);
        a->apply_tmp[0] = 0;
    }
    if (a->preview)
        studio_preview_destroy(a->preview);
    studio_model_cleanup(&a->doc);
}

int main(int argc, char **argv)
{
    App *a = g_new0(App, 1);
    a->app = gtk_application_new("org.echo-nano.studio",
                                 G_APPLICATION_DEFAULT_FLAGS);
    g_signal_connect(a->app, "startup", G_CALLBACK(app_startup), a);
    g_signal_connect(a->app, "activate", G_CALLBACK(app_activate), a);
    g_signal_connect(a->app, "shutdown", G_CALLBACK(app_shutdown), a);

    /* Single instance, two layers.  With a session bus, GApplication owns the
     * org.echo-nano.studio name: a second launch is forwarded to the primary
     * instance (which raises its window) and exits, and g_application_run
     * flushes that call.  Without a bus (a headless autostart or a test
     * harness), a non-blocking flock gives the same guarantee; the kernel
     * releases it when the holder exits, so a crash cannot leave a lock. */
    int lock_fd = -1;
    GError *berr = NULL;
    GDBusConnection *bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, &berr);
    if (berr)
        g_error_free(berr);
    if (!bus) {
        char lock_path[256];
        snprintf(lock_path, sizeof(lock_path), "%s/echo-nano-studio.lock",
                 g_get_user_runtime_dir());
        lock_fd = open(lock_path, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
        if (lock_fd < 0 || flock(lock_fd, LOCK_EX | LOCK_NB) != 0) {
            fprintf(stderr, "studio: already running (no session bus; lock "
                            "%s is held)\n", lock_path);
            if (lock_fd >= 0)
                close(lock_fd);
            g_object_unref(a->app);
            g_free(a);
            return 0;
        }
    } else {
        g_object_unref(bus);
    }

    int rc = g_application_run(G_APPLICATION(a->app), argc, argv);
    if (lock_fd >= 0)
        close(lock_fd);
    g_object_unref(a->app);
    g_free(a);
    return rc;
}
