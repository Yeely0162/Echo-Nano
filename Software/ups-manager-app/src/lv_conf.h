#ifndef LV_CONF_H
#define LV_CONF_H

/* Echo Nano NV3007 configuration.
 *
 * Only overrides live here; lv_conf_internal.h supplies defaults for every
 * macro not defined below.  Keep the feature set small so the daemon stays
 * light on the Orange Pi Zero 3W.
 */

#define LV_COLOR_DEPTH 16

/* Widget/style heap.  The display draw buffer is allocated separately. */
#define LV_MEM_SIZE (256 * 1024U)

#define LV_USE_OS LV_OS_NONE
#define LV_USE_LOG 0

/* Fonts used by the dashboard. */
#define LV_FONT_MONTSERRAT_10 1
#define LV_FONT_MONTSERRAT_12 1
#define LV_FONT_MONTSERRAT_14 1
#define LV_FONT_MONTSERRAT_16 1
#define LV_FONT_MONTSERRAT_20 1
#define LV_FONT_MONTSERRAT_28 1
#define LV_FONT_MONTSERRAT_48 1
#define LV_FONT_UNSCII_8 1
#define LV_FONT_UNSCII_16 1
#define LV_FONT_DEFAULT &lv_font_montserrat_14

/* 142 logical pixels across roughly 36 mm. */
#define LV_DPI_DEF 100

#define LV_USE_FLEX 1
#define LV_USE_GRID 1

/* No input devices yet: the panel is a display-only surface. */
#define LV_USE_OBJ_ID 0

#endif
