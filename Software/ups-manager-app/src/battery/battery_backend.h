#ifndef ECHO_BATTERY_BACKEND_H
#define ECHO_BATTERY_BACKEND_H

#include <stddef.h>

#include "battery/battery_config.h"
#include "battery/battery_i2c.h"

typedef struct {
    int  present;
    int  soc;             /* RelativeStateOfCharge, % */
    int  voltage_mv;
    int  current_ma;      /* signed; positive = charging */
    int  avg_current_ma;
    int  power_mw;        /* signed */
    int  temp_dc;         /* 0.1 °C */
    int  remaining_mah;
    int  full_mah;
    int  design_mah;
    int  design_mv;
    int  cycle_count;
    int  soh;             /* %, -1 unknown */
    int  soc_ocv;         /* SOC from a relaxed cell voltage, -1 unknown */
    int  soc_use_ocv;     /* 1 when the gauge and the voltage disagree */
    int  tte_min;         /* -1 unknown */
    int  ttf_min;
    int  raw_current;
    int  raw_voltage_mv;
    int  batt_id;         /* 0..7 strap code */
    int  security;        /* 3 sealed, 2 unsealed, 1 full access */
    int  fc_flag;         /* BatteryStatus[FC] */
    int  dsg_flag;        /* BatteryStatus[DSG] */
    char status[24];
    char health[20];
} GaugeTelemetry;

typedef struct {
    int  present;
    int  online;          /* VBUS good */
    int  vbus_mv;
    int  vbat_mv;
    int  vsys_mv;
    int  ichg_ma;         /* REG12 measured charge current */
    int  input_limit_ma;  /* configured IINLIM */
    int  charge_current_ma;
    int  charge_voltage_mv;
    int  termination_ma;
    int  precharge_ma;
    int  charge_enabled;
    int  chg_status;      /* 0 none, 1 precharge, 2 fast, 3 done */
    int  pg;
    int  batfet_dis;
    int  batfet_dly;
    int  sys_min_mv;      /* REG03 SYS_MIN, mV */
    int  temp_dc;
    int  reg00, reg03, reg04, reg05, reg06, reg07, reg09, reg0b, reg0c,
         reg0d, reg0e, reg0f, reg11, reg12;
} ChargerTelemetry;

typedef struct {
    char last_action[32];
    char last_result[64];
    char last_time[40];
    char last_detail[160];
    /* Ship-mode outcome, kept apart from the general last action because the
     * boot-time apply overwrites last_* on every start.  Without this the
     * "did ship mode run at the last poweroff" record would be lost. */
    char ship_action[32];
    char ship_result[64];
    char ship_time[40];
    char ship_detail[160];
} BatteryState;

typedef struct {
    int  active;
    char started[40];
    char updated[40];
    int  start_fcc;
    int  start_soc;
    int  start_cycles;
    int  min_soc;
    int  max_soc;
    int  seen_full;
    int  seen_empty;
    int  samples;      /* rows written to the session log */
    char phase[24];
    char result[160];
} BatteryLearnState;

/* Telemetry.  Reads sysfs first (the kernel's cached power_supply values) and
 * the raw I2C registers for the fields sysfs does not expose. */
int battery_read_status(BatteryI2c *io, GaugeTelemetry *g,
                        ChargerTelemetry *c, char *err, size_t err_len);

/* Configuration application. */
int battery_charger_apply(BatteryI2c *io, const BatteryConfig *cfg,
                          char *err, size_t err_len);
int battery_gauge_apply(BatteryI2c *io, const BatteryConfig *cfg,
                        int apply_profile, char *err, size_t err_len);

/* Calibration. */
int battery_cal_offsets(BatteryI2c *io, int *cc_offset, int *board_offset,
                        char *err, size_t err_len);
int battery_cal_current(BatteryI2c *io, int known_ma, double *gain_out,
                        char *err, size_t err_len);
int battery_cal_voltage(BatteryI2c *io, int known_mv, int *offset_out,
                        char *err, size_t err_len);
int battery_cal_snapshot(BatteryI2c *io, int *cc_offset, int *board_offset,
                         double *gain, double *delta, int *v_offset,
                         char *err, size_t err_len);

/* BATFET ship mode.  This cuts battery power; callers must confirm first. */
int battery_ship_mode(BatteryI2c *io, char *err, size_t err_len);

/* Persisted last action/result for the shutdown hook and the Studio page. */
void battery_state_defaults(BatteryState *st);
int  battery_state_load(BatteryState *st, char *err, size_t err_len);
int  battery_state_save(const BatteryState *st, char *err, size_t err_len);
int  battery_state_record(const char *action, const char *result,
                          const char *detail, char *err, size_t err_len);
/* Same as battery_state_record but also updates the ship-mode fields. */
int  battery_state_record_ship(const char *action, const char *result,
                               const char *detail, char *err, size_t err_len);

/* Capacity-learning session markers.  The gauge performs the actual learning;
 * these records document the real cycle and the FCC change it produced. */
void battery_learn_defaults(BatteryLearnState *ls);
int  battery_learn_load(BatteryLearnState *ls, char *err, size_t err_len);
int  battery_learn_save(const BatteryLearnState *ls, char *err, size_t err_len);
int  battery_learn_start(BatteryLearnState *ls, char *err, size_t err_len);
int  battery_learn_update(BatteryLearnState *ls, int soc, int fcc,
                          int cycles, char *err, size_t err_len);
int  battery_learn_finish(BatteryLearnState *ls, char *err, size_t err_len);
/* Abandon a session without claiming a result. */
int  battery_learn_abort(BatteryLearnState *ls, char *err, size_t err_len);
/* Record one sample to /var/lib/echo-nano/battery-learning.csv while a
 * session is active (rate-limited to one row per 2 s).  Read-only on the
 * chip; this is the evidence a future investigation needs. */
int  battery_learn_sample(BatteryLearnState *ls, const GaugeTelemetry *g,
                          char *err, size_t err_len);

/* Small sysfs helpers (also used by the helper CLI). */
int  battery_read_text(const char *path, char *buf, size_t len);
int  battery_read_int(const char *path, int *out);

#endif
