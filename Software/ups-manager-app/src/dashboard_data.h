#ifndef ECHO_DASHBOARD_DATA_H
#define ECHO_DASHBOARD_DATA_H

#include <stdint.h>

#include "board_data.h"
#include "providers/net_provider.h"
#include "providers/weather_provider.h"

#define ECHO_CAL_MAX 6
#define ECHO_CAL_AGENDA_MAX 4
#define ECHO_CAL_DAY_MAX 3
#define ECHO_TODO_MAX 6
#define ECHO_LOG_LINES 6

/* One agenda row on the selected date.  `note` is optional: the file format
 * stays `YYYY-MM-DD HH:MM title`, and a ` | note` suffix is split off for
 * display only; the file itself is never rewritten. */
typedef struct {
    char time[8];           /* HH:MM */
    char title[40];
    char note[32];
} EchoCalItem;

/* Local calendar: the only source is /var/lib/echo-nano/calendar.conf.  It
 * is deliberately a file, not a service: the page must never imply that an
 * online calendar is connected. */
typedef struct {
    int present;            /* file could be opened */
    int errors;             /* lines that did not parse */
    int count;              /* upcoming events copied below */
    int today_count;        /* today's events, any time of day */
    char updated[16];       /* mtime, MM-DD HH:MM */
    char when[ECHO_CAL_MAX][12];  /* MM-DD HH:MM */
    char title[ECHO_CAL_MAX][40];
    char today_time[ECHO_CAL_MAX][8];   /* HH:MM */
    char today_title[ECHO_CAL_MAX][40];
    /* Event markers for the month grid, indexed by day-of-month (1..31).
     * Capped at 3 so a single cell never turns into a block of colour. */
    unsigned char day_events[32];

    /* The month and date the calendar page is currently showing.  Normally
     * the current month and today; /var/lib/echo-nano/calendar.view can pin
     * another month or day (used by the CLI and Studio preview because the
     * panel itself has no input device). */
    int view_year, view_month;      /* 1..12 */
    int selected_day;               /* 1..31 */
    int selected_is_today;
    char view_month_label[24];      /* "NOVEMBER 2026" */
    char selected_label[24];        /* "TUE, NOV 17" */
    int selected_count;
    EchoCalItem selected[ECHO_CAL_AGENDA_MAX];
    /* Up to three agenda entries per day of the displayed month, so tapping
     * a date can show that date's schedule without re-reading the file. */
    unsigned char day_agenda_count[32];
    EchoCalItem day_agenda[32][ECHO_CAL_DAY_MAX];
} EchoCalendarInfo;

/* Local todo list from /var/lib/echo-nano/todo.conf. */
typedef struct {
    int present;
    int errors;
    int count;              /* items in the file (text[] holds at most 6) */
    int open;               /* open items across the whole file */
    int stale;              /* last edit is older than 30 days */
    char updated[16];
    char text[ECHO_TODO_MAX][40];
    int done[ECHO_TODO_MAX];
    int priority[ECHO_TODO_MAX];   /* 0 high, 1 medium, 2 low */
    char due[ECHO_TODO_MAX][8];    /* HH:MM, empty when none */
} EchoTodoInfo;

/* Real service log window.  The daemon reads the systemd journal itself;
 * nothing here is sample text.  te_misses and imu_failed are counters, not
 * a severity filter. */
typedef struct {
    int valid;              /* journal could be read */
    int window;             /* lines examined */
    int errors;             /* lines matching the error words */
    int lines;              /* recent lines copied below */
    char note[48];
    char line[ECHO_LOG_LINES][72];
    uint64_t te_misses;
    int te_valid;
} EchoLogInfo;

/* One coherent snapshot handed from the sampler thread to the UI.  The UI
 * never reads hardware directly and never calls into the IMU driver. */
typedef struct {
    uint64_t seq;

    int cpu_valid;
    double cpu_percent;

    int ram_valid;
    int ram_percent;
    char ram_used[16];
    char ram_total[16];

    int battery_valid;
    BatteryData battery;

    int imu_valid;      /* sample values are usable */
    int pose_valid;     /* roll/pitch/yaw are valid */
    double accel_mps2[3];
    double gyro_rps[3];
    double temperature_c;
    double roll_deg, pitch_deg, yaw_deg;
    uint64_t imu_timestamp_ns;
    uint64_t imu_age_ms;    /* age at snapshot copy time */
    unsigned imu_rate_hz;
    int imu_cal_gyro;       /* calibration loaded and applied */
    int imu_cal_accel;
    uint64_t imu_reads_ok, imu_reads_failed;
    char imu_status[64];

    int module_valid;
    char module_name[40];
    char module_text[128];

    char clock_hm[12];      /* local time, configured 24h/12h format */
    char clock_hms[16];     /* same format with seconds */
    char date[12];          /* configured YMD/DMY/MDY */
    char weekday[8];        /* C-locale abbreviation, e.g. Wed */
    char weekday_long[12];  /* WEDNESDAY */
    char date_long[24];     /* NOVEMBER 05, 2026 */
    char month_title[20];   /* NOVEMBER 2026 */
    int time_12h;           /* settings.conf time_format=12h */
    int date_year, date_month, date_day;  /* local calendar date */

    EchoNetInfo net;
    EchoWeatherInfo weather;
    EchoCalendarInfo calendar;
    EchoTodoInfo todo;
    EchoLogInfo log_info;
} DashboardSnapshot;

/* Starts a sampler thread. Returns 0 on success, -1 if the thread could not
 * be created. IMU open failures are non-fatal and retried in the background. */
int dashboard_data_start(void);
void dashboard_data_stop(void);

/* Copies the latest snapshot. Safe to call from the UI thread. */
void dashboard_data_snapshot(DashboardSnapshot *out);

/* Selects the module text file the sampler refreshes once per second. */
void dashboard_data_set_module(const char *name);

#endif
