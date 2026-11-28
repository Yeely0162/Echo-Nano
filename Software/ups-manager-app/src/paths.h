#ifndef ECHO_PATHS_H
#define ECHO_PATHS_H

/* Runtime paths shared by the daemon, the data provider and the LVGL UI. */
#define ECHO_STATE_DIR "/var/lib/echo-nano"
#define ECHO_CFG_PATH ECHO_STATE_DIR "/config.conf"
#define ECHO_SYS_CFG_PATH "/etc/echo-nano/display.conf"
#define ECHO_TPL_DIR ECHO_STATE_DIR "/templates"
#define ECHO_SCREEN_DIR ECHO_STATE_DIR "/screens"
#define ECHO_SCREEN_ACTIVE_PATH ECHO_SCREEN_DIR "/active.screen"
#define ECHO_SCREEN_STATUS_PATH ECHO_STATE_DIR "/screen-apply.status"
#define ECHO_MODULE_DIR ECHO_STATE_DIR "/modules"
#define ECHO_IMU_CAL_PATH ECHO_STATE_DIR "/imu_calibration.conf"
#define ECHO_IMU_LOCK_PATH ECHO_STATE_DIR "/imu.lock"
#define ECHO_IMU_STATE_PATH ECHO_STATE_DIR "/imu.state"
#define ECHO_RENDERER_STATE_PATH ECHO_STATE_DIR "/renderer.state"
#define ECHO_TE_STATE_PATH ECHO_STATE_DIR "/te.state"
#define ECHO_WEATHER_CFG_PATH ECHO_STATE_DIR "/weather.conf"
#define ECHO_WEATHER_STATE_PATH ECHO_STATE_DIR "/weather.state"
#define ECHO_WEATHER_REFRESH_PATH ECHO_STATE_DIR "/weather.refresh"
/* Rotation is a device action, not a preview flag: the daemon records here
 * the angle it has actually drawn and whether a completed frame confirmed
 * it.  A request marker lets a caller ask for the same angle again, which a
 * plain config write cannot express. */
#define ECHO_ROTATION_STATE_PATH ECHO_STATE_DIR "/rotation.state"
#define ECHO_ROTATION_REQ_PATH ECHO_STATE_DIR "/rotation.request"
/* Calendar and todo are local files owned by the user.  There is no calendar
 * service and the daemon never writes them. */
#define ECHO_CALENDAR_PATH ECHO_STATE_DIR "/calendar.conf"
#define ECHO_CALENDAR_VIEW_PATH ECHO_STATE_DIR "/calendar.view"
#define ECHO_TODO_PATH ECHO_STATE_DIR "/todo.conf"
/* Local presentation preferences (refresh period, default page, time/date
 * format, units).  Weather location stays in weather.conf. */
#define ECHO_SETTINGS_PATH ECHO_STATE_DIR "/settings.conf"

#endif
