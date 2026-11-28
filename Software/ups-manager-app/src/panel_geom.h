#ifndef ECHO_PANEL_GEOM_H
#define ECHO_PANEL_GEOM_H

#include <stdint.h>
#include <string.h>

/* NV3007 geometry.
 *
 * The controller has 168 columns of GRAM; the visible 142-column glass window
 * starts at GRAM column 12.  All drawing code uses the logical 142 x 428
 * coordinate space, and this header is the single place that maps a logical
 * rectangle to a physical GRAM window.
 */
#define W 142
#define H 428
#define GRAM_WIDTH 168
#define X_OFFSET 12

/* Map a logical RGB565 area to the GRAM window the panel must receive.
 *
 * src        area-local pixels, row-major, width * height entries
 * wx, wy     physical GRAM column/row of the window's top-left corner
 * out        width * height pixels in the order they must be written
 *
 * rotation 0 writes the area unchanged.  rotation 180 mirrors the whole
 * logical image inside the same verified GRAM window, so the area is written
 * with both axes reversed (bottom-right source pixel first).
 */
static inline void panel_compose(int rotation, int width, int height,
                                 int x, int y, const uint16_t *src,
                                 int *wx, int *wy, uint16_t *out)
{
    if (rotation == 180) {
        *wx = X_OFFSET + W - (x + width);
        *wy = H - (y + height);
        for (int j = 0; j < height; j++)
            for (int i = 0; i < width; i++)
                out[j * width + i] = src[(height - 1 - j) * width + (width - 1 - i)];
    } else {
        *wx = X_OFFSET + x;
        *wy = y;
        memcpy(out, src, (size_t)width * (size_t)height * sizeof(uint16_t));
    }
}

#endif
