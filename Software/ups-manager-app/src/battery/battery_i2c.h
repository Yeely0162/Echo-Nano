#ifndef ECHO_BATTERY_I2C_H
#define ECHO_BATTERY_I2C_H

#include <stddef.h>
#include <stdint.h>

/* Low-level access to the two battery chips on i2c-0.  Nothing above this
 * layer may touch /dev/i2c-0: the helper owns every transaction, the Studio
 * page only reads the helper's text output.
 *
 * BQ27220 (gauge) 0x55, BQ25895 (charger) 0x6a. */
#define ECHO_BATTERY_I2C_BUS "/dev/i2c-0"
#define BQ27220_ADDR 0x55
#define BQ25895_ADDR 0x6a

typedef struct {
    int fd;
} BatteryI2c;

int  battery_i2c_open(BatteryI2c *io, char *err, size_t err_len);
void battery_i2c_close(BatteryI2c *io);

/* BQ27220 standard data commands (little-endian words). */
int bq27220_read_word(BatteryI2c *io, uint8_t cmd, uint16_t *out,
                      char *err, size_t err_len);
int bq27220_read_bytes(BatteryI2c *io, uint8_t cmd, uint8_t *buf, size_t len,
                       char *err, size_t err_len);
int bq27220_control(BatteryI2c *io, uint16_t sub, char *err, size_t err_len);
int bq27220_read_operation_status(BatteryI2c *io, uint16_t *out,
                                  char *err, size_t err_len);
int bq27220_read_control_status(BatteryI2c *io, uint16_t *out,
                                char *err, size_t err_len);

/* Data-memory block transfer.  The address is byte-addressed: data[0] is the
 * byte at addr.  The sequence (separate 0x3e/0x3f writes, data-first read,
 * checksum over data + address bytes) is the one validated on this board. */
int bq27220_df_read(BatteryI2c *io, uint16_t addr, uint8_t data[32],
                    uint8_t *len, char *err, size_t err_len);
int bq27220_df_write(BatteryI2c *io, uint16_t addr, const uint8_t data[32],
                     uint8_t len, char *err, size_t err_len);

/* Security / configuration modes. */
int bq27220_security(BatteryI2c *io, int *state, char *err, size_t err_len);
int bq27220_unseal(BatteryI2c *io, char *err, size_t err_len);
int bq27220_enter_full_access(BatteryI2c *io, char *err, size_t err_len);
int bq27220_enter_cfg_update(BatteryI2c *io, char *err, size_t err_len);
int bq27220_exit_cfg_update(BatteryI2c *io, char *err, size_t err_len);
int bq27220_seal(BatteryI2c *io, char *err, size_t err_len);
int bq27220_reset(BatteryI2c *io, char *err, size_t err_len);

/* Calibration mode. */
int bq27220_enter_cal(BatteryI2c *io, char *err, size_t err_len);
/* Polls CONTROL_STATUS until (status & mask) == value. */
int bq27220_wait_control_bits(BatteryI2c *io, uint16_t mask, uint16_t value,
                              int timeout_ms, char *err, size_t err_len);
int bq27220_exit_cal(BatteryI2c *io, char *err, size_t err_len);

/* TI's F4 float used by the CC Gain / CC Delta data-memory fields.  This is
 * not IEEE-754: byte 0 is the exponent + 128, byte 1 holds the sign and the
 * upper mantissa, and the remaining two bytes are the fraction. */
double bq27xxx_f4_decode(const uint8_t b[4]);
void   bq27xxx_f4_encode(double value, uint8_t out[4]);

/* BQ25895 single-byte registers. */
int bq25895_read(BatteryI2c *io, uint8_t reg, uint8_t *val,
                 char *err, size_t err_len);
int bq25895_write(BatteryI2c *io, uint8_t reg, uint8_t val,
                  char *err, size_t err_len);
/* Read-modify-write; verifies the result and restores the old value when
 * the readback does not match. */
int bq25895_update(BatteryI2c *io, uint8_t reg, uint8_t mask, uint8_t value,
                   char *err, size_t err_len);

#endif
