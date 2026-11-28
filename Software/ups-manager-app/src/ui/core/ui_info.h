#ifndef ECHO_UI_INFO_H
#define ECHO_UI_INFO_H

#include <stdint.h>

#define ECHO_UI_MAX_MODULES 8

typedef struct {
    char id[24];
    char name[32];
    char version[16];
    char icon[16];
    char description[56];
    char ui_page[24];
    int state;              /* EchoModuleState */
} EchoUiModuleInfo;

/* Read-only information the daemon publishes to pages that describe the
 * system (Settings, Apps, System).  Pages never read config or /proc. */
typedef struct {
    int dark_mode;
    int rotation;
    char page[32];
    /* Local settings owned by this device (settings.conf).  They describe
     * presentation only; the weather endpoint stays in the provider. */
    int refresh_seconds;
    char default_page[32];
    char time_format[8];
    char date_format[8];
    char units[12];
    char renderer[24];
    char version[24];
    char build[16];
    char module_name[40];
    uint64_t uptime_s;
    int imu_cal_gyro;
    int imu_cal_accel;
    int imu_rate_hz;
    int module_count;
    EchoUiModuleInfo modules[ECHO_UI_MAX_MODULES];

    /* Network and weather summaries for Settings.  The full readings live in
     * DashboardSnapshot; these few fields are what the Settings rows show. */
    char net_state[24];
    char net_ifname[16];
    char net_ssid[40];
    char net_ip[40];
    char weather_place[40];
    char weather_state[16];
    char weather_temp[16];
    char weather_updated[24];
    char weather_mode[8];
} EchoUiInfo;

#endif
