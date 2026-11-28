/* Dashboard: declarative screen rendered with the shared design system.
 *
 * The document comes from /var/lib/echo-nano/screens/active.screen (installed
 * by postinst, edited and applied by Echo Nano Studio).  If the file is
 * missing or invalid the built-in Dashboard definition is used, so a bad
 * apply can never blank the panel.  Reloads are atomic: a new file is parsed
 * and validated before the old LVGL tree is replaced. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "paths.h"
#include "ui/components/ui_components.h"
#include "ui/core/ui_page.h"
#include "ui/screen/screen_model.h"
#include "ui/screen/screen_render.h"

static ScreenDoc s_doc;
static ScreenRender *s_render;
static lv_obj_t *s_screen;
static uint64_t s_checked_hash;
static int s_have_hash;
static uint32_t s_last_check_ms;
static uint32_t s_last_update_ms;
static int s_trace_clock = -1;

static int write_apply_status(const char *state, uint64_t hash,
                              const char *message)
{
    char tmp[256];
    snprintf(tmp, sizeof(tmp), "%s.tmp.%ld", ECHO_SCREEN_STATUS_PATH,
             (long)getpid());
    FILE *f = fopen(tmp, "w");
    if (!f)
        return -1;
    fprintf(f, "state=%s\nhash=%016llx\nname=%s\nfile=%s\ntime=%lld\n",
            state, (unsigned long long)hash, s_doc.name,
            ECHO_SCREEN_ACTIVE_PATH, (long long)time(NULL));
    if (message)
        fprintf(f, "message=%s\n", message);
    fclose(f);
    if (rename(tmp, ECHO_SCREEN_STATUS_PATH) != 0) {
        unlink(tmp);
        return -1;
    }
    return 0;
}

/* Returns 1 when the pending apply request names this exact file hash. */
static int pending_matches(uint64_t hash)
{
    FILE *f = fopen(ECHO_SCREEN_STATUS_PATH, "r");
    if (!f)
        return 0;
    char state[32] = "", h[32] = "";
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        if (sscanf(line, "state=%31s", state) == 1)
            continue;
        if (sscanf(line, "hash=%31s", h) == 1)
            continue;
    }
    fclose(f);
    if (strcmp(state, "pending") != 0)
        return 0;
    return strtoull(h, NULL, 16) == hash;
}

static void rebuild(void)
{
    if (s_render) {
        screen_render_rebuild(s_render, &s_doc);
    } else if (s_screen) {
        s_render = screen_render_create_on(s_screen, &s_doc);
    }
    if (s_screen)
        lv_obj_invalidate(s_screen);
}

static lv_obj_t *dashboard_create(void)
{
    screen_doc_default_dashboard(&s_doc);
    char err[192] = "";
    ScreenDoc loaded;
    int load_ok =
        screen_doc_load(ECHO_SCREEN_ACTIVE_PATH, &loaded, err, sizeof(err)) ==
        0;
    if (load_ok) {
        s_doc = loaded;
    } else {
        fprintf(stderr, "dashboard: using built-in screen (%s)\n", err);
    }
    uint64_t h = 0;
    int have_file =
        screen_file_hash(ECHO_SCREEN_ACTIVE_PATH, &h, err, sizeof(err)) == 0;
    if (have_file) {
        s_checked_hash = h;
        s_have_hash = 1;
        if (pending_matches(h))
            write_apply_status(load_ok ? "ok" : "error", h,
                               load_ok ? NULL : err);
    }
    s_screen = ui_screen_create();
    rebuild();
    if (!s_render)
        fprintf(stderr, "dashboard: failed to build LVGL screen\n");
    s_last_update_ms = 0;
    return s_screen;
}

static void check_applied_file(void)
{
    uint32_t now = lv_tick_get();
    if (s_last_check_ms && now - s_last_check_ms < 1000)
        return;
    s_last_check_ms = now;
    uint64_t h = 0;
    char err[192] = "";
    if (screen_file_hash(ECHO_SCREEN_ACTIVE_PATH, &h, err, sizeof(err)) < 0)
        return;
    if (s_have_hash && h == s_checked_hash) {
        /* Re-applying content identical to what is already on screen is a
         * real transaction: the file hash does not change, so without this
         * branch the CLI waits for a confirmation that never arrives and
         * then rolls a perfectly good screen back. */
        if (s_render && pending_matches(h)) {
            write_apply_status("ok", h, NULL);
            fprintf(stderr, "dashboard: re-applied screen %s (unchanged, "
                            "hash %016llx)\n",
                    s_doc.name, (unsigned long long)h);
        }
        return;
    }
    ScreenDoc next;
    if (screen_doc_load(ECHO_SCREEN_ACTIVE_PATH, &next, err, sizeof(err)) < 0) {
        s_checked_hash = h;
        s_have_hash = 1;
        write_apply_status("error", h, err);
        fprintf(stderr, "dashboard: rejected applied screen: %s\n", err);
        return;
    }
    s_doc = next;
    s_checked_hash = h;
    s_have_hash = 1;
    rebuild();
    write_apply_status("ok", h, NULL);
    fprintf(stderr, "dashboard: applied screen %s (rev %d, %d widgets)\n",
            s_doc.name, s_doc.rev, s_doc.count);
}

static void dashboard_update(const DashboardSnapshot *s)
{
    if (!s_render || !s)
        return;
    uint32_t now = lv_tick_get();
    /* The IMU page is the only page that wants a faster cadence: its
     * horizon and live numbers read better at ~5 Hz.  Every other page
     * keeps the 300 ms cadence used by the rest of the UI. */
    uint32_t interval = strcmp(s_doc.name, "imu") == 0 ? 200 : 300;
    if (s_last_update_ms && now - s_last_update_ms < interval)
        return;
    s_last_update_ms = now;
    if (s_trace_clock < 0)
        s_trace_clock = getenv("ECHO_TRACE_CLOCK") != NULL;
    if (s_trace_clock) {
        /* Diagnostic only: walk the active timer list so a page switch that
         * leaks or duplicates timers shows up in the trace. */
        int timers = 0;
        for (lv_timer_t *t = lv_timer_get_next(NULL); t && timers < 100000;
             t = lv_timer_get_next(t))
            timers++;
        fprintf(stderr, "clock-trace ui=%u hm=%s hms=%s timers=%d\n",
                (unsigned)now, s->clock_hm, s->clock_hms, timers);
    }
    screen_render_update(s_render, s);
    check_applied_file();
}

static void dashboard_theme_changed(void)
{
    if (s_screen)
        rebuild();
}

static void dashboard_destroy(void)
{
    screen_render_destroy(s_render);
    s_render = NULL;
    s_screen = NULL;
}

static const UiPage s_dashboard_page = {
    .id = "dashboard",
    .create = dashboard_create,
    .update = dashboard_update,
    .theme_changed = dashboard_theme_changed,
    .destroy = dashboard_destroy,
};

__attribute__((constructor)) static void dashboard_page_register(void)
{
    ui_page_register(&s_dashboard_page);
}
