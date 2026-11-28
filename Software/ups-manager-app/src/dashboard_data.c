/* Composite dashboard snapshot.
 *
 * The sampler thread owns system/battery/module reads only; the MPU6500 is
 * owned by the IMU provider.  dashboard_data_snapshot() merges the provider
 * snapshot into the legacy DashboardSnapshot shape so the current LVGL page
 * needs no change during the Phase 2-B migration.
 */
#define _GNU_SOURCE
#include "dashboard_data.h"

#include "board_data.h"
#include "local_settings.h"
#include "paths.h"
#include "providers/imu_provider.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define TICK_NS 50000000ULL            /* 20 Hz sampler loop */
#define SYSTEM_PERIOD_NS 1000000000ULL /* 1 Hz */
#define BATTERY_PERIOD_NS 2000000000ULL
#define LOCAL_PERIOD_NS 5000000000ULL  /* calendar/todo file reads */
#define LOG_PERIOD_NS 15000000000ULL   /* journal window */
#define ONLINE_PERIOD_NS 250000000ULL  /* charger plug/unplug watch */

static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_t s_thread;
static int s_started;
static volatile int s_running;
static DashboardSnapshot s_snapshot;
static char s_module[40];
static char s_date_format[8] = "ymd";

static uint64_t monotonic_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static void sleep_until(uint64_t deadline)
{
    struct timespec ts = {
        .tv_sec = (time_t)(deadline / 1000000000ULL),
        .tv_nsec = (long)(deadline % 1000000000ULL),
    };
    while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL) == EINTR) {
    }
}

/* English names, independent of the process locale: the panel is an
 * English-language instrument and the page typography must not change with
 * the shell's LANG. */
static const char *const k_month_names[12] = {
    "JANUARY", "FEBRUARY", "MARCH", "APRIL", "MAY", "JUNE", "JULY",
    "AUGUST", "SEPTEMBER", "OCTOBER", "NOVEMBER", "DECEMBER",
};

static const char *const k_weekday_names[7] = {
    "SUNDAY", "MONDAY", "TUESDAY", "WEDNESDAY", "THURSDAY", "FRIDAY",
    "SATURDAY",
};

/* Format the wall-clock fields into dst.  Called with s_lock held from the
 * sampler, and from dashboard_data_snapshot() on a private copy, so the two
 * paths can never interleave.  Deriving the strings at snapshot time (not
 * only once per sampler tick) means a slow frame can never show a stale
 * second: every UI pass gets the current time. */
static void format_clock_strings(DashboardSnapshot *dst, int time_12h,
                                 const char *date_format)
{
    char hm[12], hms[16], date[12], weekday[8];
    char weekday_long[12] = "---", date_long[24] = "--";
    char month_title[20] = "--";
    int year = 0, month = 0, day = 0;
    time_t now = time(NULL);
    struct tm tm;
    if (localtime_r(&now, &tm)) {
        if (time_12h) {
            int h12 = tm.tm_hour % 12;
            if (h12 == 0)
                h12 = 12;
            const char *pm = tm.tm_hour < 12 ? "AM" : "PM";
            snprintf(hm, sizeof(hm), "%d:%02d %s", h12, tm.tm_min, pm);
            snprintf(hms, sizeof(hms), "%d:%02d:%02d %s", h12, tm.tm_min,
                     tm.tm_sec, pm);
        } else {
            strftime(hm, sizeof(hm), "%H:%M", &tm);
            strftime(hms, sizeof(hms), "%H:%M:%S", &tm);
        }
        if (date_format && !strcmp(date_format, "dmy"))
            strftime(date, sizeof(date), "%d/%m/%Y", &tm);
        else if (date_format && !strcmp(date_format, "mdy"))
            strftime(date, sizeof(date), "%m/%d/%Y", &tm);
        else
            strftime(date, sizeof(date), "%Y-%m-%d", &tm);
        strftime(weekday, sizeof(weekday), "%a", &tm);
        year = tm.tm_year + 1900;
        month = tm.tm_mon + 1;
        day = tm.tm_mday;
        snprintf(weekday_long, sizeof(weekday_long), "%s",
                 k_weekday_names[tm.tm_wday]);
        snprintf(date_long, sizeof(date_long), "%s %02d, %d",
                 k_month_names[tm.tm_mon], day, year);
        snprintf(month_title, sizeof(month_title), "%s %d",
                 k_month_names[tm.tm_mon], year);
    } else {
        strcpy(hm, "--:--");
        strcpy(hms, "--:--:--");
        strcpy(date, "--");
        strcpy(weekday, "---");
    }
    strcpy(dst->clock_hm, hm);
    strcpy(dst->clock_hms, hms);
    strcpy(dst->date, date);
    strcpy(dst->weekday, weekday);
    snprintf(dst->weekday_long, sizeof(dst->weekday_long), "%s",
             weekday_long);
    snprintf(dst->date_long, sizeof(dst->date_long), "%s", date_long);
    snprintf(dst->month_title, sizeof(dst->month_title), "%s", month_title);
    dst->time_12h = time_12h;
    dst->date_year = year;
    dst->date_month = month;
    dst->date_day = day;
}

static void sample_system(void)
{
    double cpu = board_cpu_load();
    char ram[32] = "";
    int ram_pct = 0;
    board_mem_usage(ram, sizeof(ram), &ram_pct);

    EchoLocalSettings local;
    echo_local_settings_load(&local);

    pthread_mutex_lock(&s_lock);
    s_snapshot.cpu_valid = cpu >= 0;
    s_snapshot.cpu_percent = cpu;
    s_snapshot.ram_valid = ram_pct >= 0;
    s_snapshot.ram_percent = ram_pct;
    char *slash = strchr(ram, '/');
    if (slash) {
        *slash = 0;
        snprintf(s_snapshot.ram_used, sizeof(s_snapshot.ram_used), "%s", ram);
        snprintf(s_snapshot.ram_total, sizeof(s_snapshot.ram_total), "%s",
                 slash + 1);
    } else {
        strcpy(s_snapshot.ram_used, ram);
        s_snapshot.ram_total[0] = 0;
    }
    snprintf(s_date_format, sizeof(s_date_format), "%s", local.date_format);
    format_clock_strings(&s_snapshot, echo_local_settings_is_12h(&local),
                         local.date_format);
    s_snapshot.seq++;
    pthread_mutex_unlock(&s_lock);
}

static void sample_battery(void)
{
    BatteryData battery;
    board_battery_read(&battery);

    pthread_mutex_lock(&s_lock);
    s_snapshot.battery = battery;
    s_snapshot.battery_valid = battery.capacity >= 0;
    s_snapshot.seq++;
    pthread_mutex_unlock(&s_lock);
}

static void sample_module(void)
{
    char name[40], text[128] = "";
    pthread_mutex_lock(&s_lock);
    snprintf(name, sizeof(name), "%s", s_module);
    pthread_mutex_unlock(&s_lock);

    int valid = name[0] && board_read_module(name, text, sizeof(text)) == 0;
    pthread_mutex_lock(&s_lock);
    snprintf(s_snapshot.module_name, sizeof(s_snapshot.module_name), "%s",
             name);
    snprintf(s_snapshot.module_text, sizeof(s_snapshot.module_text), "%s",
             text);
    s_snapshot.module_valid = valid;
    s_snapshot.seq++;
    pthread_mutex_unlock(&s_lock);
}

typedef struct {
    char key[24];
    char when[12];
    char title[40];
} CalEvent;

static void chomp(char *s)
{
    size_t n = strlen(s);
    while (n && (s[n - 1] == '\n' || s[n - 1] == '\r'))
        s[--n] = 0;
}

static void file_mtime(const char *path, char *out, size_t n)
{
    out[0] = 0;
    struct stat st;
    if (stat(path, &st) != 0)
        return;
    struct tm tm;
    if (localtime_r(&st.st_mtime, &tm))
        strftime(out, n, "%m-%d %H:%M", &tm);
}

static int cal_cmp(const void *a, const void *b)
{
    return strcmp(((const CalEvent *)a)->key, ((const CalEvent *)b)->key);
}

static int cal_when_cmp(const void *a, const void *b)
{
    return strcmp(((const CalEvent *)a)->when, ((const CalEvent *)b)->when);
}

static int cal_days_in_month(int y, int m)
{
    static const int days[12] = {31, 28, 31, 30, 31, 30,
                                 31, 31, 30, 31, 30, 31};
    if (m < 1 || m > 12)
        return 30;
    if (m == 2 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0))
        return 29;
    return days[m - 1];
}

static const char *const cal_month_short[12] = {
    "JAN", "FEB", "MAR", "APR", "MAY", "JUN",
    "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"};
static const char *const cal_month_long[12] = {
    "JANUARY", "FEBRUARY", "MARCH", "APRIL", "MAY", "JUNE",
    "JULY", "AUGUST", "SEPTEMBER", "OCTOBER", "NOVEMBER", "DECEMBER"};
static const char *const cal_week_short[7] = {
    "SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT"};

/* `Title | note` keeps the file untouched; the note is split off for the
 * agenda only, so a file written for the old single-line format still shows
 * the full title when no separator is present. */
static void cal_split_note(const char *raw, char *title, size_t tn,
                           char *note, size_t nn)
{
    const char *sep = strstr(raw, " | ");
    if (!sep) {
        snprintf(title, tn, "%s", raw);
        note[0] = 0;
        return;
    }
    size_t n = (size_t)(sep - raw);
    if (n >= tn)
        n = tn - 1;
    memcpy(title, raw, n);
    title[n] = 0;
    snprintf(note, nn, "%s", sep + 3);
}

typedef struct {
    int y, mo, d, hh, mi;
    char raw[72];
} CalRaw;

/* Calendar is a plain local file:
 *   YYYY-MM-DD HH:MM title
 * Lines starting with # and blank lines are ignored.  Malformed lines are
 * counted and reported on the page; they are never invented into events. */
static void sample_calendar(EchoCalendarInfo *cal, int year, int month, int day)
{
    memset(cal, 0, sizeof(*cal));
    FILE *f = fopen(ECHO_CALENDAR_PATH, "r");
    if (!f)
        return;
    cal->present = 1;
    file_mtime(ECHO_CALENDAR_PATH, cal->updated, sizeof(cal->updated));

    time_t now = time(NULL);
    struct tm tm;
    int hour = 0, minute = 0;
    if (localtime_r(&now, &tm)) {
        hour = tm.tm_hour;
        minute = tm.tm_min;
    }
    char nowkey[24];
    snprintf(nowkey, sizeof(nowkey), "%04d-%02d-%02d %02d:%02d",
             year, month, day, hour, minute);

    /* The page normally shows the current month and today.  calendar.view
     * (written by `echodashctl calendar view/select`) can pin another month
     * or date; invalid or stale contents fall back to today. */
    int vy = year, vm = month, vd = day;
    FILE *vf = fopen(ECHO_CALENDAR_VIEW_PATH, "r");
    if (vf) {
        int yy = 0, mm = 0, dd = 0;
        char vline[128];
        while (fgets(vline, sizeof(vline), vf)) {
            int v = 0;
            if (sscanf(vline, "year=%d", &v) == 1)
                yy = v;
            else if (sscanf(vline, "month=%d", &v) == 1)
                mm = v;
            else if (sscanf(vline, "day=%d", &v) == 1)
                dd = v;
        }
        fclose(vf);
        if (yy >= 1970 && yy <= 2100 && mm >= 1 && mm <= 12) {
            vy = yy;
            vm = mm;
            if (dd >= 1 && dd <= cal_days_in_month(vy, vm))
                vd = dd;
            else
                vd = (vy == year && vm == month) ? day : 1;
        }
    }
    cal->view_year = vy;
    cal->view_month = vm;
    cal->selected_day = vd;
    cal->selected_is_today = (vy == year && vm == month && vd == day);
    snprintf(cal->view_month_label, sizeof(cal->view_month_label), "%s %d",
             cal_month_long[vm - 1], vy);
    struct tm probe = {0};
    probe.tm_year = vy - 1900;
    probe.tm_mon = vm - 1;
    probe.tm_mday = vd;
    probe.tm_hour = 12;
    if (mktime(&probe) != (time_t)-1 && probe.tm_wday >= 0 &&
        probe.tm_wday <= 6)
        snprintf(cal->selected_label, sizeof(cal->selected_label),
                 "%s, %s %d", cal_week_short[probe.tm_wday],
                 cal_month_short[vm - 1], vd);
    else
        snprintf(cal->selected_label, sizeof(cal->selected_label),
                 "%s %d", cal_month_short[vm - 1], vd);

    CalRaw raws[96];
    int nraw = 0;
    CalEvent events[64];
    int n = 0;
    CalEvent today[ECHO_CAL_MAX];
    int ntoday = 0;
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        chomp(line);
        if (!line[0] || line[0] == '#')
            continue;
        int y, mo, d, hh, mi, off = 0;
        int fields = sscanf(line, "%d-%d-%d %d:%d %n",
                            &y, &mo, &d, &hh, &mi, &off);
        if (fields == 5 && off > 0 && y >= 1970 && mo >= 1 && mo <= 12 &&
            d >= 1 && d <= 31 && hh >= 0 && hh < 24 && mi >= 0 && mi < 60) {
            char *title = line + off;
            while (*title == ' ' || *title == '\t')
                title++;
            if (!*title) {
                cal->errors++;
                continue;
            }
            if (nraw < (int)(sizeof(raws) / sizeof(raws[0]))) {
                raws[nraw].y = y;
                raws[nraw].mo = mo;
                raws[nraw].d = d;
                raws[nraw].hh = hh;
                raws[nraw].mi = mi;
                snprintf(raws[nraw].raw, sizeof(raws[nraw].raw), "%s",
                         title);
                nraw++;
            }
            if (y == year && mo == month && d == day &&
                ntoday < ECHO_CAL_MAX) {
                snprintf(today[ntoday].when, sizeof(today[0].when),
                         "%02d:%02d", hh, mi);
                snprintf(today[ntoday].title, sizeof(today[0].title), "%s",
                         title);
                ntoday++;
            }
            snprintf(events[n].key, sizeof(events[n].key),
                     "%04d-%02d-%02d %02d:%02d", y, mo, d, hh, mi);
            if (strcmp(events[n].key, nowkey) < 0)
                continue;
            snprintf(events[n].when, sizeof(events[n].when),
                     "%02d-%02d %02d:%02d", mo, d, hh, mi);
            snprintf(events[n].title, sizeof(events[n].title), "%s", title);
            n++;
            if (n >= (int)(sizeof(events) / sizeof(events[0])))
                break;
        } else {
            cal->errors++;
        }
    }
    fclose(f);
    qsort(events, (size_t)n, sizeof(events[0]), cal_cmp);
    cal->count = n < ECHO_CAL_MAX ? n : ECHO_CAL_MAX;
    for (int i = 0; i < cal->count; i++) {
        memcpy(cal->when[i], events[i].when, sizeof(cal->when[i]));
        memcpy(cal->title[i], events[i].title, sizeof(cal->title[i]));
    }
    qsort(today, (size_t)ntoday, sizeof(today[0]), cal_when_cmp);
    cal->today_count = ntoday;
    for (int i = 0; i < ntoday; i++) {
        memcpy(cal->today_time[i], today[i].when,
               sizeof(cal->today_time[i]));
        memcpy(cal->today_title[i], today[i].title,
               sizeof(cal->today_title[i]));
    }

    /* Agenda for every visible day, and in detail for the selected date.
     * Insertion sort by time keeps three rows readable without allocation. */
    int dim = cal_days_in_month(vy, vm);
    if (dim > 31)
        dim = 31;
    for (int i = 0; i < nraw; i++) {
        if (raws[i].y != vy || raws[i].mo != vm || raws[i].d < 1 ||
            raws[i].d > dim)
            continue;
        int slot = cal->day_agenda_count[raws[i].d];
        int max = ECHO_CAL_DAY_MAX;
        if (slot < max) {
            EchoCalItem *it = &cal->day_agenda[raws[i].d][slot];
            snprintf(it->time, sizeof(it->time), "%02d:%02d", raws[i].hh,
                     raws[i].mi);
            cal_split_note(raws[i].raw, it->title, sizeof(it->title),
                           it->note, sizeof(it->note));
            cal->day_agenda_count[raws[i].d] = (unsigned char)(slot + 1);
        }
        if (cal->day_events[raws[i].d] < 3)
            cal->day_events[raws[i].d]++;
    }
    for (int d = 1; d <= dim; d++) {
        EchoCalItem *list = cal->day_agenda[d];
        int cnt = cal->day_agenda_count[d];
        for (int i = 1; i < cnt; i++) {
            EchoCalItem key = list[i];
            int j = i - 1;
            while (j >= 0 && strcmp(list[j].time, key.time) > 0) {
                list[j + 1] = list[j];
                j--;
            }
            list[j + 1] = key;
        }
    }
    int sc = cal->day_agenda_count[vd];
    if (sc > ECHO_CAL_AGENDA_MAX)
        sc = ECHO_CAL_AGENDA_MAX;
    cal->selected_count = sc;
    for (int i = 0; i < sc; i++)
        cal->selected[i] = cal->day_agenda[vd][i];
}

/* Optional trailing metadata on a todo line:
 *   [ ] Call the dentist !high @09:30
 * The tokens are stripped from the title, so a file written before this
 * format existed still shows exactly the text the user typed.  Unknown
 * tokens are left alone rather than guessed at. */
static void todo_parse_meta(char *text, int *priority, char *due, size_t due_n)
{
    *priority = 1;
    due[0] = 0;
    for (;;) {
        size_t n = strlen(text);
        while (n && (text[n - 1] == ' ' || text[n - 1] == '\t'))
            text[--n] = 0;
        char *sp = strrchr(text, ' ');
        char *tok = sp ? sp + 1 : text;
        if (tok[0] == '!') {
            int p;
            if (!strcasecmp(tok, "!high") || !strcasecmp(tok, "!hi") ||
                !strcasecmp(tok, "!h"))
                p = 0;
            else if (!strcasecmp(tok, "!med") || !strcasecmp(tok, "!medium") ||
                     !strcasecmp(tok, "!m"))
                p = 1;
            else if (!strcasecmp(tok, "!low") || !strcasecmp(tok, "!lo") ||
                     !strcasecmp(tok, "!l"))
                p = 2;
            else
                break;
            *priority = p;
            *tok = 0;
            continue;
        }
        if (tok[0] == '@') {
            int hh, mi;
            if (sscanf(tok + 1, "%d:%d", &hh, &mi) == 2 && hh >= 0 &&
                hh < 24 && mi >= 0 && mi < 60) {
                snprintf(due, due_n, "%02d:%02d", hh, mi);
                *tok = 0;
                continue;
            }
        }
        break;
    }
    size_t n = strlen(text);
    while (n && (text[n - 1] == ' ' || text[n - 1] == '\t'))
        text[--n] = 0;
}

static void todo_swap(EchoTodoInfo *todo, int a, int b)
{
    char text[sizeof(todo->text[0])];
    memcpy(text, todo->text[a], sizeof(text));
    memcpy(todo->text[a], todo->text[b], sizeof(text));
    memcpy(todo->text[b], text, sizeof(text));
    int done = todo->done[a];
    todo->done[a] = todo->done[b];
    todo->done[b] = done;
    int prio = todo->priority[a];
    todo->priority[a] = todo->priority[b];
    todo->priority[b] = prio;
    char due[sizeof(todo->due[0])];
    memcpy(due, todo->due[a], sizeof(due));
    memcpy(todo->due[a], todo->due[b], sizeof(due));
    memcpy(todo->due[b], due, sizeof(due));
}

/* Todo is a plain local file:
 *   [ ] open item
 *   [x] finished item
 * No service, account or sync is involved. */
static void sample_todo(EchoTodoInfo *todo)
{
    memset(todo, 0, sizeof(*todo));
    FILE *f = fopen(ECHO_TODO_PATH, "r");
    if (!f)
        return;
    todo->present = 1;
    file_mtime(ECHO_TODO_PATH, todo->updated, sizeof(todo->updated));
    struct stat st;
    if (stat(ECHO_TODO_PATH, &st) == 0) {
        time_t now = time(NULL);
        if (st.st_mtime > 0 && now - st.st_mtime > 30 * 86400)
            todo->stale = 1;
    }

    char line[256];
    while (fgets(line, sizeof(line), f)) {
        chomp(line);
        if (!line[0] || line[0] == '#')
            continue;
        if (line[0] == '[' && line[2] == ']' &&
            (line[1] == ' ' || line[1] == 'x' || line[1] == 'X')) {
            char *text = line + 3;
            while (*text == ' ' || *text == '\t')
                text++;
            if (!*text) {
                todo->errors++;
                continue;
            }
            int done = line[1] == 'x' || line[1] == 'X';
            int priority;
            char due[8];
            todo_parse_meta(text, &priority, due, sizeof(due));
            if (!*text) {
                todo->errors++;
                continue;
            }
            if (!done)
                todo->open++;
            if (todo->count < ECHO_TODO_MAX) {
                snprintf(todo->text[todo->count], sizeof(todo->text[0]),
                         "%.*s", (int)sizeof(todo->text[0]) - 1, text);
                todo->done[todo->count] = done;
                todo->priority[todo->count] = priority;
                snprintf(todo->due[todo->count], sizeof(todo->due[0]), "%s",
                         due);
            }
            todo->count++;
        } else {
            todo->errors++;
        }
    }
    fclose(f);
    /* Open tasks first, completed ones after: the list stays useful without
     * hiding what was finished.  The order is stable within each group. */
    int stored = todo->count < ECHO_TODO_MAX ? todo->count : ECHO_TODO_MAX;
    for (int i = 1; i < stored; i++) {
        if (todo->done[i])
            continue;
        int j = i;
        while (j > 0 && todo->done[j - 1]) {
            todo_swap(todo, j, j - 1);
            j--;
        }
    }
}

/* Reads the service's own journal window.  This is real device output, not
 * sample data: the daemon is in the systemd-journal group for read access.
 * If the journal is unavailable the page shows that fact instead of stale
 * or invented lines. */
static void sample_log(EchoLogInfo *log)
{
    memset(log, 0, sizeof(*log));

    FILE *tf = fopen(ECHO_TE_STATE_PATH, "r");
    if (tf) {
        char line[256];
        if (fgets(line, sizeof(line), tf)) {
            char *m = strstr(line, " misses=");
            if (m) {
                log->te_misses = strtoull(m + 8, NULL, 10);
                log->te_valid = 1;
            }
        }
        fclose(tf);
    }

    FILE *p = popen("journalctl -u echo-nano-display -n 200 --no-pager "
                    "-o cat 2>/dev/null", "r");
    if (!p) {
        snprintf(log->note, sizeof(log->note), "journal unavailable");
        return;
    }
    char ring[ECHO_LOG_LINES][72];
    char line[512];
    int seen = 0, nonempty = 0, errors = 0;
    while (fgets(line, sizeof(line), p)) {
        seen++;
        chomp(line);
        if (!line[0])
            continue;
        if (strcasestr(line, "error") || strcasestr(line, "fail") ||
            strcasestr(line, "unable") || strcasestr(line, "timeout") ||
            strcasestr(line, "refused") || strcasestr(line, "panic") ||
            strcasestr(line, "critical"))
            errors++;
        snprintf(ring[nonempty % ECHO_LOG_LINES], sizeof(ring[0]), "%s", line);
        nonempty++;
    }
    int rc = pclose(p);
    if (nonempty == 0) {
        snprintf(log->note, sizeof(log->note),
                 rc ? "journal unavailable (permission)" : "journal is empty");
        return;
    }
    log->valid = 1;
    log->window = seen;
    log->errors = errors;
    snprintf(log->note, sizeof(log->note), "journald - %d lines", seen);
    int first = nonempty > ECHO_LOG_LINES ? nonempty - ECHO_LOG_LINES : 0;
    log->lines = nonempty - first;
    for (int i = first; i < nonempty; i++)
        memcpy(log->line[i - first], ring[i % ECHO_LOG_LINES],
               sizeof(log->line[0]));
}

static void *sampler_thread(void *arg)
{
    (void)arg;
    uint64_t next_system = 0;
    uint64_t next_battery = 0;
    uint64_t next_local = 0;
    uint64_t next_log = 0;
    uint64_t next_tick = monotonic_ns();
    uint64_t next_online = 0;
    int last_online = -1;

    while (s_running) {
        uint64_t now = monotonic_ns();
        int year = 0, month = 0, day = 0;
        if (now >= next_system) {
            sample_system();
            if (s_module[0])
                sample_module();
            pthread_mutex_lock(&s_lock);
            year = s_snapshot.date_year;
            month = s_snapshot.date_month;
            day = s_snapshot.date_day;
            pthread_mutex_unlock(&s_lock);
            /* Sleep to the next wall-clock second rather than "now + 1 s":
             * relative scheduling accumulates the sample and loop cost and
             * slowly drifts against the second the user sees. */
            struct timespec rt;
            if (clock_gettime(CLOCK_REALTIME, &rt) == 0)
                next_system = monotonic_ns() +
                              (1000000000ULL - (uint64_t)rt.tv_nsec);
            if (next_system <= now)
                next_system = now + SYSTEM_PERIOD_NS;
        }
        if (now >= next_online) {
            /* One tiny sysfs read every 250 ms: the charger IRQ updates this
             * attribute immediately, and a plug/unplug should appear on the
             * panel right away instead of waiting for the 2 s battery pass. */
            char ob[8] = "";
            int fd = open("/sys/class/power_supply/bq25890-charger-0/online",
                          O_RDONLY | O_CLOEXEC);
            int on = -1;
            if (fd >= 0) {
                ssize_t rn = read(fd, ob, sizeof(ob) - 1);
                close(fd);
                if (rn > 0)
                    on = ob[0] == '1';
            }
            if (on >= 0 && last_online >= 0 && on != last_online)
                next_battery = 0;
            if (on >= 0)
                last_online = on;
            next_online = now + ONLINE_PERIOD_NS;
        }
        if (now >= next_battery) {
            sample_battery();
            next_battery = now + BATTERY_PERIOD_NS;
        }
        if (now >= next_local) {
            EchoCalendarInfo cal;
            EchoTodoInfo todo;
            sample_calendar(&cal, year, month, day);
            sample_todo(&todo);
            pthread_mutex_lock(&s_lock);
            s_snapshot.calendar = cal;
            s_snapshot.todo = todo;
            s_snapshot.seq++;
            pthread_mutex_unlock(&s_lock);
            next_local = now + LOCAL_PERIOD_NS;
        }
        if (now >= next_log) {
            EchoLogInfo log;
            sample_log(&log);
            pthread_mutex_lock(&s_lock);
            s_snapshot.log_info = log;
            s_snapshot.seq++;
            pthread_mutex_unlock(&s_lock);
            next_log = now + LOG_PERIOD_NS;
        }
        next_tick += TICK_NS;
        if (next_tick <= now)
            next_tick = now + TICK_NS;
        sleep_until(next_tick);
    }
    return NULL;
}

int dashboard_data_start(void)
{
    if (s_started)
        return 0;
    memset(&s_snapshot, 0, sizeof(s_snapshot));
    s_running = 1;
    if (pthread_create(&s_thread, NULL, sampler_thread, NULL) != 0) {
        s_running = 0;
        fprintf(stderr, "dashboard data: cannot create sampler thread: %s\n",
                strerror(errno));
        return -1;
    }
    pthread_setname_np(s_thread, "echo-data");
    s_started = 1;
    /* Network and weather are independent providers: a failure in either
     * never prevents the system sampler or the IMU from running. */
    if (echo_net_provider_start() != 0)
        fprintf(stderr, "dashboard data: network provider unavailable\n");
    if (echo_weather_provider_start() != 0)
        fprintf(stderr, "dashboard data: weather provider unavailable\n");
    return 0;
}

void dashboard_data_stop(void)
{
    if (!s_started)
        return;
    s_running = 0;
    pthread_join(s_thread, NULL);
    echo_net_provider_stop();
    echo_weather_provider_stop();
    s_started = 0;
}

void dashboard_data_snapshot(DashboardSnapshot *out)
{
    if (!out)
        return;
    memset(out, 0, sizeof(*out));
    pthread_mutex_lock(&s_lock);
    *out = s_snapshot;
    char date_format[8];
    snprintf(date_format, sizeof(date_format), "%s", s_date_format);
    pthread_mutex_unlock(&s_lock);
    /* Refresh the wall clock for this exact snapshot.  The sampler already
     * ticks at 1 Hz, but the UI runs on its own phase; formatting here keeps
     * the seconds field current on every pass, so the clock can never show
     * the same second twice or skip one because the two cadences drifted. */
    format_clock_strings(out, out->time_12h, date_format);

    echo_net_provider_snapshot(&out->net);
    echo_weather_provider_snapshot(&out->weather);

    EchoImuSnapshot imu;
    if (echo_imu_provider_snapshot(&imu) != 0 ||
        imu.meta.state == ECHO_DATA_INVALID) {
        out->imu_valid = 0;
        out->pose_valid = 0;
        out->imu_age_ms = UINT64_MAX;
        snprintf(out->imu_status, sizeof(out->imu_status), "offline");
        return;
    }

    int usable = imu.meta.state == ECHO_DATA_VALID ||
                 imu.meta.state == ECHO_DATA_STALE;
    out->imu_valid = usable;
    out->pose_valid = usable && imu.pose_valid;
    memcpy(out->accel_mps2, imu.accel_mps2, sizeof(out->accel_mps2));
    memcpy(out->gyro_rps, imu.gyro_rps, sizeof(out->gyro_rps));
    out->temperature_c = imu.temperature_c;
    out->roll_deg = imu.roll_rad * 57.29577951308232;
    out->pitch_deg = imu.pitch_rad * 57.29577951308232;
    out->yaw_deg = imu.yaw_relative_rad * 57.29577951308232;
    out->imu_timestamp_ns = imu.sample_ns;
    out->imu_age_ms = imu.age_ms;
    out->imu_rate_hz = imu.sample_rate_hz;
    out->imu_cal_gyro = imu.cal_gyro;
    out->imu_cal_accel = imu.cal_accel;
    out->imu_reads_ok = imu.reads_ok;
    out->imu_reads_failed = imu.reads_failed;
    switch (imu.meta.state) {
    case ECHO_DATA_VALID:
        snprintf(out->imu_status, sizeof(out->imu_status), "ready");
        break;
    case ECHO_DATA_STALE:
        snprintf(out->imu_status, sizeof(out->imu_status), "stale");
        break;
    default:
        snprintf(out->imu_status, sizeof(out->imu_status), "%.60s",
                 imu.last_error[0] ? imu.last_error : "error");
        break;
    }
}

void dashboard_data_set_module(const char *name)
{
    pthread_mutex_lock(&s_lock);
    snprintf(s_module, sizeof(s_module), "%s", name ? name : "");
    pthread_mutex_unlock(&s_lock);
}
