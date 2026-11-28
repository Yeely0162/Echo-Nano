/* Weather provider: Open-Meteo (https://open-meteo.com/).
 *
 * One request returns both the current reading and a four-day daily
 * forecast:
 *
 *   GET https://api.open-meteo.com/v1/forecast?latitude=..&longitude=..
 *       &current=temperature_2m,relative_humidity_2m,apparent_temperature,
 *                precipitation,weather_code,wind_speed_10m,
 *                wind_direction_10m,pressure_msl,uv_index
 *       &daily=weather_code,temperature_2m_max,temperature_2m_min,
 *              precipitation_probability_max,uv_index_max
 *       &timezone=auto&forecast_days=4
 *
 * No API key, token or registration is used.  The provider owns its own
 * thread so a slow HTTPS request can never stall the sampler or the LVGL
 * thread.  The daemon is the only writer of the location file; Studio and
 * echodashctl change it through `echodashctl weather ...`, which writes
 * /var/lib/echo-nano/weather.conf.
 *
 * Open-Meteo expects WGS-84 coordinates, so the old GCJ-02 shift is not
 * applied.  Location is manual (weather.conf) or automatic (ipinfo.io), with
 * the saved manual coordinates as fallback.  A failed request keeps the last
 * good reading and marks it STALE; without any good reading the state is
 * ERROR.  Nothing is invented. */
#define _GNU_SOURCE
#include "providers/weather_provider.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "paths.h"
#include "local_settings.h"

/* Refresh period: 15 minutes by default (inside the 15-30 minute band the
 * page promises).  A stale reading is marked after twice that period. */
#define WEATHER_PERIOD_NS 900000000000ULL
#define WEATHER_PERIOD_MAX_NS 1800000000000ULL
#define WEATHER_STALE_MIN_S 1800
#define CURL_TIMEOUT "10"

static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_t s_thread;
static int s_started;
static volatile int s_running;
static EchoWeatherInfo s_info;

typedef struct {
    char provider[16];   /* informational; Open-Meteo is the only backend */
    char mode[8];        /* auto / manual */
    double lat, lon;
    int have_coords;
    int imperial;
    char place[40];
} WeatherConfig;

typedef struct {
    double lat, lon;
    char place[40];
    char country[8];
    int have;
} Location;

static uint64_t monotonic_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static void sleep_ms(unsigned ms)
{
    struct timespec ts = { .tv_sec = ms / 1000,
                           .tv_nsec = (long)(ms % 1000) * 1000000L };
    while (nanosleep(&ts, &ts) == -1 && errno == EINTR) {
    }
}

static void trim_line(char *s)
{
    size_t n = strlen(s);
    while (n && (s[n - 1] == '\n' || s[n - 1] == '\r' || s[n - 1] == ' ' ||
                 s[n - 1] == '\t'))
        s[--n] = 0;
    size_t i = 0;
    while (s[i] == ' ' || s[i] == '\t')
        i++;
    if (i)
        memmove(s, s + i, strlen(s + i) + 1);
}

static void load_config(WeatherConfig *c)
{
    memset(c, 0, sizeof(*c));
    snprintf(c->provider, sizeof(c->provider), "open-meteo");
    snprintf(c->mode, sizeof(c->mode), "auto");
    EchoLocalSettings local;
    echo_local_settings_load(&local);
    c->imperial = echo_local_settings_imperial(&local);
    FILE *f = fopen(ECHO_WEATHER_CFG_PATH, "r");
    if (!f)
        return;
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        trim_line(line);
        if (!line[0] || line[0] == '#')
            continue;
        char *eq = strchr(line, '=');
        if (!eq)
            continue;
        *eq++ = 0;
        trim_line(line);
        trim_line(eq);
        if (!strcmp(line, "provider")) {
            snprintf(c->provider, sizeof(c->provider), "%.15s", eq);
        } else if (!strcmp(line, "mode")) {
            if (!strcmp(eq, "manual"))
                snprintf(c->mode, sizeof(c->mode), "manual");
            else
                snprintf(c->mode, sizeof(c->mode), "auto");
        } else if (!strcmp(line, "latitude")) {
            c->lat = atof(eq);
            c->have_coords = 1;
        } else if (!strcmp(line, "longitude")) {
            c->lon = atof(eq);
            c->have_coords = 1;
        } else if (!strcmp(line, "place")) {
            snprintf(c->place, sizeof(c->place), "%.39s", eq);
        }
        /* `token` and `coord` are accepted but ignored: Open-Meteo needs no
         * key and always takes WGS-84.  Keeping them means an existing
         * weather.conf still parses without a migration. */
    }
    fclose(f);
}

/* Replace every occurrence of a secret with "***".  Open-Meteo has no token,
 * but curl output is still passed through here so no future secret can leak
 * through an error string. */
static void redact(char *s, const char *secret)
{
    if (!s || !secret || !secret[0])
        return;
    size_t sn = strlen(secret);
    char *p;
    while ((p = strstr(s, secret)) != NULL) {
        size_t tail = strlen(p + sn);
        memmove(p + 3, p + sn, tail + 1);
        memcpy(p, "***", 3);
    }
}

static int write_all(int fd, const char *buf, size_t n)
{
    while (n) {
        ssize_t w = write(fd, buf, n);
        if (w < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        buf += w;
        n -= (size_t)w;
    }
    return 0;
}

/* Runs curl with its URL supplied through a config line on stdin, so the
 * URL never appears in the process table.  stdout and stderr are captured
 * together; the caller gets the JSON on success and a message on failure. */
static int curl_fetch(const char *url, char *out, size_t outn, char *err,
                      size_t errn, const char *secret)
{
    int outp[2], inp[2];
    if (pipe(outp) != 0 || pipe(inp) != 0) {
        snprintf(err, errn, "cannot create pipe: %s", strerror(errno));
        return -1;
    }
    pid_t pid = fork();
    if (pid < 0) {
        close(outp[0]);
        close(outp[1]);
        close(inp[0]);
        close(inp[1]);
        snprintf(err, errn, "cannot run curl: %s", strerror(errno));
        return -1;
    }
    if (pid == 0) {
        dup2(inp[0], STDIN_FILENO);
        dup2(outp[1], STDOUT_FILENO);
        dup2(outp[1], STDERR_FILENO);
        close(inp[0]);
        close(inp[1]);
        close(outp[0]);
        close(outp[1]);
        execlp("curl", "curl", "-fsS", "--max-time", CURL_TIMEOUT,
               "--connect-timeout", "5", "--config", "-", (char *)NULL);
        _exit(127);
    }
    close(inp[0]);
    close(outp[1]);
    char cfg[768];
    int cn = snprintf(cfg, sizeof(cfg), "url = \"%s\"\n", url);
    if (cn <= 0 || cn >= (int)sizeof(cfg))
        cfg[0] = 0;
    if (cfg[0])
        write_all(inp[1], cfg, (size_t)cn);
    close(inp[1]);

    size_t used = 0;
    int overflow = 0;
    char tmp[1024];
    ssize_t r;
    while ((r = read(outp[0], tmp, sizeof(tmp))) > 0) {
        if (used + (size_t)r >= outn) {
            overflow = 1;
            continue;
        }
        memcpy(out + used, tmp, (size_t)r);
        used += (size_t)r;
    }
    close(outp[0]);
    out[used < outn ? used : outn - 1] = 0;

    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    redact(out, secret);
    if (overflow) {
        snprintf(err, errn, "weather response is too large");
        return -1;
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        size_t len = strlen(out);
        while (len && isspace((unsigned char)out[len - 1]))
            out[--len] = 0;
        snprintf(err, errn, "%s", len ? out : "curl failed");
        return -1;
    }
    return 0;
}

/* ------------------------------------------------------------ JSON tiny */

static const char *json_find(const char *from, const char *key)
{
    if (!from || !from[0])
        return NULL;
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(from, pat);
    if (!p)
        return NULL;
    p += strlen(pat);
    while (*p && isspace((unsigned char)*p))
        p++;
    if (*p != ':')
        return NULL;
    p++;
    while (*p && isspace((unsigned char)*p))
        p++;
    return p;
}

static int json_number(const char *from, const char *key, double *v)
{
    const char *p = json_find(from, key);
    if (!p)
        return -1;
    char *end = NULL;
    double n = strtod(p, &end);
    if (end == p)
        return -1;
    *v = n;
    return 0;
}

static int json_string(const char *from, const char *key, char *out, size_t n)
{
    const char *p = json_find(from, key);
    if (!p || *p != '"')
        return -1;
    p++;
    size_t i = 0;
    while (*p && *p != '"' && i + 1 < n) {
        if (*p == '\\' && p[1])
            p++;
        out[i++] = *p++;
    }
    out[i] = 0;
    return 0;
}

/* Returns a pointer to the first object '{' stored under `key`.  The caller
 * passes the *containing* object, never the whole document, so repeated
 * names such as "status" resolve in the intended scope. */
static const char *json_object(const char *from, const char *key)
{
    const char *p = json_find(from, key);
    if (!p)
        return NULL;
    if (*p != '{') {
        p = strchr(p, '{');
        if (!p)
            return NULL;
    }
    return p;
}

static const char *json_array(const char *from, const char *key)
{
    const char *p = json_find(from, key);
    if (!p)
        return NULL;
    if (*p != '[') {
        p = strchr(p, '[');
        if (!p)
            return NULL;
    }
    return p;
}

/* Reads a JSON array of numbers (Open-Meteo returns the daily values as
 * parallel arrays, not as an array of objects).  Missing entries become NAN
 * so a hole in the forecast does not shift the rest. */
static int json_number_array(const char *obj, const char *key, double *out,
                             int max)
{
    const char *p = json_array(obj, key);
    if (!p || !out || max <= 0)
        return 0;
    p++;
    int n = 0;
    while (*p && *p != ']' && n < max) {
        while (*p && (isspace((unsigned char)*p) || *p == ','))
            p++;
        if (!*p || *p == ']')
            break;
        char *end = NULL;
        double v = strtod(p, &end);
        if (end == p) {
            /* null or an unexpected token: skip to the next separator. */
            while (*p && *p != ',' && *p != ']')
                p++;
            out[n++] = NAN;
            continue;
        }
        out[n++] = v;
        p = end;
    }
    return n;
}

/* Reads a JSON array of short strings (daily time[]). */
static int json_string_array(const char *obj, const char *key, char out[][16],
                             int max)
{
    const char *p = json_array(obj, key);
    if (!p || !out || max <= 0)
        return 0;
    p++;
    int n = 0;
    while (*p && *p != ']' && n < max) {
        while (*p && (isspace((unsigned char)*p) || *p == ','))
            p++;
        if (*p != '"') {
            while (*p && *p != ',' && *p != ']')
                p++;
            out[n++][0] = 0;
            continue;
        }
        p++;
        size_t i = 0;
        while (*p && *p != '"' && i + 1 < 16)
            out[n][i++] = *p++;
        out[n][i] = 0;
        if (*p == '"')
            p++;
        n++;
    }
    return n;
}

/* ---------------------------------------------------------- conditions */

/* WMO 4677 weather codes used by Open-Meteo.  The text is chosen so
 * ui_weather_kind_from_text() picks the matching LVGL drawing (clear /
 * partly / cloudy / fog / rain / heavy rain / snow / storm). */
static const char *wmo_text(int code)
{
    switch (code) {
    case 0:
        return "Clear";
    case 1:
        return "Mainly clear";
    case 2:
        return "Partly cloudy";
    case 3:
        return "Overcast";
    case 45:
    case 48:
        return "Fog";
    case 51:
    case 53:
    case 55:
        return "Drizzle";
    case 56:
    case 57:
        return "Freezing drizzle";
    case 61:
        return "Light rain";
    case 63:
        return "Rain";
    case 65:
        return "Heavy rain";
    case 66:
    case 67:
        return "Freezing rain";
    case 71:
        return "Light snow";
    case 73:
        return "Snow";
    case 75:
        return "Heavy snow";
    case 77:
        return "Snow grains";
    case 80:
    case 81:
        return "Rain showers";
    case 82:
        return "Heavy rain";
    case 85:
    case 86:
        return "Snow showers";
    case 95:
        return "Thunderstorm";
    case 96:
    case 99:
        return "Thunderstorm with hail";
    default:
        return "Unknown";
    }
}

static const char *compass_point(double deg)
{
    static const char *const pts[8] = {"N", "NE", "E", "SE",
                                       "S", "SW", "W", "NW"};
    if (!isfinite(deg))
        return "";
    double d = fmod(deg, 360.0);
    if (d < 0)
        d += 360.0;
    return pts[(int)((d + 22.5) / 45.0) % 8];
}

static const char *uv_label(double v)
{
    if (!isfinite(v))
        return "";
    if (v < 3)
        return "LOW";
    if (v < 6)
        return "MODERATE";
    if (v < 8)
        return "HIGH";
    if (v < 11)
        return "VERY HIGH";
    return "EXTREME";
}

static const char *const s_weekdays[7] = {"SUN", "MON", "TUE", "WED",
                                          "THU", "FRI", "SAT"};

static void forecast_day_label(char *out, size_t n, const char *date,
                               int index)
{
    int y = 0, m = 0, d = 0;
    if (date && sscanf(date, "%d-%d-%d", &y, &m, &d) == 3) {
        time_t now = time(NULL);
        struct tm tm;
        if (localtime_r(&now, &tm) && tm.tm_year + 1900 == y &&
            tm.tm_mon + 1 == m && tm.tm_mday == d) {
            snprintf(out, n, "TODAY");
            return;
        }
        struct tm probe = {0};
        probe.tm_year = y - 1900;
        probe.tm_mon = m - 1;
        probe.tm_mday = d;
        probe.tm_hour = 12;
        if (mktime(&probe) != (time_t)-1 && probe.tm_wday >= 0 &&
            probe.tm_wday < 7) {
            snprintf(out, n, "%s", s_weekdays[probe.tm_wday]);
            return;
        }
    }
    snprintf(out, n, index == 0 ? "TODAY" : "--");
}

/* ------------------------------------------------------------- location */

static int resolve_location(const WeatherConfig *c, Location *loc, char *err,
                            size_t errn)
{
    memset(loc, 0, sizeof(*loc));
    if (!strcmp(c->mode, "manual") && c->have_coords) {
        loc->lat = c->lat;
        loc->lon = c->lon;
        loc->have = 1;
        snprintf(loc->place, sizeof(loc->place), "%s",
                 c->place[0] ? c->place : "MANUAL");
        return 0;
    }
    /* Automatic location: ipinfo returns WGS-84 coordinates and the country
     * code this device's public address resolves to. */
    char *json = malloc(8192);
    if (!json) {
        snprintf(err, errn, "out of memory");
        return -1;
    }
    char ierr[96] = "";
    int rc = curl_fetch("https://ipinfo.io/json", json, 8192, ierr,
                        sizeof(ierr), NULL);
    if (rc == 0) {
        char sloc[48] = "", city[40] = "";
        if (json_string(json, "loc", sloc, sizeof(sloc)) == 0 &&
            sscanf(sloc, "%lf,%lf", &loc->lat, &loc->lon) == 2) {
            loc->have = 1;
            json_string(json, "country", loc->country,
                        sizeof(loc->country));
            if (json_string(json, "city", city, sizeof(city)) == 0 &&
                city[0])
                snprintf(loc->place, sizeof(loc->place), "%s", city);
            else
                snprintf(loc->place, sizeof(loc->place), "%.3f, %.3f",
                         loc->lat, loc->lon);
        } else {
            snprintf(err, errn, "location response has no coordinates");
            rc = -1;
        }
    } else {
        snprintf(err, errn, "%s", ierr[0] ? ierr : "location lookup failed");
    }
    free(json);
    if (rc == 0)
        return 0;
    /* Fall back to the manual coordinates saved in the same file. */
    if (c->have_coords) {
        loc->lat = c->lat;
        loc->lon = c->lon;
        loc->have = 1;
        snprintf(loc->place, sizeof(loc->place), "%s",
                 c->place[0] ? c->place : "SAVED LOCATION");
        return 0;
    }
    return -1;
}

/* --------------------------------------------------------------- fetch */

static int fetch_weather(const WeatherConfig *c, const Location *loc,
                         EchoWeatherInfo *w, char *err, size_t errn)
{
    char url[768];
    int n = snprintf(url, sizeof(url),
                     "https://api.open-meteo.com/v1/forecast"
                     "?latitude=%.4f&longitude=%.4f"
                     "&current=temperature_2m,relative_humidity_2m,"
                     "apparent_temperature,precipitation,weather_code,"
                     "wind_speed_10m,wind_direction_10m,pressure_msl,"
                     "uv_index"
                     "&daily=weather_code,temperature_2m_max,"
                     "temperature_2m_min,precipitation_probability_max,"
                     "uv_index_max"
                     "&timezone=auto&forecast_days=4",
                     loc->lat, loc->lon);
    if (n < 0 || n >= (int)sizeof(url)) {
        snprintf(err, errn, "weather URL is too long");
        return -1;
    }
    if (c->imperial) {
        int m = snprintf(url + n, sizeof(url) - (size_t)n,
                         "&temperature_unit=fahrenheit"
                         "&wind_speed_unit=mph&precipitation_unit=inch");
        if (m < 0 || n + m >= (int)sizeof(url)) {
            snprintf(err, errn, "weather URL is too long");
            return -1;
        }
    }

    char *json = malloc(65536);
    if (!json) {
        snprintf(err, errn, "out of memory");
        return -1;
    }
    int rc = curl_fetch(url, json, 65536, err, errn, NULL);
    if (rc != 0) {
        free(json);
        return -1;
    }
    const char *cur = json_object(json, "current");
    const char *daily = json_object(json, "daily");
    if (!cur || !daily) {
        snprintf(err, errn, "unexpected Open-Meteo response");
        free(json);
        return -1;
    }

    double temp = NAN, feels = NAN, hum = NAN, pressure = NAN;
    double wind = NAN, wdir = NAN, precip = NAN, uv = NAN, code = NAN;
    if (json_number(cur, "temperature_2m", &temp) != 0 ||
        !isfinite(temp)) {
        snprintf(err, errn, "response has no current temperature");
        free(json);
        return -1;
    }
    json_number(cur, "apparent_temperature", &feels);
    json_number(cur, "relative_humidity_2m", &hum);
    json_number(cur, "pressure_msl", &pressure);
    json_number(cur, "wind_speed_10m", &wind);
    json_number(cur, "wind_direction_10m", &wdir);
    json_number(cur, "precipitation", &precip);
    json_number(cur, "uv_index", &uv);
    json_number(cur, "weather_code", &code);

    double dmax[ECHO_WEATHER_FORECAST_MAX] = {NAN, NAN, NAN, NAN};
    double dmin[ECHO_WEATHER_FORECAST_MAX] = {NAN, NAN, NAN, NAN};
    double dpop[ECHO_WEATHER_FORECAST_MAX] = {NAN, NAN, NAN, NAN};
    double duv[ECHO_WEATHER_FORECAST_MAX] = {NAN, NAN, NAN, NAN};
    double dcode[ECHO_WEATHER_FORECAST_MAX] = {NAN, NAN, NAN, NAN};
    char ddate[ECHO_WEATHER_FORECAST_MAX][16] = {{0}};
    json_number_array(daily, "temperature_2m_max", dmax,
                      ECHO_WEATHER_FORECAST_MAX);
    json_number_array(daily, "temperature_2m_min", dmin,
                      ECHO_WEATHER_FORECAST_MAX);
    json_number_array(daily, "precipitation_probability_max", dpop,
                      ECHO_WEATHER_FORECAST_MAX);
    json_number_array(daily, "uv_index_max", duv,
                      ECHO_WEATHER_FORECAST_MAX);
    json_number_array(daily, "weather_code", dcode,
                      ECHO_WEATHER_FORECAST_MAX);
    json_string_array(daily, "time", ddate, ECHO_WEATHER_FORECAST_MAX);

    const char *temp_unit = c->imperial ? "\xC2\xB0" "F" : "\xC2\xB0" "C";
    snprintf(w->temperature, sizeof(w->temperature), "%.1f %s", temp,
             temp_unit);
    snprintf(w->temp_hero, sizeof(w->temp_hero), "%.0f\xC2\xB0", temp);
    if (isfinite(feels))
        snprintf(w->feels, sizeof(w->feels), "FEELS LIKE %.0f\xC2\xB0",
                 feels);
    else
        snprintf(w->feels, sizeof(w->feels), "FEELS LIKE --");
    if (isfinite(hum))
        snprintf(w->humidity, sizeof(w->humidity), "%.0f %%", hum);
    else
        snprintf(w->humidity, sizeof(w->humidity), "--");
    if (isfinite(wind)) {
        const char *dir = compass_point(wdir);
        snprintf(w->wind, sizeof(w->wind), "%.1f %s%s%s", wind,
                 c->imperial ? "mph" : "km/h",
                 dir[0] ? " " : "", dir);
    } else {
        snprintf(w->wind, sizeof(w->wind), "--");
    }
    if (isfinite(pressure))
        snprintf(w->pressure, sizeof(w->pressure), "%.0f hPa", pressure);
    else
        snprintf(w->pressure, sizeof(w->pressure), "--");
    if (isfinite(precip))
        snprintf(w->rain, sizeof(w->rain), "%.1f %s", precip,
                 c->imperial ? "in" : "mm");
    else
        snprintf(w->rain, sizeof(w->rain), "--");
    if (isfinite(dpop[0]))
        snprintf(w->pop, sizeof(w->pop), "%.0f %%", dpop[0]);
    else
        snprintf(w->pop, sizeof(w->pop), "--");
    if (isfinite(dmax[0]))
        snprintf(w->high, sizeof(w->high), "%.0f\xC2\xB0", dmax[0]);
    else
        snprintf(w->high, sizeof(w->high), "--");
    if (isfinite(dmin[0]))
        snprintf(w->low, sizeof(w->low), "%.0f\xC2\xB0", dmin[0]);
    else
        snprintf(w->low, sizeof(w->low), "--");

    if (!isfinite(uv) && isfinite(duv[0]))
        uv = duv[0];
    if (isfinite(uv)) {
        snprintf(w->uv, sizeof(w->uv), "%.1f", uv);
        snprintf(w->uv_label, sizeof(w->uv_label), "%s", uv_label(uv));
    } else {
        snprintf(w->uv, sizeof(w->uv), "--");
        w->uv_label[0] = 0;
    }

    int wcode = isfinite(code) ? (int)(code + 0.5) : -1;
    snprintf(w->description, sizeof(w->description), "%s", wmo_text(wcode));
    snprintf(w->skycon, sizeof(w->skycon), "WMO %d", wcode);
    snprintf(w->aqi, sizeof(w->aqi), "--");
    snprintf(w->aqi_label, sizeof(w->aqi_label), "NO DATA");

    w->forecast_count = 0;
    for (int i = 0; i < ECHO_WEATHER_FORECAST_MAX; i++) {
        int have_temp = isfinite(dmax[i]) || isfinite(dmin[i]);
        int have_code = isfinite(dcode[i]);
        if (!have_temp && !have_code)
            continue;
        EchoWeatherDay *d = &w->forecast[w->forecast_count];
        memset(d, 0, sizeof(*d));
        forecast_day_label(d->day, sizeof(d->day), ddate[i], i);
        snprintf(d->desc, sizeof(d->desc), "%s",
                 wmo_text(isfinite(dcode[i]) ? (int)(dcode[i] + 0.5) : -1));
        snprintf(d->skycon, sizeof(d->skycon), "WMO %d",
                 isfinite(dcode[i]) ? (int)(dcode[i] + 0.5) : -1);
        if (isfinite(dmax[i]))
            snprintf(d->tmax, sizeof(d->tmax), "%.0f\xC2\xB0", dmax[i]);
        else
            snprintf(d->tmax, sizeof(d->tmax), "--");
        if (isfinite(dmin[i]))
            snprintf(d->tmin, sizeof(d->tmin), "%.0f\xC2\xB0", dmin[i]);
        else
            snprintf(d->tmin, sizeof(d->tmin), "--");
        w->forecast_count++;
    }
    free(json);
    return 0;
}

/* ------------------------------------------------------------- publish */

static void publish_state(void)
{
    EchoWeatherInfo w;
    pthread_mutex_lock(&s_lock);
    w = s_info;
    pthread_mutex_unlock(&s_lock);
    char tmp[160];
    snprintf(tmp, sizeof(tmp), "%s.tmp.%ld", ECHO_WEATHER_STATE_PATH,
             (long)getpid());
    FILE *f = fopen(tmp, "w");
    if (!f)
        return;
    fprintf(f,
            "state=%s\nplace=%s\nmode=%s\nprovider=%s\ntemp=%s\ndesc=%s\n"
            "feels=%s\nhumidity=%s\nwind=%s\npressure=%s\nrain=%s\n"
            "pop=%s\nhigh=%s\nlow=%s\nuv=%s\nupdated=%s\n"
            "last_success=%s\ncoordsys=%s\ntoken=not-required\n"
            "error=%s\ntime=%lld\n",
            w.state, w.place, w.mode, w.provider, w.temperature,
            w.description, w.feels, w.humidity, w.wind, w.pressure,
            w.rain, w.pop, w.high, w.low, w.uv, w.updated,
            w.last_success, w.coord_sys, w.error,
            (long long)time(NULL));
    fclose(f);
    if (rename(tmp, ECHO_WEATHER_STATE_PATH) != 0)
        unlink(tmp);
}

static void set_failure(const char *err, int had_data)
{
    pthread_mutex_lock(&s_lock);
    snprintf(s_info.state, sizeof(s_info.state),
             had_data ? "STALE" : "ERROR");
    snprintf(s_info.error, sizeof(s_info.error), "%s", err);
    pthread_mutex_unlock(&s_lock);
}

static void mark_stale_if_needed(uint64_t period_ns)
{
    pthread_mutex_lock(&s_lock);
    if (s_info.valid && s_info.last_success_epoch > 0) {
        time_t now = time(NULL);
        long long age = (long long)now - s_info.last_success_epoch;
        long long limit = (long long)(period_ns / 1000000000ULL) * 2;
        if (limit < WEATHER_STALE_MIN_S)
            limit = WEATHER_STALE_MIN_S;
        if (age > limit && strcmp(s_info.state, "STALE") != 0) {
            snprintf(s_info.state, sizeof(s_info.state), "STALE");
            snprintf(s_info.error, sizeof(s_info.error),
                     "last successful update %lld min ago",
                     (long long)(age / 60));
        }
    }
    pthread_mutex_unlock(&s_lock);
}

static uint64_t weather_period_ns(void)
{
    EchoLocalSettings local;
    echo_local_settings_load(&local);
    uint64_t p = (uint64_t)local.refresh_seconds * 1000000000ULL;
    if (p < WEATHER_PERIOD_NS)
        p = WEATHER_PERIOD_NS;
    if (p > WEATHER_PERIOD_MAX_NS)
        p = WEATHER_PERIOD_MAX_NS;
    return p;
}

/* One refresh cycle: resolve the location, fetch Open-Meteo once, publish.
 * On failure the previous reading stays in place and becomes STALE. */
static void refresh(void)
{
    WeatherConfig cfg;
    load_config(&cfg);
    EchoWeatherInfo next;
    pthread_mutex_lock(&s_lock);
    next = s_info;
    pthread_mutex_unlock(&s_lock);
    memset(next.error, 0, sizeof(next.error));
    snprintf(next.mode, sizeof(next.mode), "%s", cfg.mode);
    snprintf(next.provider, sizeof(next.provider), "Open-Meteo");
    next.has_token = 0;

    char err[128] = "";
    Location loc;
    int rc = -1;
    for (int attempt = 0; attempt < 2; attempt++) {
        if (attempt)
            sleep_ms(1000);
        err[0] = 0;
        rc = resolve_location(&cfg, &loc, err, sizeof(err));
        if (rc == 0)
            break;
    }
    if (rc != 0) {
        set_failure(err, next.valid);
        pthread_mutex_lock(&s_lock);
        snprintf(s_info.mode, sizeof(s_info.mode), "%s", cfg.mode);
        pthread_mutex_unlock(&s_lock);
        fprintf(stderr, "weather: location failed: %s\n", err);
        publish_state();
        return;
    }
    if (!loc.place[0])
        snprintf(loc.place, sizeof(loc.place), "%.3f, %.3f", loc.lat,
                 loc.lon);
    snprintf(next.place, sizeof(next.place), "%s", loc.place);
    snprintf(next.coord_sys, sizeof(next.coord_sys), "wgs84");

    for (int attempt = 0; attempt < 2; attempt++) {
        if (attempt)
            sleep_ms(1000);
        err[0] = 0;
        rc = fetch_weather(&cfg, &loc, &next, err, sizeof(err));
        if (rc == 0)
            break;
    }
    if (rc != 0) {
        set_failure(err, next.valid);
        pthread_mutex_lock(&s_lock);
        snprintf(s_info.mode, sizeof(s_info.mode), "%s", cfg.mode);
        snprintf(s_info.place, sizeof(s_info.place), "%s", loc.place);
        pthread_mutex_unlock(&s_lock);
        fprintf(stderr, "weather: request failed: %s\n", err);
        publish_state();
        return;
    }

    time_t now = time(NULL);
    struct tm tm;
    if (localtime_r(&now, &tm)) {
        strftime(next.updated, sizeof(next.updated), "%H:%M", &tm);
        strftime(next.last_success, sizeof(next.last_success),
                 "%Y-%m-%d %H:%M", &tm);
    }
    next.last_success_epoch = (long long)now;
    next.valid = 1;
    snprintf(next.state, sizeof(next.state), "LIVE");

    pthread_mutex_lock(&s_lock);
    s_info = next;
    pthread_mutex_unlock(&s_lock);
    fprintf(stderr, "weather: %s %s, %s (Open-Meteo, %s)\n", next.place,
            next.temperature, next.description, next.coord_sys);
    publish_state();
}

/* --------------------------------------------------------------- thread */

static void *weather_thread(void *arg)
{
    (void)arg;
    /* Let the daemon finish its startup before the first HTTPS request. */
    sleep_ms(800);
    uint64_t next_rt = 0;
    while (s_running) {
        uint64_t now = monotonic_ns();
        int requested = access(ECHO_WEATHER_REFRESH_PATH, F_OK) == 0;
        if (requested)
            unlink(ECHO_WEATHER_REFRESH_PATH);
        if (requested || now >= next_rt) {
            refresh();
            next_rt = monotonic_ns() + weather_period_ns();
        }
        mark_stale_if_needed(weather_period_ns());
        sleep_ms(1000);
    }
    return NULL;
}

int echo_weather_provider_start(void)
{
    if (s_started)
        return 0;
    memset(&s_info, 0, sizeof(s_info));
    snprintf(s_info.mode, sizeof(s_info.mode), "auto");
    snprintf(s_info.provider, sizeof(s_info.provider), "Open-Meteo");
    snprintf(s_info.state, sizeof(s_info.state), "ERROR");
    snprintf(s_info.error, sizeof(s_info.error), "waiting for first update");
    snprintf(s_info.temperature, sizeof(s_info.temperature), "--");
    snprintf(s_info.temp_hero, sizeof(s_info.temp_hero), "--");
    snprintf(s_info.feels, sizeof(s_info.feels), "FEELS LIKE --");
    snprintf(s_info.humidity, sizeof(s_info.humidity), "--");
    snprintf(s_info.wind, sizeof(s_info.wind), "--");
    snprintf(s_info.pressure, sizeof(s_info.pressure), "--");
    snprintf(s_info.rain, sizeof(s_info.rain), "--");
    snprintf(s_info.pop, sizeof(s_info.pop), "--");
    snprintf(s_info.high, sizeof(s_info.high), "--");
    snprintf(s_info.low, sizeof(s_info.low), "--");
    snprintf(s_info.uv, sizeof(s_info.uv), "--");
    snprintf(s_info.aqi, sizeof(s_info.aqi), "--");
    snprintf(s_info.aqi_label, sizeof(s_info.aqi_label), "NO DATA");
    s_running = 1;
    if (pthread_create(&s_thread, NULL, weather_thread, NULL) != 0) {
        s_running = 0;
        fprintf(stderr, "weather provider: cannot create thread: %s\n",
                strerror(errno));
        return -1;
    }
    pthread_setname_np(s_thread, "echo-weather");
    s_started = 1;
    return 0;
}

void echo_weather_provider_stop(void)
{
    if (!s_started)
        return;
    s_running = 0;
    pthread_join(s_thread, NULL);
    s_started = 0;
}

int echo_weather_provider_snapshot(EchoWeatherInfo *out)
{
    if (!out)
        return -1;
    pthread_mutex_lock(&s_lock);
    *out = s_info;
    pthread_mutex_unlock(&s_lock);
    return 0;
}

int echo_weather_provider_test(char *out, size_t n)
{
    if (!out || n == 0)
        return -1;
    WeatherConfig cfg;
    load_config(&cfg);
    Location loc;
    char err[128] = "";
    if (resolve_location(&cfg, &loc, err, sizeof(err)) != 0) {
        snprintf(out, n, "Location failed: %.80s", err);
        return -1;
    }
    EchoWeatherInfo w;
    memset(&w, 0, sizeof(w));
    if (fetch_weather(&cfg, &loc, &w, err, sizeof(err)) != 0) {
        snprintf(out, n, "API failed: %.80s", err);
        return -1;
    }
    snprintf(out, n, "OK: %s, %s, humidity %s at %s", w.temperature,
             w.description, w.humidity,
             loc.place[0] ? loc.place : "current location");
    return 0;
}
