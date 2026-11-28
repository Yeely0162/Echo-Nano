#include "ui/screen/screen_registry.h"

#include <stdio.h>
#include <string.h>

/* The single description of each declarative type.  `fields` mirrors what
 * the shared renderer actually reads (screen_render.c): only types that draw
 * a caption or use a data binding or a colour role expose that Inspector
 * field.  Sizes are in panel pixels and are the ones Studio inserts with. */
static const ScreenWidgetSpec s_specs[] = {
    { SCREEN_CLOCK, "Clock", SCREEN_CAT_BASE, "alarm-symbolic",
      "Time, date and weekday from the device clock", 126, 40, "-", "clock",
      0 },
    { SCREEN_SYSTEM, "System", SCREEN_CAT_DATA, "computer-symbolic",
      "CPU and RAM meters with independent thresholds", 126, 92, "SYSTEM", "-",
      SCREEN_FIELD_CAPTION },
    { SCREEN_BATTERY, "Battery", SCREEN_CAT_DATA, "battery-symbolic",
      "Battery capacity, voltage, state and time left", 126, 82, "POWER", "-",
      SCREEN_FIELD_CAPTION },
    { SCREEN_ATTITUDE, "Attitude", SCREEN_CAT_SENSOR, "find-location-symbolic",
      "Roll, pitch and relative yaw from the IMU", 126, 96, "ATTITUDE", "-",
      SCREEN_FIELD_CAPTION },
    { SCREEN_MODULE, "Module", SCREEN_CAT_DATA, "application-x-addon-symbolic",
      "Data from the selected module file", 126, 72, "OTHER", "module", 0 },
    { SCREEN_METRIC, "Metric", SCREEN_CAT_DATA, "utilities-system-monitor-symbolic",
      "Single bound value; choose a binding below", 126, 48, "CPU", "cpu",
      SCREEN_FIELD_CAPTION | SCREEN_FIELD_BINDING | SCREEN_FIELD_DATA },
    { SCREEN_SEGBAR, "Segbar", SCREEN_CAT_DATA, "view-list-symbolic",
      "Bound value shown as segmented meter ticks", 126, 40, "CPU", "cpu",
      SCREEN_FIELD_CAPTION | SCREEN_FIELD_BINDING | SCREEN_FIELD_DATA },
    { SCREEN_TEXT, "Text", SCREEN_CAT_BASE, "text-x-generic-symbolic",
      "Static text or a bound value", 126, 40, "Text", "-",
      SCREEN_FIELD_CAPTION | SCREEN_FIELD_BINDING | SCREEN_FIELD_COLOR |
          SCREEN_FIELD_DATA },
    { SCREEN_STATUS, "Status", SCREEN_CAT_DATA, "dialog-information-symbolic",
      "Small LIVE / OFF state indicator", 126, 40, "-", "imu",
      SCREEN_FIELD_CAPTION | SCREEN_FIELD_BINDING | SCREEN_FIELD_DATA },
    { SCREEN_SECTION, "Section", SCREEN_CAT_BASE, "view-grid-symbolic",
      "Group title with no live data", 126, 40, "Section", "-",
      SCREEN_FIELD_CAPTION },
    { SCREEN_DIVIDER, "Divider", SCREEN_CAT_ADVANCED,
      "view-more-horizontal-symbolic",
      "One pixel horizontal rule", 126, 8, "-", "-", 0 },
    { SCREEN_SPACER, "Spacer", SCREEN_CAT_ADVANCED,
      "format-justify-fill-symbolic",
      "Invisible vertical gap", 126, 8, "-", "-", 0 },
    { SCREEN_FRAME, "Frame", SCREEN_CAT_ADVANCED, "view-fullscreen-symbolic",
      "Outlined container for grouping widgets", 126, 20, "-", "-", 0 },
    { SCREEN_WEATHER, "Weather", SCREEN_CAT_DATA, "weather-few-clouds-symbolic",
      "Hero block: weather icon, large temperature, condition and place",
      130, 168, "WEATHER", "weather_temp",
      SCREEN_FIELD_CAPTION | SCREEN_FIELD_BINDING | SCREEN_FIELD_DATA },
    { SCREEN_DIGITAL_CLOCK, "Digital Clock", SCREEN_CAT_BASE,
      "alarm-symbolic", "Large bound time; seconds are optional",
      142, 76, "-", "clock_s",
      SCREEN_FIELD_CAPTION | SCREEN_FIELD_BINDING | SCREEN_FIELD_COLOR |
          SCREEN_FIELD_DATA },
    { SCREEN_ANALOG_CLOCK, "Analog Clock", SCREEN_CAT_BASE,
      "preferences-system-time-symbolic",
      "Round clock face with hour, minute and second hands",
      108, 108, "-", "-", SCREEN_FIELD_COLOR },
    { SCREEN_CENTERED_TEXT, "Centered Text", SCREEN_CAT_BASE,
      "format-text-direction-single-symbolic",
      "Centered caption or bound value, for titles and dates",
      140, 18, "-", "weekday_long",
      SCREEN_FIELD_CAPTION | SCREEN_FIELD_BINDING | SCREEN_FIELD_COLOR |
          SCREEN_FIELD_DATA },
    { SCREEN_WEATHER_CARD, "Weather Card", SCREEN_CAT_DATA,
      "weather-overcast-symbolic",
      "Small card: label, value and an optional level bar",
      65, 54, "HUMIDITY", "weather_humidity",
      SCREEN_FIELD_CAPTION | SCREEN_FIELD_BINDING | SCREEN_FIELD_COLOR |
          SCREEN_FIELD_DATA },
    { SCREEN_FORECAST, "Forecast", SCREEN_CAT_DATA,
      "weather-few-clouds-symbolic",
      "Three-day forecast columns with icons and high/low",
      134, 76, "-", "weather_forecast", SCREEN_FIELD_DATA },
    { SCREEN_MONTH_GRID, "Calendar Grid", SCREEN_CAT_DATA,
      "x-office-calendar-symbolic",
      "Month grid with weekday header, today and event dots",
      140, 104, "-", "calendar_month",
      SCREEN_FIELD_BINDING | SCREEN_FIELD_DATA },
    { SCREEN_EVENT_LIST, "Event List", SCREEN_CAT_DATA,
      "view-list-symbolic",
      "Today's local events with time, title and empty state",
      134, 230, "-", "calendar_today",
      SCREEN_FIELD_BINDING | SCREEN_FIELD_DATA },
    { SCREEN_TODO_PROGRESS, "Todo Progress", SCREEN_CAT_DATA,
      "view-sort-descending-symbolic",
      "Completed count, percentage and a thin progress bar",
      134, 44, "-", "todo_progress",
      SCREEN_FIELD_BINDING | SCREEN_FIELD_COLOR | SCREEN_FIELD_DATA },
    { SCREEN_TODO_LIST, "Todo List", SCREEN_CAT_DATA,
      "checkbox-checked-symbolic",
      "Checkbox list with priority markers, due times and overflow",
      134, 300, "-", "todo_list",
      SCREEN_FIELD_BINDING | SCREEN_FIELD_DATA },
    { SCREEN_HORIZON, "Attitude Indicator", SCREEN_CAT_SENSOR,
      "find-location-symbolic",
      "Artificial horizon: sky, ground, roll, pitch and reticle",
      120, 120, "-", "attitude",
      SCREEN_FIELD_BINDING | SCREEN_FIELD_COLOR | SCREEN_FIELD_DATA },
    { SCREEN_EULER, "Euler Angles", SCREEN_CAT_SENSOR,
      "emblem-important-symbolic",
      "Roll, pitch and relative yaw in degrees (no magnetometer)",
      134, 56, "ATTITUDE", "euler",
      SCREEN_FIELD_CAPTION | SCREEN_FIELD_BINDING | SCREEN_FIELD_DATA },
    { SCREEN_SENSOR_AXES, "Sensor Axes", SCREEN_CAT_SENSOR,
      "utilities-system-monitor-symbolic",
      "Three aligned axes for gyroscope or accelerometer",
      134, 62, "GYROSCOPE", "gyro",
      SCREEN_FIELD_CAPTION | SCREEN_FIELD_BINDING | SCREEN_FIELD_DATA },
    { SCREEN_IMU_STATUS, "IMU Status", SCREEN_CAT_SENSOR,
      "dialog-information-symbolic",
      "Sample rate, temperature, calibration and frame age",
      134, 40, "-", "imu_status",
      SCREEN_FIELD_BINDING | SCREEN_FIELD_DATA },
    /* Phase 4 calendar components: each one is a normal widget, selectable
     * and draggable like every other type. */
    { SCREEN_CAL_HEADER, "Calendar Header", SCREEN_CAT_DATA,
      "x-office-calendar-symbolic",
      "Large month name with the year on a second line",
      118, 26, "-", "calendar_month",
      SCREEN_FIELD_BINDING | SCREEN_FIELD_DATA },
    { SCREEN_CAL_NAV, "Month Navigation", SCREEN_CAT_DATA,
      "go-next-symbolic",
      "Previous/next month chevrons (driven in Studio preview)",
      34, 16, "-", "-", SCREEN_FIELD_COLOR },
    { SCREEN_CAL_WEEKDAYS, "Weekday Header", SCREEN_CAT_DATA,
      "format-text-direction-single-symbolic",
      "Seven weekday initials aligned with the calendar grid",
      140, 12, "-", "-", 0 },
    { SCREEN_CAL_GRID, "Calendar Grid", SCREEN_CAT_DATA,
      "x-office-calendar-symbolic",
      "Six-week month grid with today, selected date and event dots",
      140, 108, "-", "calendar_month",
      SCREEN_FIELD_BINDING | SCREEN_FIELD_DATA },
    { SCREEN_CAL_DATE_CELL, "Date Cell", SCREEN_CAT_DATA,
      "view-grid-symbolic",
      "One day cell; binding selects the snapshot day to show",
      26, 26, "-", "calendar_selected",
      SCREEN_FIELD_BINDING | SCREEN_FIELD_DATA },
    { SCREEN_CAL_SELECTED, "Selected Date", SCREEN_CAT_DATA,
      "emblem-ok-symbolic",
      "Selected date line such as TUE, NOV 17",
      134, 16, "-", "calendar_selected_label",
      SCREEN_FIELD_BINDING | SCREEN_FIELD_DATA },
    { SCREEN_CAL_AGENDA, "Agenda Timeline", SCREEN_CAT_DATA,
      "view-list-symbolic",
      "Timeline of the selected date with time, dot and title",
      134, 220, "-", "calendar_agenda",
      SCREEN_FIELD_BINDING | SCREEN_FIELD_DATA },
    { SCREEN_CAL_EVENT, "Event Item", SCREEN_CAT_DATA,
      "view-list-symbolic",
      "A single agenda row; bind calendar_event1..4",
      134, 26, "-", "calendar_event1",
      SCREEN_FIELD_BINDING | SCREEN_FIELD_DATA },
    { SCREEN_CAL_EMPTY, "Calendar Empty State", SCREEN_CAT_DATA,
      "dialog-information-symbolic",
      "NO EVENTS TODAY with a small calendar glyph",
      134, 64, "-", "calendar_empty",
      SCREEN_FIELD_BINDING | SCREEN_FIELD_DATA },
    { SCREEN_WEATHER_ICON, "Weather Icon", SCREEN_CAT_DATA,
      "weather-few-clouds-symbolic",
      "Large condition icon driven by the Caiyun skycon code",
      64, 64, "-", "weather_skycon",
      SCREEN_FIELD_BINDING | SCREEN_FIELD_DATA },
    { SCREEN_TEMP_HERO, "Temperature Hero", SCREEN_CAT_DATA,
      "weather-clear-symbolic",
      "Large current temperature with condition beneath",
      134, 64, "-", "weather_temp_hero",
      SCREEN_FIELD_BINDING | SCREEN_FIELD_DATA },
    { SCREEN_FEELS, "Feels Like", SCREEN_CAT_DATA,
      "weather-few-clouds-symbolic",
      "Apparent temperature line",
      134, 12, "-", "weather_feels",
      SCREEN_FIELD_BINDING | SCREEN_FIELD_DATA },
    { SCREEN_WEATHER_STATUS, "Weather Status", SCREEN_CAT_DATA,
      "dialog-information-symbolic",
      "Location, last update and LIVE/STALE/ERROR state",
      134, 16, "-", "weather_status",
      SCREEN_FIELD_BINDING | SCREEN_FIELD_DATA },
};

static const char *s_category_names[] = { "Base", "Data", "Sensor",
                                            "Advanced" };

int screen_widget_spec_count(void)
{
    return (int)(sizeof(s_specs) / sizeof(s_specs[0]));
}

const ScreenWidgetSpec *screen_widget_spec_at(int index)
{
    if (index < 0 || index >= screen_widget_spec_count()) return NULL;
    return &s_specs[index];
}

const ScreenWidgetSpec *screen_widget_spec(int type)
{
    for (size_t i = 0; i < sizeof(s_specs) / sizeof(s_specs[0]); i++) {
        if (s_specs[i].type == type) return &s_specs[i];
    }
    return NULL;
}

const ScreenWidgetSpec *screen_widget_spec_by_name(const char *name)
{
    int type;

    if (!name) return NULL;
    type = screen_type_from_name(name);
    if (type < 0) return NULL;
    return screen_widget_spec(type);
}

const char *screen_widget_category_name(enum ScreenWidgetCategory cat)
{
    if (cat < SCREEN_CAT_BASE || cat > SCREEN_CAT_ADVANCED) return "Other";
    return s_category_names[cat];
}

static void copy_str(char *dst, size_t dst_len, const char *src)
{
    if (!src) src = "-";
    snprintf(dst, dst_len, "%s", src);
}

int screen_widget_defaults(ScreenWidget *w, int type, const char *id,
                           int x, int y, int wpx, int hpx, int z)
{
    const ScreenWidgetSpec *spec = screen_widget_spec(type);

    if (!w || !spec) return -1;
    memset(w, 0, sizeof(*w));
    w->precision = -1;
    w->warn_at = SCREEN_NO_THRESHOLD;
    w->error_at = SCREEN_NO_THRESHOLD;
    copy_str(w->id, sizeof(w->id), id);
    w->type = type;
    w->x = x;
    w->y = y;
    w->w = wpx > 0 ? wpx : spec->def_w;
    w->h = hpx > 0 ? hpx : spec->def_h;
    w->visible = 1;
    w->z = z;
    copy_str(w->caption, sizeof(w->caption), spec->def_caption);
    copy_str(w->binding, sizeof(w->binding), spec->def_binding);
    w->color = SCREEN_COLOR_AUTO;
    return 0;
}
