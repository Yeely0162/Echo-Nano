/* Board-level data readers shared by the legacy renderer and the LVGL
 * dashboard.  Kept free of LVGL and display state. */
#define _GNU_SOURCE
#include "board_data.h"
#include "paths.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void trim(char *s)
{
    size_t n = strlen(s);
    while (n && (s[n - 1] == '\n' || s[n - 1] == '\r' ||
                 s[n - 1] == ' ' || s[n - 1] == '\t'))
        s[--n] = 0;
    char *p = s;
    while (*p == ' ' || *p == '\t')
        p++;
    if (p != s)
        memmove(s, p, strlen(p) + 1);
}

static void fmt_bytes(unsigned long long v, char *out, size_t n)
{
    if (v >= 1073741824ULL)
        snprintf(out, n, "%.1fG", v / 1073741824.0);
    else if (v >= 1048576ULL)
        snprintf(out, n, "%.0fM", v / 1048576.0);
    else
        snprintf(out, n, "%lluK", v / 1024ULL);
}

double board_cpu_load(void)
{
    static unsigned long long prev[2];
    FILE *f = fopen("/proc/stat", "r");
    if (!f)
        return -1;
    unsigned long long a, b, c, d, e, g, h, i;
    int ok = fscanf(f, "cpu %llu %llu %llu %llu %llu %llu %llu %llu",
                    &a, &b, &c, &d, &e, &g, &h, &i);
    fclose(f);
    if (ok < 4)
        return -1;
    unsigned long long idle = d + e;
    unsigned long long total = a + b + c + idle + g + h + i;
    double value = -1;
    if (prev[1] && total > prev[1]) {
        unsigned long long delta = total - prev[1];
        unsigned long long busy = delta - ((idle >= prev[0]) ? idle - prev[0] : 0);
        value = 100.0 * (double)busy / (double)delta;
    }
    prev[0] = idle;
    prev[1] = total;
    return value;
}

void board_mem_usage(char *out, size_t n, int *percent)
{
    unsigned long long total = 0, avail = 0;
    FILE *f = fopen("/proc/meminfo", "r");
    if (f) {
        char line[256];
        while (fgets(line, sizeof(line), f)) {
            if (sscanf(line, "MemTotal: %llu", &total) == 1)
                continue;
            if (sscanf(line, "MemAvailable: %llu", &avail) == 1)
                break;
        }
        fclose(f);
    }
    unsigned long long used = total > avail ? total - avail : 0;
    *percent = total ? (int)(used * 100 / total) : 0;
    char a[32], b[32];
    fmt_bytes(used * 1024, a, sizeof(a));
    fmt_bytes(total * 1024, b, sizeof(b));
    snprintf(out, n, "%s/%s", a, b);
}

static int supply_text(const char *base, const char *attr, char *out, size_t n)
{
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", base, attr);
    FILE *f = fopen(path, "r");
    if (!f)
        return 0;
    int ok = fgets(out, (int)n, f) != NULL;
    fclose(f);
    if (ok)
        trim(out);
    return ok;
}

static long long supply_num(const char *base, const char *attr,
                            long long fallback)
{
    char value[64];
    if (!supply_text(base, attr, value, sizeof(value)))
        return fallback;
    char *end = NULL;
    long long v = strtoll(value, &end, 10);
    return end == value ? fallback : v;
}

/* Relaxed Li-ion OCV curve, the same table the battery helper uses.  A
 * BQ27220 that restored a stale RemainingCapacity after the pack lost power
 * reports a low SOC while the cell is full; at low current the voltage is a
 * usable second opinion.  The panel shows the same number as Studio, and the
 * raw gauge value stays available through echodashctl battery. */
static int ocv_percent(long long mv)
{
    static const short curve[][2] = {
        { 4200, 100 }, { 4150, 97 }, { 4100, 92 }, { 4050, 87 },
        { 4000, 80 },  { 3950, 73 }, { 3900, 65 }, { 3850, 57 },
        { 3800, 48 },  { 3750, 39 }, { 3700, 30 }, { 3650, 21 },
        { 3600, 14 },  { 3550, 8 },  { 3500, 5 },  { 3450, 2 },
        { 3400, 0 },
    };
    const int n = (int)(sizeof(curve) / sizeof(curve[0]));
    if (mv >= curve[0][0])
        return curve[0][1];
    if (mv <= curve[n - 1][0])
        return curve[n - 1][1];
    for (int i = 1; i < n; i++) {
        if (mv >= curve[i][0]) {
            int hi = curve[i - 1][0], lo = curve[i][0];
            int sh = curve[i - 1][1], sl = curve[i][1];
            return sl + (int)((mv - lo) * (sh - sl) / (hi - lo));
        }
    }
    return -1;
}

void board_battery_read(BatteryData *b)
{
    memset(b, 0, sizeof(*b));
    b->capacity = -1;
    b->cycle_count = -1;
    b->temp_tenths = -1;
    b->voltage_uv = b->charge_uah = b->full_uah = b->design_uah = -1;
    b->current_ua = b->current_avg_ua = b->power_avg_uw = -1;
    b->tte_seconds = b->ttf_seconds = -1;
    strcpy(b->status, "UNKNOWN");
    strcpy(b->health, "UNKNOWN");
    strcpy(b->supply, "BATTERY");

    const char *base = "/sys/class/power_supply/bq27220";
    char value[64];
    b->present = supply_num(base, "present", 1) != 0;
    b->capacity = (int)supply_num(base, "capacity", -1);
    b->cycle_count = (int)supply_num(base, "cycle_count", -1);
    b->temp_tenths = (int)supply_num(base, "temp", -1);
    b->voltage_uv = supply_num(base, "voltage_now", -1);
    b->charge_uah = supply_num(base, "charge_now", -1);
    b->full_uah = supply_num(base, "charge_full", -1);
    b->design_uah = supply_num(base, "charge_full_design", -1);
    b->current_ua = supply_num(base, "current_now", 0);
    b->tte_seconds = supply_num(base, "time_to_empty_now", -1);
    b->current_avg_ua = supply_num(base, "current_avg", -1);
    b->power_avg_uw = supply_num(base, "power_avg", -1);
    b->ttf_seconds = supply_num(base, "time_to_full_now", -1);

    /* Plausibility guard: a relaxed cell voltage that disagrees with the
     * gauge by 15 points or more means the gauge is out of sync. */
    if (b->capacity >= 0 && b->voltage_uv > 3000000 &&
        b->current_ua <= 300000 && b->current_ua >= -300000) {
        int ocv = ocv_percent(b->voltage_uv / 1000);
        if (ocv >= 0 && (ocv > b->capacity ? ocv - b->capacity
                                           : b->capacity - ocv) >= 15)
            b->capacity = ocv;
    }

    if (supply_text(base, "status", value, sizeof(value)))
        snprintf(b->status, sizeof(b->status), "%.*s",
                 (int)sizeof(b->status) - 1, value);
    if (supply_text(base, "health", value, sizeof(value)))
        snprintf(b->health, sizeof(b->health), "%.*s",
                 (int)sizeof(b->health) - 1, value);
    supply_text(base, "capacity_level", b->capacity_level,
                sizeof(b->capacity_level));
    supply_text(base, "manufacturer", b->manufacturer, sizeof(b->manufacturer));
    supply_text(base, "model_name", b->model, sizeof(b->model));

    /* A power_supply with online=1 is the runtime evidence for external
     * DC/USB input. */
    DIR *d = opendir("/sys/class/power_supply");
    struct dirent *e;
    while (d && (e = readdir(d))) {
        char path[512], type[32] = "";
        snprintf(path, sizeof(path), "/sys/class/power_supply/%s", e->d_name);
        if (!supply_text(path, "type", type, sizeof(type)) ||
            !strcmp(type, "Battery"))
            continue;
        if (supply_num(path, "online", 0) > 0) {
            strcpy(b->supply, "DC INPUT");
            break;
        }
    }
    if (d)
        closedir(d);
}

void board_battery_summary(char *out, size_t n)
{
    BatteryData b;
    board_battery_read(&b);
    if (b.capacity < 0)
        snprintf(out, n, "N/A");
    else
        snprintf(out, n, "%d%%", b.capacity);
}

int board_read_module(const char *name, char *out, size_t n)
{
    if (!name || !*name || !out || n == 0 || strchr(name, '/'))
        return -1;
    char path[512];
    if (snprintf(path, sizeof(path), "%s/%s.txt", ECHO_MODULE_DIR, name) >=
        (int)sizeof(path))
        return -1;
    FILE *f = fopen(path, "r");
    if (!f)
        return -1;
    int ok = fgets(out, (int)n, f) != NULL;
    fclose(f);
    if (!ok) {
        out[0] = 0;
        return -1;
    }
    trim(out);
    return 0;
}
