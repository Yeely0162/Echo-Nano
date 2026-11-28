#ifndef ECHO_PROVIDERS_WEATHER_PROVIDER_H
#define ECHO_PROVIDERS_WEATHER_PROVIDER_H

#include <stddef.h>
#include <stdint.h>

/* Weather provider for the Weather page.
 *
 * Data comes from Open-Meteo (https://open-meteo.com/), which needs no API
 * key and no registration.  One HTTPS request returns the current reading and
 * a four-day daily forecast:
 *
 *   GET https://api.open-meteo.com/v1/forecast?latitude=..&longitude=..
 *       &current=temperature_2m,relative_humidity_2m,apparent_temperature,
 *                precipitation,weather_code,wind_speed_10m,
 *                wind_direction_10m,pressure_msl,uv_index
 *       &daily=weather_code,temperature_2m_max,temperature_2m_min,
 *              precipitation_probability_max,uv_index_max
 *       &timezone=auto&forecast_days=4
 *
 * The location is either configured manually in weather.conf or resolved
 * from the network with ipinfo.io; a failed lookup falls back to the saved
 * manual coordinates.  Open-Meteo expects WGS-84, so no GCJ-02 shift is
 * applied.  A failed request is reported as ERROR/STALE with the reason; the
 * provider never substitutes invented values and keeps the last good reading
 * while showing it as STALE. */
#define ECHO_WEATHER_FORECAST_MAX 4

typedef struct {
    char day[8];                /* TODAY or a weekday abbreviation */
    char desc[24];              /* condition text */
    char tmax[12];
    char tmin[12];
    char skycon[24];            /* raw Caiyun skycon code, for icons */
} EchoWeatherDay;

typedef struct {
    int      valid;             /* at least one successful reading */
    char     mode[8];           /* "auto" or "manual" */
    char     place[40];
    char     provider[16];      /* "Open-Meteo" */
    char     temperature[16];   /* e.g. "21.4 °C" */
    char     temp_hero[8];      /* e.g. "21°" */
    char     description[32];
    char     skycon[32];        /* condition code (WMO code) */
    char     humidity[12];
    char     wind[24];          /* e.g. "13.7 km/h NW" */
    char     pressure[16];      /* e.g. "1013 hPa" */
    char     feels[20];         /* e.g. "FEELS LIKE 20°" */
    char     rain[12];          /* precipitation intensity, mm/h (or in/h) */
    char     pop[12];           /* today's max precipitation probability */
    char     high[12];          /* today's maximum temperature */
    char     low[12];           /* today's minimum temperature */
    char     uv[8];             /* UV index, today */
    char     uv_label[12];      /* LOW / MODERATE / HIGH / VERY HIGH */
    char     aqi[8];            /* never invented; "--" when unavailable */
    char     aqi_label[12];     /* "NO DATA" when unavailable */
    int      forecast_count;
    EchoWeatherDay forecast[ECHO_WEATHER_FORECAST_MAX];
    char     updated[24];       /* local HH:MM of the last successful read */
    char     last_success[24];  /* local YYYY-MM-DD HH:MM */
    long long last_success_epoch;
    char     coord_sys[8];      /* "wgs84" or "gcj02" sent to the API */
    char     state[16];         /* LIVE / STALE / ERROR / UNCONFIGURED */
    char     error[96];
    int      has_token;         /* a token is configured (never the value) */
} EchoWeatherInfo;

int  echo_weather_provider_start(void);
void echo_weather_provider_stop(void);
int  echo_weather_provider_snapshot(EchoWeatherInfo *out);

/* Performs one real realtime request with the stored configuration.  Used by
 * `echodashctl weather test`; returns 0 on success and writes a short,
 * token-free result line to out. */
int echo_weather_provider_test(char *out, size_t n);

#endif
