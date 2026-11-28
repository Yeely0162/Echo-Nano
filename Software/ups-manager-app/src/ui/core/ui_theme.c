#include "ui/core/ui_theme.h"

static const EchoUiTheme s_dark = {
    .bg = 0x05070A,
    .surface = 0x0E141B,
    .surface_alt = 0x141C25,
    .border = 0x243140,
    .text = 0xF2F6FA,
    .text_secondary = 0xA7B4C2,
    .text_muted = 0x6B7A89,
    .accent = 0x22C3E6,
    .ok = 0x35D07F,
    .warn = 0xF5A623,
    .warn_soft = 0xF6B45A,
    .danger = 0xFF6B3D,
    .error = 0xFF5A5F,
    .disabled = 0x3A4652,
    .offline = 0x55606B,
    .horizon_bg = 0x0A1219,
    .horizon_line = 0x3C5566,
    .horizon_axis = 0x22C3E6,
    .horizon_sky = 0x123247,
    .horizon_ground = 0x3D2C1B,
    .track = 0x1B2733,
};

static const EchoUiTheme s_light = {
    .bg = 0xF3F5F8,
    .surface = 0xFFFFFF,
    .surface_alt = 0xE9EDF3,
    .border = 0xD3DAE4,
    .text = 0x0E1720,
    .text_secondary = 0x47586B,
    .text_muted = 0x7A8A9B,
    .accent = 0x0077B6,
    .ok = 0x1F9D55,
    .warn = 0xB7791F,
    .warn_soft = 0xC97B12,
    .danger = 0xC2410C,
    .error = 0xC53030,
    .disabled = 0xB8C2CE,
    .offline = 0x8A97A5,
    .horizon_bg = 0xE8EEF4,
    .horizon_line = 0x9AAABA,
    .horizon_axis = 0x0077B6,
    .horizon_sky = 0xA9CCE3,
    .horizon_ground = 0xC4A172,
    .track = 0xDDE4EC,
};

static const EchoUiTheme *s_theme = &s_dark;
static int s_is_dark = 1;

void ui_theme_set(int dark)
{
    s_is_dark = dark ? 1 : 0;
    s_theme = s_is_dark ? &s_dark : &s_light;
}

int ui_theme_is_dark(void)
{
    return s_is_dark;
}

const EchoUiTheme *ui_theme(void)
{
    return s_theme;
}
