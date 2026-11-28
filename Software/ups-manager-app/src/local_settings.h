#ifndef ECHO_LOCAL_SETTINGS_H
#define ECHO_LOCAL_SETTINGS_H

/* Local, device-owned preferences.  This file deliberately holds no network
 * endpoint, host name or credential: the display daemon, the weather provider
 * and the sampler all run on this device and only need local presentation
 * choices.  /var/lib/echo-nano/settings.conf is written through
 * `echodashctl settings set` so Studio never edits the daemon's runtime
 * state directly. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "paths.h"

typedef struct {
    int refresh_seconds;    /* weather refresh period, 60..86400 */
    char default_page[32];  /* page shown after a daemon restart */
    char time_format[8];    /* "24h" or "12h" */
    char date_format[8];    /* "ymd", "dmy" or "mdy" */
    char units[12];         /* "metric" or "imperial" */
} EchoLocalSettings;

static inline void echo_local_settings_defaults(EchoLocalSettings *s)
{
    memset(s, 0, sizeof(*s));
    s->refresh_seconds = 600;
    s->default_page[0] = 0; /* empty: keep the last page in config.conf */
    strcpy(s->time_format, "24h");
    strcpy(s->date_format, "ymd");
    strcpy(s->units, "metric");
}

static inline void echo_trim(char *s)
{
    size_t n = strlen(s);
    while (n && (s[n - 1] == '\n' || s[n - 1] == '\r' || s[n - 1] == ' ' ||
                 s[n - 1] == '\t'))
        s[--n] = 0;
    char *p = s;
    while (*p == ' ' || *p == '\t')
        p++;
    if (p != s)
        memmove(s, p, strlen(p) + 1);
}

/* Missing or malformed values keep their defaults; the file is never
 * required for the daemon to boot. */
static inline int echo_local_settings_load(EchoLocalSettings *s)
{
    echo_local_settings_defaults(s);
    FILE *f = fopen(ECHO_SETTINGS_PATH, "r");
    if (!f)
        return -1;
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        echo_trim(line);
        if (!line[0] || line[0] == '#')
            continue;
        char *eq = strchr(line, '=');
        if (!eq)
            continue;
        *eq++ = 0;
        echo_trim(line);
        echo_trim(eq);
        if (!strcmp(line, "refresh_seconds")) {
            int v = atoi(eq);
            if (v >= 60 && v <= 86400)
                s->refresh_seconds = v;
        } else if (!strcmp(line, "default_page")) {
            snprintf(s->default_page, sizeof(s->default_page), "%s", eq);
        } else if (!strcmp(line, "time_format")) {
            if (!strcmp(eq, "24h") || !strcmp(eq, "12h"))
                snprintf(s->time_format, sizeof(s->time_format), "%s", eq);
        } else if (!strcmp(line, "date_format")) {
            if (!strcmp(eq, "ymd") || !strcmp(eq, "dmy") ||
                !strcmp(eq, "mdy"))
                snprintf(s->date_format, sizeof(s->date_format), "%s", eq);
        } else if (!strcmp(line, "units")) {
            if (!strcmp(eq, "metric") || !strcmp(eq, "imperial"))
                snprintf(s->units, sizeof(s->units), "%s", eq);
        }
    }
    fclose(f);
    return 0;
}

static inline int echo_local_settings_is_12h(const EchoLocalSettings *s)
{
    return !strcmp(s->time_format, "12h");
}

static inline int echo_local_settings_imperial(const EchoLocalSettings *s)
{
    return !strcmp(s->units, "imperial");
}

#endif
