/* IMU instrument page.
 *
 * Data arrives in DashboardSnapshot (merged from imu_provider); this page
 * never touches I2C or the driver.  Roll is the hero value, pitch/yaw/temp
 * are secondary, and the gyro/accel tables stay readable at native pixels.
 */
#include <stdio.h>
#include <string.h>

#include "ui/core/ui_page.h"
#include "ui/core/ui_theme.h"
#include "ui/core/ui_tokens.h"
#include "ui/components/ui_components.h"
#include "ui/fonts/ui_fonts.h"

typedef struct {
    lv_obj_t *screen;
    lv_obj_t *header;
    lv_obj_t *title;
    UiStatus status;
    UiHorizon horizon;
    UiMetric roll;
    UiRow pitch;
    UiRow yrel;
    UiRow temp;
    lv_obj_t *gyro_title;
    UiRow gyro[3];
    lv_obj_t *accel_title;
    UiRow accel[3];
    lv_obj_t *footer1;
    lv_obj_t *footer2;
} ImuPage;

static ImuPage s_page;

static void build(lv_obj_t *scr)
{
    const EchoUiTheme *t = ui_theme();
    lv_obj_clean(scr);
    lv_obj_set_style_bg_color(scr, lv_color_hex(t->bg), 0);

    s_page.header = lv_obj_create(scr);
    lv_obj_remove_flag(s_page.header, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(s_page.header, 0, 0);
    lv_obj_set_size(s_page.header, UI_SCREEN_W, 24);
    lv_obj_set_style_bg_color(s_page.header, lv_color_hex(t->surface_alt), 0);
    lv_obj_set_style_bg_opa(s_page.header, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_page.header, 0, 0);
    lv_obj_set_style_radius(s_page.header, 0, 0);
    lv_obj_set_style_pad_all(s_page.header, 0, 0);

    s_page.title = ui_label_create(scr, 6, 3, 60, "IMU", t->text,
                                   UI_FONT_TITLE, LV_TEXT_ALIGN_LEFT);
    ui_status_create(&s_page.status, scr, 86, 4, 52);
    ui_divider_create(scr, 0, 23, UI_SCREEN_W);

    ui_horizon_create(&s_page.horizon, scr, 29, 28, 84, 84);

    ui_metric_create(&s_page.roll, scr, 6, 116, 120, 120, "ROLL", "\xC2\xB0",
                     UI_FONT_DISPLAY);

    ui_row_create(&s_page.pitch, scr, 6, 162, 130, 68, "PITCH\xC2\xB0");
    ui_row_create(&s_page.yrel, scr, 6, 184, 130, 68, "YREL REL");
    ui_row_create(&s_page.temp, scr, 6, 206, 130, 68, "TEMP\xC2\xB0""C");

    ui_divider_create(scr, 6, 228, 130);

    s_page.gyro_title = ui_label_create(scr, 6, 232, 130, "GYRO rad/s",
                                        t->text_muted, UI_FONT_LABEL,
                                        LV_TEXT_ALIGN_LEFT);
    for (int i = 0; i < 3; i++) {
        char cap[2] = { (char)('X' + i), 0 };
        ui_row_create(&s_page.gyro[i], scr, 6, 248 + i * 20, 130, 96, cap);
    }

    s_page.accel_title = ui_label_create(scr, 6, 310, 130, "ACCEL m/s2",
                                         t->text_muted, UI_FONT_LABEL,
                                         LV_TEXT_ALIGN_LEFT);
    for (int i = 0; i < 3; i++) {
        char cap[2] = { (char)('X' + i), 0 };
        ui_row_create(&s_page.accel[i], scr, 6, 326 + i * 20, 130, 96, cap);
    }

    s_page.footer1 = ui_label_create(scr, 6, 390, 130, "MPU6500 --",
                                     t->text_muted, UI_FONT_LABEL,
                                     LV_TEXT_ALIGN_LEFT);
    s_page.footer2 = ui_label_create(scr, 6, 406, 130, "NO DATA",
                                     t->text_muted, UI_FONT_LABEL,
                                     LV_TEXT_ALIGN_LEFT);

    lv_obj_invalidate(scr);
}

static lv_obj_t *imu_create(void)
{
    s_page.screen = ui_screen_create();
    build(s_page.screen);
    return s_page.screen;
}

static void imu_theme_changed(void)
{
    if (s_page.screen)
        build(s_page.screen);
}

static void set_metric_font(UiMetric *m, const char *value)
{
    const lv_font_t *font = strlen(value) > 5 ? UI_FONT_VALUE : UI_FONT_DISPLAY;
    ui_label_set_font(m->value, font);
}

static void format_angle(char *buf, size_t n, double degrees)
{
    /* Three-digit angles lose the decimal so they fit the value column. */
    if (degrees >= 100.0 || degrees <= -100.0)
        snprintf(buf, n, "%.0f", degrees);
    else
        snprintf(buf, n, "%.1f", degrees);
}

static void imu_update(const DashboardSnapshot *s)
{
    if (!s_page.screen)
        return;
    /* 300 ms (~3.3 Hz) matches the Screen-document renderer: the MPU6500
     * keeps sampling at its own rate in the provider thread, and the UI only
     * reads the latest snapshot, so this rate never touches the I2C path. */
    static uint32_t last_ms;
    uint32_t now = lv_tick_get();
    if (last_ms && now - last_ms < 300)
        return;
    last_ms = now;
    const EchoUiTheme *t = ui_theme();

    int offline = !s->imu_valid &&
                  (!s->imu_status[0] || !strcmp(s->imu_status, "offline"));
    int error = !s->imu_valid && !offline;
    int live = s->imu_valid && s->pose_valid &&
               strcmp(s->imu_status, "stale") != 0 && s->imu_age_ms < 1000;
    int stale = s->imu_valid && !live;

    uint32_t state_color = live ? t->ok : stale ? t->warn :
                           error ? t->error : t->offline;
    const char *state_text = live ? "LIVE" : stale ? "STALE" :
                             error ? "ERR" : "OFF";
    ui_status_set(&s_page.status, state_text, state_color);

    char roll[24], pitch[24], yrel[24], temp[24], g[3][24], a[3][24];
    if (live || stale) {
        format_angle(roll, sizeof(roll), s->roll_deg);
        format_angle(pitch, sizeof(pitch), s->pitch_deg);
        format_angle(yrel, sizeof(yrel), s->yaw_deg);
        snprintf(temp, sizeof(temp), "%.1f", s->temperature_c);
        for (int i = 0; i < 3; i++) {
            snprintf(g[i], sizeof(g[i]), "%+.3f", s->gyro_rps[i]);
            snprintf(a[i], sizeof(a[i]), "%+.2f", s->accel_mps2[i]);
        }
    } else {
        snprintf(roll, sizeof(roll), "--");
        snprintf(pitch, sizeof(pitch), "--");
        snprintf(yrel, sizeof(yrel), "--");
        snprintf(temp, sizeof(temp), "--");
        for (int i = 0; i < 3; i++) {
            snprintf(g[i], sizeof(g[i]), "--");
            snprintf(a[i], sizeof(a[i]), "--");
        }
    }

    uint32_t value_color = live ? t->text : state_color;
    set_metric_font(&s_page.roll, roll);
    ui_metric_set(&s_page.roll, roll, value_color);
    ui_row_set(&s_page.pitch, pitch, value_color);
    ui_row_set(&s_page.yrel, yrel, value_color);
    ui_row_set(&s_page.temp, temp, value_color);
    for (int i = 0; i < 3; i++) {
        ui_row_set(&s_page.gyro[i], g[i], value_color);
        ui_row_set(&s_page.accel[i], a[i], value_color);
    }

    ui_horizon_set(&s_page.horizon, s->roll_deg, s->pitch_deg,
                   live || stale);

    char line1[64], line2[64];
    int cal_any = s->imu_cal_gyro || s->imu_cal_accel;
    int cal_all = s->imu_cal_gyro && s->imu_cal_accel;
    char cg = s->imu_cal_gyro ? 'Y' : 'N';
    char ca = s->imu_cal_accel ? 'Y' : 'N';
    snprintf(line1, sizeof(line1), "MPU6500 %uHz", s->imu_rate_hz);
    ui_label_set(s_page.footer1, line1);
    ui_label_set_color(s_page.footer1,
                       (live || stale)
                           ? (cal_all ? t->ok : cal_any ? t->warn : t->error)
                           : state_color);

    if (live || stale) {
        if (s->imu_reads_failed)
            snprintf(line2, sizeof(line2), "CAL %c/%c  ERR %llu", cg, ca,
                     (unsigned long long)s->imu_reads_failed);
        else if (s->imu_age_ms < 1000)
            snprintf(line2, sizeof(line2), "CAL %c/%c  AGE %llums", cg, ca,
                     (unsigned long long)s->imu_age_ms);
        else
            snprintf(line2, sizeof(line2), "CAL %c/%c  AGE %.1fs", cg, ca,
                     (double)s->imu_age_ms / 1000.0);
        ui_label_set_color(s_page.footer2, stale ? t->warn : t->text_muted);
    } else if (error) {
        snprintf(line2, sizeof(line2), "CAL %c/%c  I/O ERR", cg, ca);
        ui_label_set_color(s_page.footer2, t->error);
    } else {
        snprintf(line2, sizeof(line2), "CAL %c/%c  NO SENSOR", cg, ca);
        ui_label_set_color(s_page.footer2, t->offline);
    }
    ui_label_set(s_page.footer2, line2);
}

static const UiPage s_imu_page = {
    .id = "imu",
    .create = imu_create,
    .update = imu_update,
    .theme_changed = imu_theme_changed,
};

__attribute__((constructor)) static void imu_page_register(void)
{
    ui_page_register(&s_imu_page);
}
