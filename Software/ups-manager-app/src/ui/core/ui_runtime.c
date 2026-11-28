/* Minimal page runtime for the LVGL UI.
 *
 * All functions here run on the daemon's UI thread.  Pages are created lazily
 * and reused, so repeated navigation does not allocate a new object tree.
 */
#include "ui/core/ui_runtime.h"

#include <stdio.h>
#include <string.h>

#include "ui/core/ui_page.h"
#include "ui/core/ui_theme.h"

#define MAX_PAGES 16

typedef struct {
    const UiPage *ops;
    lv_obj_t *screen;
    int created;
} PageSlot;

static PageSlot s_pages[MAX_PAGES];
static int s_page_count;
static int s_active = -1;
static int s_initialized;
static EchoUiInfo s_info;
static int s_info_valid;

void ui_page_register(const UiPage *page)
{
    if (!page || !page->id || s_page_count >= MAX_PAGES)
        return;
    for (int i = 0; i < s_page_count; i++) {
        if (strcmp(s_pages[i].ops->id, page->id) == 0)
            return;
    }
    s_pages[s_page_count].ops = page;
    s_pages[s_page_count].screen = NULL;
    s_pages[s_page_count].created = 0;
    s_page_count++;
}

static int find_page(const char *id)
{
    if (!id)
        return -1;
    for (int i = 0; i < s_page_count; i++) {
        if (strcmp(s_pages[i].ops->id, id) == 0)
            return i;
    }
    return -1;
}

int ui_runtime_init(void)
{
    if (s_initialized)
        return 0;
    ui_theme_set(1);
    s_initialized = 1;
    return 0;
}

int ui_runtime_is_known(const char *page_id)
{
    return find_page(page_id) >= 0;
}

int ui_runtime_show(const char *page_id)
{
    int idx = find_page(page_id);
    if (idx < 0)
        return -1;

    PageSlot *slot = &s_pages[idx];
    if (!slot->created) {
        slot->screen = slot->ops->create ? slot->ops->create() : NULL;
        if (!slot->screen) {
            fprintf(stderr, "ui: page %s create failed\n", slot->ops->id);
            return -1;
        }
        slot->created = 1;
    }
    s_active = idx;
    lv_screen_load(slot->screen);
    lv_obj_invalidate(slot->screen);
    if (s_info_valid && slot->ops->update_info)
        slot->ops->update_info(&s_info);
    return 0;
}

int ui_runtime_update(const DashboardSnapshot *snapshot)
{
    if (s_active < 0 || !snapshot)
        return 0;
    const UiPage *ops = s_pages[s_active].ops;
    if (ops->update)
        ops->update(snapshot);
    return 0;
}

void ui_runtime_set_info(const EchoUiInfo *info)
{
    if (!info)
        return;
    s_info = *info;
    s_info_valid = 1;
    if (s_active >= 0 && s_pages[s_active].ops->update_info)
        s_pages[s_active].ops->update_info(&s_info);
}

void ui_runtime_set_theme(int dark)
{
    ui_theme_set(dark);
    for (int i = 0; i < s_page_count; i++) {
        if (!s_pages[i].created)
            continue;
        if (s_pages[i].ops->theme_changed)
            s_pages[i].ops->theme_changed();
    }
    if (s_active >= 0)
        lv_obj_invalidate(s_pages[s_active].screen);
}

void ui_runtime_destroy(void)
{
    for (int i = 0; i < s_page_count; i++) {
        if (!s_pages[i].created)
            continue;
        if (s_pages[i].ops->destroy)
            s_pages[i].ops->destroy();
        else if (s_pages[i].screen)
            lv_obj_delete(s_pages[i].screen);
        s_pages[i].created = 0;
        s_pages[i].screen = NULL;
    }
    s_active = -1;
    s_initialized = 0;
    s_info_valid = 0;
}

const char *ui_runtime_active(void)
{
    return s_active >= 0 ? s_pages[s_active].ops->id : "";
}
