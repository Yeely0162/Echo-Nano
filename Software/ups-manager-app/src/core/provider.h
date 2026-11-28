#ifndef ECHO_CORE_PROVIDER_H
#define ECHO_CORE_PROVIDER_H

#include <stddef.h>

#include "core/data.h"

/* Data Provider: owns one data source (hardware or system) and exposes
 * thread-safe copies.  Providers must not depend on LVGL, and snapshot()
 * must not perform hardware I/O - the sampling thread does that. */
typedef struct EchoProvider EchoProvider;

struct EchoProvider {
    const char *id;   /* stable id used by modules and data bindings */
    const char *name;
    int  (*init)(EchoProvider *p);
    int  (*start)(EchoProvider *p);   /* 0 even if the device is absent but
                                       * the provider can keep retrying */
    void (*stop)(EchoProvider *p);
    void (*release)(EchoProvider *p);
    /* Copy the current snapshot into out.  Returns 0 on success.  The
     * provider decides the snapshot type; cap is sizeof(out). */
    int  (*snapshot)(EchoProvider *p, void *out, size_t cap);
    EchoDataMeta (*meta)(EchoProvider *p);
    int started;      /* owned by the registry */
    void *priv;
};

void echo_provider_register(EchoProvider *provider);
EchoProvider *echo_provider_find(const char *id);
int  echo_provider_start_all(void);
void echo_provider_stop_all(void);
int  echo_provider_count(void);

/* CLOCK_MONOTONIC in nanoseconds. */
uint64_t echo_monotonic_ns(void);

#endif
