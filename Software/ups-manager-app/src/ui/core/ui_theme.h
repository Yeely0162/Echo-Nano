#ifndef ECHO_UI_THEME_H
#define ECHO_UI_THEME_H

#include <stdint.h>

/* Semantic color tokens.  Pages and components never hard-code colors; they
 * use these tokens so the same code drives the dark and light themes. */
typedef struct {
    uint32_t bg;
    uint32_t surface;
    uint32_t surface_alt;
    uint32_t border;
    uint32_t text;
    uint32_t text_secondary;
    uint32_t text_muted;
    uint32_t accent;
    uint32_t ok;
    uint32_t warn;
    uint32_t warn_soft;     /* 75-89 % meter level */
    uint32_t danger;        /* 90-100 % meter level */
    uint32_t error;
    uint32_t disabled;
    uint32_t offline;
    uint32_t horizon_bg;
    uint32_t horizon_line;
    uint32_t horizon_axis;
    uint32_t horizon_sky;
    uint32_t horizon_ground;
    uint32_t track;
} EchoUiTheme;

void ui_theme_set(int dark);
int ui_theme_is_dark(void);
const EchoUiTheme *ui_theme(void);

#endif
