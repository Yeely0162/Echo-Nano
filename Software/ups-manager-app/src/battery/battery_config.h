#ifndef ECHO_BATTERY_CONFIG_H
#define ECHO_BATTERY_CONFIG_H

#include <stddef.h>

#define ECHO_BATTERY_CFG_PATH "/etc/echo-nano/battery.conf"
#define ECHO_BATTERY_STATE_PATH "/var/lib/echo-nano/battery.state"
#define ECHO_BATTERY_LEARN_PATH "/var/lib/echo-nano/battery-learn.state"
/* What the last successful gauge apply wrote into data memory.  Design
 * voltage has no sealed read command, so this record plus the chip's own
 * DesignCapacity is how a boot-time re-apply avoids unsealing needlessly. */
#define ECHO_BATTERY_GAUGE_STATE_PATH "/var/lib/echo-nano/battery-gauge.state"
#define ECHO_BATTERY_LOCK_PATH "/run/lock/echo-nano-battery.lock"

/* Validated range for every user-visible setting.  The charger limits come
 * from the BQ25895 register fields: ICHG 0–5056 mA / 64 mA, VREG 3840–4608
 * mV / 16 mV, ITERM and IPRECHG 64–1024 mA / 64 mA, IINLIM 100–3250 mA /
 * 50 mA.  The gauge accepts 0–32767 mAh in its Design Capacity field. */
#define CFG_DESIGN_CAP_MIN 100
#define CFG_DESIGN_CAP_MAX 32767
#define CFG_DESIGN_VOLT_MIN 2500
#define CFG_DESIGN_VOLT_MAX 4400
#define CFG_ICHG_MAX 5056
#define CFG_VREG_MIN 3840
#define CFG_VREG_MAX 4608
#define CFG_ITERM_MIN 64
#define CFG_ITERM_MAX 1024
#define CFG_IPRECHG_MIN 64
#define CFG_IPRECHG_MAX 1024
#define CFG_IINLIM_MIN 100
#define CFG_IINLIM_MAX 3250

typedef struct {
    int  version;
    int  design_capacity_mah;
    int  design_voltage_mv;
    char chemistry[24];      /* metadata only: li-ion, li-po, lifepo4, other */
    int  cedv_profile;       /* 0 = leave unchanged, 1..6 = SET_PROFILE_n */
    int  charger_enabled;
    int  charge_current_ma;
    int  charge_voltage_mv;
    int  termination_current_ma;
    int  precharge_current_ma;
    int  input_current_limit_ma;
    int  ship_on_shutdown;
    char updated[32];
} BatteryConfig;

void battery_config_defaults(BatteryConfig *cfg);
int  battery_config_validate(const BatteryConfig *cfg, char *err,
                             size_t err_len);
/* Loads cfg; on any error cfg is left at its defaults and -1 is returned.
 * A corrupt main file falls back to battery.conf.bak. */
int  battery_config_load(BatteryConfig *cfg, char *err, size_t err_len);
int  battery_config_save(BatteryConfig *cfg, char *err, size_t err_len);
/* Accepts one key=value pair and validates it.  Returns 0 on success. */
int  battery_config_set(BatteryConfig *cfg, const char *key, const char *value,
                        char *err, size_t err_len);

/* key=value text used by the helper's CLI output. */
void battery_config_format(const BatteryConfig *cfg,
                           void (*emit)(void *ctx, const char *key,
                                        const char *value),
                           void *ctx);

const char *battery_chemistry_name(const char *value);
int  battery_chemistry_valid(const char *value);

#endif
