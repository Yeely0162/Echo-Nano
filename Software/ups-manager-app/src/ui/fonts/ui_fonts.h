#ifndef ECHO_UI_FONTS_H
#define ECHO_UI_FONTS_H

#include "lvgl.h"

/* Typography policy for the 142x428 panel:
 *   - data values: unscii-16, a native bpp-1 pixel font (crisp, no AA)
 *   - hero value:  Montserrat 28 (proportional, fits signed decimals)
 *   - clock:       Montserrat 48 (hour and minute only)
 *   - titles/body: Montserrat 16/14
 *   - captions:    Montserrat 12 (smallest size allowed on this panel)
 * No runtime font scaling is used anywhere. */
#define UI_FONT_DISPLAY (&lv_font_montserrat_28)
#define UI_FONT_CLOCK   (&lv_font_montserrat_48)
#define UI_FONT_VALUE   (&lv_font_unscii_16)
#define UI_FONT_TITLE   (&lv_font_montserrat_16)
#define UI_FONT_BODY    (&lv_font_montserrat_14)
#define UI_FONT_LABEL   (&lv_font_montserrat_12)
#define UI_FONT_MICRO   (&lv_font_montserrat_10)
#define UI_FONT_H1      (&lv_font_montserrat_20)

#endif
