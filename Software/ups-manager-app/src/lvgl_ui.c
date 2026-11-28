/* LVGL dashboard.  Cards are built from the same simple .layout files as the
 * legacy renderer, and all values come from DashboardSnapshot.  The code
 * never reads sensors or sysfs directly. */
#include "lvgl.h"
#include "lvgl_ui.h"
#include "paths.h"

#include <stdio.h>
#include <string.h>

#define UI_W 142
#define UI_H 428
#define MAX_CARDS 24

enum {
    CARD_CPU,
    CARD_RAM,
    CARD_BATTERY,
    CARD_IMU,
    CARD_CLOCK,
    CARD_MODULE,
    CARD_UNKNOWN
};

typedef struct {
    char id[40];
    char module[40];
    int kind;
    int x, y, w, h;
    lv_obj_t *box;
    lv_obj_t *title;
    lv_obj_t *value;
    lv_obj_t *bar;
    lv_obj_t *lines[5];
    int line_count;
    int last_pct;
    int last_alarm;
} Card;

static uint16_t c_bg = 0x0000;
static uint16_t c_panel = 0x0000;
static uint16_t c_accent = 0x07FF;
static uint16_t c_text = 0xFFFF;
static uint16_t c_muted = 0x9CD3;
static uint16_t c_border = 0x3186;
static const uint16_t C_GREEN = 0x07E0;
static const uint16_t C_RED = 0xF800;

static Card s_cards[MAX_CARDS];
static int s_card_count;
static lv_obj_t *s_card_root;
static lv_obj_t *s_screen;
static lv_group_t *s_group;
static char s_template_dir[256] = ECHO_TPL_DIR;
static char s_template[64] = "system";

static uint32_t rgb888(uint16_t c)
{
    unsigned r = (c >> 11) & 0x1F;
    unsigned g = (c >> 5) & 0x3F;
    unsigned b = c & 0x1F;
    return ((r * 255u + 15u) / 31u) << 16 |
           ((g * 255u + 31u) / 63u) << 8 |
           ((b * 255u + 15u) / 31u);
}

static lv_color_t color565(uint16_t c)
{
    return lv_color_hex(rgb888(c));
}

static lv_obj_t *make_label(lv_obj_t *parent, int x, int y, int w,
                            const char *text, uint16_t color,
                            const lv_font_t *font, lv_text_align_t align)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_color(label, color565(color), 0);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_pos(label, x, y);
    if (w > 0) {
        lv_obj_set_width(label, w);
        lv_obj_set_style_text_align(label, align, 0);
    }
    lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_CLIP);
    return label;
}

static lv_obj_t *make_box(lv_obj_t *parent, int x, int y, int w, int h,
                          uint16_t color)
{
    lv_obj_t *box = lv_obj_create(parent);
    lv_obj_remove_flag(box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(box, x, y);
    lv_obj_set_size(box, w, h);
    lv_obj_set_style_bg_color(box, color565(color), 0);
    lv_obj_set_style_bg_opa(box, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(box, 0, 0);
    lv_obj_set_style_radius(box, 0, 0);
    lv_obj_set_style_pad_all(box, 0, 0);
    return box;
}

static void set_text(lv_obj_t *label, const char *text)
{
    if (!label || !text)
        return;
    const char *current = lv_label_get_text(label);
    if (!current || strcmp(current, text) != 0)
        lv_label_set_text(label, text);
}

static int upper_copy(char *out, size_t n, const char *in)
{
    size_t i;
    for (i = 0; i + 1 < n && in[i]; i++)
        out[i] = (in[i] >= 'a' && in[i] <= 'z') ? (char)(in[i] - 32) : in[i];
    out[i] = 0;
    return (int)i;
}

static Card *add_card(const char *id, int x, int y, int w, int h)
{
    if (s_card_count >= MAX_CARDS || w < 8 || h < 8)
        return NULL;

    Card *card = &s_cards[s_card_count];
    memset(card, 0, sizeof(*card));
    snprintf(card->id, sizeof(card->id), "%s", id);
    card->x = x;
    card->y = y;
    card->w = w;
    card->h = h;
    card->last_pct = -1;
    card->last_alarm = -1;

    if (!strcmp(id, "cpu"))
        card->kind = CARD_CPU;
    else if (!strcmp(id, "ram"))
        card->kind = CARD_RAM;
    else if (!strcmp(id, "battery"))
        card->kind = CARD_BATTERY;
    else if (!strcmp(id, "imu"))
        card->kind = CARD_IMU;
    else if (!strcmp(id, "clock"))
        card->kind = CARD_CLOCK;
    else if (!strncmp(id, "module:", 7)) {
        card->kind = CARD_MODULE;
        snprintf(card->module, sizeof(card->module), "%s", id + 7);
    } else {
        card->kind = CARD_UNKNOWN;
    }

    card->box = make_box(s_card_root, x, y, w, h, c_panel);
    lv_obj_set_style_border_width(card->box, 1, 0);
    lv_obj_set_style_border_color(card->box, color565(c_border), 0);
    lv_obj_add_flag(card->box, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_border_color(card->box, color565(c_accent),
                                  LV_STATE_FOCUSED);
    lv_obj_set_style_border_width(card->box, 2, LV_STATE_FOCUSED);
    lv_group_add_obj(s_group, card->box);
    make_box(card->box, 1, 2, 2, h - 4, c_accent);

    int left = 6;
    int width = w - 12;
    int line_y = 16;
    int line_step = 14;

    switch (card->kind) {
    case CARD_CPU:
    case CARD_RAM:
        card->title = make_label(card->box, left, 4, width,
                                 card->kind == CARD_CPU ? "CPU" : "RAM",
                                 c_accent, &lv_font_montserrat_10,
                                 LV_TEXT_ALIGN_LEFT);
        card->value = make_label(card->box, left, 17, width, "--", c_text,
                                 &lv_font_montserrat_20, LV_TEXT_ALIGN_LEFT);
        card->bar = lv_bar_create(card->box);
        lv_obj_set_pos(card->bar, left, h - 14);
        lv_obj_set_size(card->bar, width, 6);
        lv_bar_set_range(card->bar, 0, 100);
        lv_bar_set_value(card->bar, 0, LV_ANIM_OFF);
        lv_obj_set_style_radius(card->bar, 0, LV_PART_MAIN);
        lv_obj_set_style_radius(card->bar, 0, LV_PART_INDICATOR);
        lv_obj_set_style_bg_color(card->bar, color565(c_border),
                                  LV_PART_MAIN);
        lv_obj_set_style_bg_opa(card->bar, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_bg_color(card->bar, color565(C_GREEN),
                                  LV_PART_INDICATOR);
        lv_obj_set_style_bg_opa(card->bar, LV_OPA_COVER, LV_PART_INDICATOR);
        break;

    case CARD_BATTERY:
        card->title = make_label(card->box, left, 3, width, "BATTERY",
                                 c_accent, &lv_font_montserrat_10,
                                 LV_TEXT_ALIGN_LEFT);
        card->value = make_label(card->box, left, 14, width, "--%", c_text,
                                 &lv_font_montserrat_28, LV_TEXT_ALIGN_LEFT);
        line_y = 46;
        line_step = 14;
        for (int i = 0; i < 5; i++)
            card->lines[card->line_count++] =
                make_label(card->box, left, line_y + i * line_step, width, "",
                           i < 2 ? c_text : c_muted,
                           &lv_font_montserrat_10, LV_TEXT_ALIGN_LEFT);
        break;

    case CARD_IMU:
        card->title = make_label(card->box, left, 2, width, "MPU6500 6AXIS",
                                 c_accent, &lv_font_montserrat_10,
                                 LV_TEXT_ALIGN_LEFT);
        for (int i = 0; i < 4; i++)
            card->lines[card->line_count++] =
                make_label(card->box, left, 13 + i * 12, width, "",
                           (i == 2 || i == 3) ? c_muted : c_text,
                           &lv_font_montserrat_10, LV_TEXT_ALIGN_LEFT);
        break;

    case CARD_CLOCK:
        card->title = make_label(card->box, left, 3, width, "LOCAL TIME",
                                 c_accent, &lv_font_montserrat_10,
                                 LV_TEXT_ALIGN_LEFT);
        card->value = make_label(card->box, left, 13, width, "--:--", c_text,
                                 &lv_font_montserrat_28, LV_TEXT_ALIGN_LEFT);
        break;

    case CARD_MODULE: {
        char name[40];
        upper_copy(name, sizeof(name), card->module);
        card->title = make_label(card->box, left, 3, width, name, c_accent,
                                 &lv_font_montserrat_10, LV_TEXT_ALIGN_LEFT);
        card->lines[card->line_count++] =
            make_label(card->box, left, 20, width, "NO DATA", c_text,
                       &lv_font_montserrat_12, LV_TEXT_ALIGN_LEFT);
        lv_label_set_long_mode(card->lines[0], LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_height(card->lines[0], h - 24);
        break;
    }

    default:
        break;
    }

    s_card_count++;
    return card;
}

static int load_layout(const char *name)
{
    char path[512];
    if (snprintf(path, sizeof(path), "%s/%s.layout", s_template_dir, name) >=
        (int)sizeof(path))
        return -1;

    FILE *f = fopen(path, "r");
    if (!f) {
        fprintf(stderr, "LVGL: layout %s not readable\n", path);
        return -1;
    }

    char line[256];
    while (fgets(line, sizeof(line), f)) {
        char id[40];
        int x, y, w, h;
        size_t n = strlen(line);
        while (n && (line[n - 1] == '\n' || line[n - 1] == '\r'))
            line[--n] = 0;
        if (!line[0] || line[0] == '#')
            continue;
        if (sscanf(line, "%39s %d %d %d %d", id, &x, &y, &w, &h) == 5)
            add_card(id, x, y, w, h);
    }
    fclose(f);
    return 0;
}

static void rebuild_cards(void)
{
    if (s_group)
        lv_group_remove_all_objs(s_group);
    lv_obj_clean(s_card_root);
    s_card_count = 0;
    if (load_layout(s_template) < 0)
        return;
    lv_obj_invalidate(s_screen ? s_screen : lv_screen_active());
}

static void build_screen(void)
{
    lv_obj_t *scr = s_screen ? s_screen : lv_screen_active();
    s_screen = scr;
    if (!s_group) {
        s_group = lv_group_create();
        lv_group_set_default(s_group);
    } else {
        lv_group_remove_all_objs(s_group);
    }
    s_card_count = 0;
    lv_obj_clean(scr);

    lv_obj_set_style_bg_color(scr, color565(c_bg), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    /* Cards live below the header/footer so a reload never reorders them. */
    s_card_root = lv_obj_create(scr);
    lv_obj_remove_flag(s_card_root, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(s_card_root, 0, 0);
    lv_obj_set_size(s_card_root, UI_W, UI_H);
    lv_obj_set_style_bg_opa(s_card_root, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_card_root, 0, 0);
    lv_obj_set_style_pad_all(s_card_root, 0, 0);
    lv_obj_set_style_radius(s_card_root, 0, 0);

    make_box(scr, 0, 0, UI_W, 32, c_panel);
    make_box(scr, 0, 31, UI_W, 1, c_border);
    make_label(scr, 0, 6, UI_W, "ECHO NANO", c_accent,
               &lv_font_montserrat_20, LV_TEXT_ALIGN_CENTER);

    if (load_layout(s_template) == 0)
        lv_obj_invalidate(scr);
}

void lvgl_ui_set_template_dir(const char *dir)
{
    if (!dir || !*dir)
        return;
    snprintf(s_template_dir, sizeof(s_template_dir), "%s", dir);
}

lv_obj_t *lvgl_ui_screen(void)
{
    return s_screen;
}

void lvgl_ui_init(void)
{
    if (!s_screen)
        s_screen = lv_screen_active();
    build_screen();
}

void lvgl_ui_reload(const char *template_name)
{
    if (template_name && *template_name)
        snprintf(s_template, sizeof(s_template), "%s", template_name);
    if (s_card_root)
        rebuild_cards();
}

void lvgl_ui_set_theme(int dark)
{
    if (dark) {
        c_bg = 0x0000;
        c_panel = 0x0000;
        c_accent = 0x07FF;
        c_text = 0xFFFF;
        c_muted = 0x9CD3;
        c_border = 0x3186;
    } else {
        c_bg = 0xFFFF;
        c_panel = 0xFFFF;
        c_accent = 0x001F;
        c_text = 0x0000;
        c_muted = 0x4208;
        c_border = 0xA514;
    }

    if (s_card_root)
        build_screen();
}

void lvgl_ui_select_card(int index)
{
    if (index < 0 || index >= s_card_count)
        return;
    lv_group_focus_obj(s_cards[index].box);
}

const char *lvgl_ui_module_name(void)
{
    for (int i = 0; i < s_card_count; i++)
        if (s_cards[i].kind == CARD_MODULE)
            return s_cards[i].module;
    return "";
}

static void update_cpu_ram(Card *card, int valid, double percent)
{
    char buf[32];
    int pct = valid ? (int)(percent + 0.5) : 0;
    if (valid)
        snprintf(buf, sizeof(buf), "%d%%", pct);
    else
        snprintf(buf, sizeof(buf), "--");
    set_text(card->value, buf);

    int alarm = valid && pct > 85;
    if (card->bar && (pct != card->last_pct || alarm != card->last_alarm)) {
        lv_bar_set_value(card->bar, valid ? pct : 0, LV_ANIM_OFF);
        lv_obj_set_style_bg_color(card->bar,
                                  color565(alarm ? C_RED : C_GREEN),
                                  LV_PART_INDICATOR);
        card->last_pct = pct;
        card->last_alarm = alarm;
    }
}

static void update_battery(Card *card, const DashboardSnapshot *s)
{
    const BatteryData *b = &s->battery;
    char buf[64];

    if (s->battery_valid)
        snprintf(buf, sizeof(buf), "%d%%", b->capacity);
    else
        snprintf(buf, sizeof(buf), "--%%");
    set_text(card->value, buf);

    const char *source = !strcmp(b->supply, "DC INPUT") ? "DC" : "BAT";
    const char *state =
        !strcasecmp(b->status, "Charging") ? "CHARGING" :
        !strcasecmp(b->status, "Full") ? "FULL" :
        !strcasecmp(b->status, "Discharging") ? "DISCHG" : "IDLE";
    snprintf(buf, sizeof(buf), "PWR %s %s", source, state);
    set_text(card->lines[0], buf);

    if (b->voltage_uv >= 0 && b->temp_tenths >= 0)
        snprintf(buf, sizeof(buf), "%.3fV %.1fC",
                 b->voltage_uv / 1000000.0, b->temp_tenths / 10.0);
    else
        snprintf(buf, sizeof(buf), "VOLT/TEMP N/A");
    set_text(card->lines[1], buf);

    if (b->charge_uah >= 0 && b->full_uah > 0)
        snprintf(buf, sizeof(buf), "%lld/%lldMAH",
                 b->charge_uah / 1000, b->full_uah / 1000);
    else
        snprintf(buf, sizeof(buf), "CHARGE N/A");
    set_text(card->lines[2], buf);

    if (b->design_uah > 0 && b->full_uah >= 0)
        snprintf(buf, sizeof(buf), "SOH %d%% %.8s",
                 (int)(b->full_uah * 100 / b->design_uah), b->health);
    else
        snprintf(buf, sizeof(buf), "HEALTH %.14s", b->health);
    set_text(card->lines[3], buf);

    if (b->tte_seconds > 0 && b->cycle_count >= 0)
        snprintf(buf, sizeof(buf), "CYC %d LEFT %lldH%02lldM",
                 b->cycle_count, b->tte_seconds / 3600,
                 (b->tte_seconds % 3600) / 60);
    else if (b->cycle_count >= 0)
        snprintf(buf, sizeof(buf), "CYC %d LEFT --", b->cycle_count);
    else
        snprintf(buf, sizeof(buf), "CYCLES N/A");
    set_text(card->lines[4], buf);
}

static void set_line_color(lv_obj_t *label, uint16_t color)
{
    if (label)
        lv_obj_set_style_text_color(label, color565(color), 0);
}

/* The IMU card never presents stale or uncalibrated data as a valid attitude.
 * Yaw is labelled "Yrel" because a six-axis filter has no absolute heading. */
static void update_imu(Card *card, const DashboardSnapshot *s)
{
    char buf[64];
    int cal_any = s->imu_cal_gyro || s->imu_cal_accel;
    int cal_all = s->imu_cal_gyro && s->imu_cal_accel;

    if (!s->imu_valid) {
        set_text(card->lines[0], "IMU OFFLINE");
        set_text(card->lines[1], s->imu_status[0] ? s->imu_status : "no data");
        snprintf(buf, sizeof(buf), "CAL G:%c A:%c",
                 s->imu_cal_gyro ? 'Y' : 'N',
                 s->imu_cal_accel ? 'Y' : 'N');
        set_text(card->lines[2], buf);
        set_text(card->lines[3], "NO DATA");
        set_line_color(card->lines[0], C_RED);
        set_line_color(card->lines[2], cal_all ? C_GREEN : C_RED);
        set_line_color(card->lines[3], C_RED);
        return;
    }

    int stale = s->imu_age_ms > 1500;
    if (stale || !s->pose_valid) {
        set_text(card->lines[0], "R -- P --");
        set_text(card->lines[1], "Yrel --");
        snprintf(buf, sizeof(buf), "CAL G:%c A:%c %uHZ",
                 s->imu_cal_gyro ? 'Y' : 'N',
                 s->imu_cal_accel ? 'Y' : 'N', s->imu_rate_hz);
        set_text(card->lines[2], buf);
        if (stale)
            snprintf(buf, sizeof(buf), "STALE %.1fs",
                     (double)s->imu_age_ms / 1000.0);
        else
            snprintf(buf, sizeof(buf), "POSE INVALID");
        set_text(card->lines[3], buf);
        set_line_color(card->lines[0], C_RED);
        set_line_color(card->lines[3], C_RED);
        set_line_color(card->lines[2], cal_all ? C_GREEN : C_RED);
        return;
    }

    snprintf(buf, sizeof(buf), "R %.1f P %.1f", s->roll_deg, s->pitch_deg);
    set_text(card->lines[0], buf);
    snprintf(buf, sizeof(buf), "Yrel %.0f T%.0fC", s->yaw_deg,
             s->temperature_c);
    set_text(card->lines[1], buf);
    snprintf(buf, sizeof(buf), "CAL G:%c A:%c %uHZ",
             s->imu_cal_gyro ? 'Y' : 'N', s->imu_cal_accel ? 'Y' : 'N',
             s->imu_rate_hz);
    set_text(card->lines[2], buf);
    if (s->imu_age_ms < 1000)
        snprintf(buf, sizeof(buf), "OK %llums",
                 (unsigned long long)s->imu_age_ms);
    else
        snprintf(buf, sizeof(buf), "OK %.1fs",
                 (double)s->imu_age_ms / 1000.0);
    set_text(card->lines[3], buf);

    set_line_color(card->lines[0], c_text);
    set_line_color(card->lines[1], c_text);
    set_line_color(card->lines[2], cal_all ? C_GREEN : (cal_any ? c_muted : C_RED));
    set_line_color(card->lines[3], c_muted);
}

void lvgl_ui_update(const DashboardSnapshot *s)
{
    if (!s || !s_card_root)
        return;

    for (int i = 0; i < s_card_count; i++) {
        Card *card = &s_cards[i];
        switch (card->kind) {
        case CARD_CPU:
            update_cpu_ram(card, s->cpu_valid, s->cpu_percent);
            break;
        case CARD_RAM:
            update_cpu_ram(card, s->ram_valid, s->ram_percent);
            break;
        case CARD_BATTERY:
            update_battery(card, s);
            break;
        case CARD_IMU:
            update_imu(card, s);
            break;
        case CARD_CLOCK:
            set_text(card->value, s->clock_hm);
            break;
        case CARD_MODULE:
            set_text(card->lines[0],
                     s->module_valid ? s->module_text : "NO DATA");
            break;
        default:
            break;
        }
    }
}
