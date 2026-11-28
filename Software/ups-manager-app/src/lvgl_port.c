#include <time.h>

#include "lvgl.h"
#include "lvgl_port.h"

#define DISP_W 142
#define DISP_H 428

/* Partial rendering: one quarter-screen buffer keeps SPI traffic proportional
 * to the invalidated area instead of sending a full frame for every label. */
#define BUF_LINES (DISP_H / 4)
#define BUF_PIXELS (DISP_W * BUF_LINES)

static lv_display_t *s_disp;
static lvgl_flush_area_fn s_flush;
static void *s_flush_ctx;
static int s_first_flush;

static uint8_t s_buf[BUF_PIXELS * 2] __attribute__((aligned(4)));

static uint32_t tick_cb(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)((uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u);
}

static void flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *px_map)
{
    int w = lv_area_get_width(area);
    int h = lv_area_get_height(area);
    int sync_te = s_first_flush;
    s_first_flush = 0;

    if (s_flush)
        s_flush(area->x1, area->y1, w, h, (const uint16_t *)px_map, sync_te,
                s_flush_ctx);

    lv_display_flush_ready(disp);
}

int lvgl_port_init(lvgl_flush_area_fn flush, void *ctx)
{
    if (s_disp)
        return 0;

    s_flush = flush;
    s_flush_ctx = ctx;

    lv_init();
    lv_tick_set_cb(tick_cb);

    s_disp = lv_display_create(DISP_W, DISP_H);
    if (!s_disp)
        return -1;

    /* Native RGB565 in memory; the hardware layer converts to the panel's
     * big-endian wire order, so no LVGL-side byte swap is needed. */
    lv_display_set_color_format(s_disp, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(s_disp, s_buf, NULL, sizeof(s_buf),
                           LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(s_disp, flush_cb);
    return 0;
}

uint32_t lvgl_port_timer_handler(void)
{
    if (!s_disp)
        return 10;

    s_first_flush = 1;
    uint32_t idle = lv_timer_handler();
    if (idle == LV_NO_TIMER_READY)
        idle = 10;
    return idle;
}

void lvgl_port_invalidate(void)
{
    if (s_disp)
        lv_obj_invalidate(lv_screen_active());
}
