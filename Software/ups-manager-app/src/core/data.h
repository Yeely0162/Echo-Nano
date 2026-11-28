#ifndef ECHO_CORE_DATA_H
#define ECHO_CORE_DATA_H

#include <stdint.h>

/* Common validity metadata carried by every provider snapshot.  The UI uses
 * state + updated_ns to choose Normal/Invalid/Stale/Error presentation; a
 * stale or failed provider must never be displayed as if it were fresh. */
typedef enum {
    ECHO_DATA_INVALID = 0, /* no usable sample yet */
    ECHO_DATA_VALID   = 1, /* fresh and usable */
    ECHO_DATA_STALE   = 2, /* last sample is older than the provider limit */
    ECHO_DATA_ERROR   = 3  /* device/read error */
} EchoDataState;

typedef struct {
    EchoDataState state;
    uint64_t updated_ns;   /* CLOCK_MONOTONIC time of the last good sample */
    uint32_t error_count;  /* cumulative errors */
    int32_t  last_errno;   /* last error, 0 when none */
} EchoDataMeta;

const char *echo_data_state_name(EchoDataState state);

#endif
