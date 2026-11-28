#ifndef ECHO_LVGL_PORT_H
#define ECHO_LVGL_PORT_H

#include <stdint.h>

/* Copies one logical dashboard area to the panel.
 *
 * Coordinates are in the logical 142 x 428 space.  The implementation applies
 * the GRAM X offset, the configured 0/180 rotation and the panel's big-endian
 * RGB565 byte order.  Return 0 on success.
 */
/* sync_te is 1 for the first flush of an LVGL refresh and 0 for the rest, so
 * the panel TE wait happens once per frame instead of once per partial area. */
typedef int (*lvgl_flush_area_fn)(int x, int y, int w, int h,
                                  const uint16_t *pixels, int sync_te,
                                  void *ctx);

/* Initialise LVGL once and attach it to the supplied hardware flush routine. */
int lvgl_port_init(lvgl_flush_area_fn flush, void *ctx);

/* Run LVGL's timers/refresh once.  Returns the idle time in ms. */
uint32_t lvgl_port_timer_handler(void);

/* Invalidate the active screen so the next handler call repaints everything.
 * Used after panel re-initialisation (power on, rotation change). */
void lvgl_port_invalidate(void);

#endif
