#ifndef ECHO_BOARD_DATA_H
#define ECHO_BOARD_DATA_H

#include <stddef.h>

/* Shared, UI-independent readers for the board data sources used by both the
 * legacy renderer and the LVGL dashboard.  These are cheap sysfs/procfs
 * reads; they are never called from an LVGL draw callback. */

typedef struct {
    int present, capacity, cycle_count, temp_tenths;
    long long voltage_uv, charge_uah, full_uah, design_uah;
    long long current_ua, current_avg_ua, power_avg_uw;
    long long tte_seconds, ttf_seconds;
    char status[32], health[32], capacity_level[32];
    char manufacturer[48], model[48], supply[24];
} BatteryData;

/* CPU busy percentage since the previous call; negative when unavailable. */
double board_cpu_load(void);

/* Human-readable used/total RAM and the used percentage. */
void board_mem_usage(char *out, size_t n, int *percent);

void board_battery_read(BatteryData *battery);
void board_battery_summary(char *out, size_t n);

/* First line of /var/lib/echo-nano/modules/NAME.txt, trimmed.
 * Returns 0 on success and fills out; -1 when the file is unavailable. */
int board_read_module(const char *name, char *out, size_t n);

#endif
