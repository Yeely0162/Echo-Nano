#ifndef ECHO_PROVIDERS_NET_PROVIDER_H
#define ECHO_PROVIDERS_NET_PROVIDER_H

#include <stdint.h>

/* Network provider for the Network page and the Settings summary.
 *
 * Everything here comes from the running Linux system: the kernel default
 * route, getifaddrs, /sys/class/net statistics, /proc/net/wireless and the
 * configured resolvers.  NetworkManager is asked for the connection name
 * (the SSID on this device) and, on kernels without wireless extensions,
 * for the active link quality; a failure there never invalidates the
 * interface, address or traffic data.  Nothing is fabricated: when there is
 * no default route the provider reports Disconnected and empty fields. */
typedef struct {
    int      valid;             /* at least one sample completed */
    int      connected;         /* carrier up and a default route present */
    char     ifname[16];
    char     ssid[40];          /* may be empty for non-wireless links */
    char     ip[40];
    char     gateway[40];
    char     dns[64];
    int      signal_dbm;        /* -32768 when unavailable */
    int      signal_pct;        /* NetworkManager quality 0-100, -1 unknown */
    char     rx_rate[16];       /* human bytes/s, "--" when unknown */
    char     tx_rate[16];
    uint64_t uptime_s;          /* daemon-observed time connected */
    char     state[24];         /* Connected / Disconnected / No interface */
} EchoNetInfo;

int  echo_net_provider_start(void);
void echo_net_provider_stop(void);
int  echo_net_provider_snapshot(EchoNetInfo *out);

#endif
