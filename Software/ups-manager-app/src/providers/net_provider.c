/* Network provider: real Linux interface data for the Network page.
 *
 * Sources: /proc/net/route (default route and gateway), getifaddrs (IPv4
 * address), /sys/class/net/<if>/statistics (traffic counters), /proc/net/
 * wireless (signal) and /etc/resolv.conf (resolvers).  NetworkManager is
 * asked only for the connection name, because the kernel exposes no SSID
 * through these files; if it is missing the rest of the page still works.
 * No data is invented: fields are empty and the state is Disconnected when
 * the system has no active connection.
 */
#define _GNU_SOURCE
#include "providers/net_provider.h"

#include <arpa/inet.h>
#include <errno.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define NET_PERIOD_NS 5000000000ULL
#define NET_FIRST_PERIOD_NS 1000000000ULL
#define SSID_PERIOD_NS 30000000000ULL

static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_t s_thread;
static int s_started;
static volatile int s_running;
static EchoNetInfo s_info;

static uint64_t monotonic_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static void sleep_ns(uint64_t ns)
{
    struct timespec ts = {
        .tv_sec = (time_t)(ns / 1000000000ULL),
        .tv_nsec = (long)(ns % 1000000000ULL),
    };
    while (nanosleep(&ts, &ts) == -1 && errno == EINTR) {
    }
}

static int read_line(const char *path, char *buf, size_t n)
{
    FILE *f = fopen(path, "r");
    if (!f)
        return -1;
    if (!fgets(buf, (int)n, f)) {
        fclose(f);
        return -1;
    }
    fclose(f);
    size_t len = strlen(buf);
    while (len && (buf[len - 1] == '\n' || buf[len - 1] == '\r'))
        buf[--len] = 0;
    return 0;
}

static int read_u64(const char *path, uint64_t *out)
{
    char buf[32];
    if (read_line(path, buf, sizeof(buf)) < 0)
        return -1;
    char *end = NULL;
    unsigned long long v = strtoull(buf, &end, 10);
    if (end == buf)
        return -1;
    *out = (uint64_t)v;
    return 0;
}

/* Parses /proc/net/route.  Returns the interface of the lowest-metric default
 * route, or 0 when the system has no default route. */
static int default_route(char *ifname, size_t n, char *gateway, size_t gn)
{
    FILE *f = fopen("/proc/net/route", "r");
    if (!f)
        return 0;
    char line[256];
    int found = 0;
    unsigned int best_metric = ~0u;
    if (!fgets(line, sizeof(line), f)) { /* header */
        fclose(f);
        return 0;
    }
    while (fgets(line, sizeof(line), f)) {
        char ifc[32], dest[16], gw[16], mask[16];
        unsigned int flags, refcnt, use, metric;
        if (sscanf(line, "%31s %15s %15s %x %u %u %u %15s", ifc, dest, gw,
                   &flags, &refcnt, &use, &metric, mask) != 8)
            continue;
        if (strcmp(dest, "00000000") != 0 || !(flags & 0x2))
            continue;
        if (metric > best_metric)
            continue;
        best_metric = metric;
        snprintf(ifname, n, "%.*s", (int)(n - 1), ifc);
        unsigned int raw = (unsigned int)strtoul(gw, NULL, 16);
        struct in_addr a = { .s_addr = raw };
        snprintf(gateway, gn, "%s", inet_ntoa(a));
        found = 1;
    }
    fclose(f);
    return found;
}

static int interface_up(const char *ifname)
{
    char path[128], state[32] = "";
    uint64_t carrier = 0;
    snprintf(path, sizeof(path), "/sys/class/net/%s/carrier", ifname);
    if (read_u64(path, &carrier) == 0)
        return carrier != 0;
    snprintf(path, sizeof(path), "/sys/class/net/%s/operstate", ifname);
    if (read_line(path, state, sizeof(state)) == 0)
        return !strcmp(state, "up") || !strcmp(state, "unknown");
    return 0;
}

static void ipv4_address(const char *ifname, char *buf, size_t n)
{
    buf[0] = 0;
    struct ifaddrs *ifs = NULL;
    if (getifaddrs(&ifs) != 0)
        return;
    for (struct ifaddrs *i = ifs; i; i = i->ifa_next) {
        if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET)
            continue;
        if (strcmp(i->ifa_name, ifname) != 0)
            continue;
        struct sockaddr_in *sin = (struct sockaddr_in *)i->ifa_addr;
        inet_ntop(AF_INET, &sin->sin_addr, buf, (socklen_t)n);
        break;
    }
    freeifaddrs(ifs);
}

static void resolvers(char *buf, size_t n)
{
    buf[0] = 0;
    FILE *f = fopen("/etc/resolv.conf", "r");
    if (!f)
        return;
    char line[256];
    size_t used = 0;
    while (fgets(line, sizeof(line), f)) {
        char addr[64];
        if (sscanf(line, "nameserver %63s", addr) != 1)
            continue;
        int w = snprintf(buf + used, used < n ? n - used : 0, "%s%s",
                         used ? ", " : "", addr);
        if (w <= 0)
            break;
        used += (size_t)w;
        if (used + 2 >= n)
            break;
    }
    fclose(f);
}

static int wireless_signal(const char *ifname)
{
    FILE *f = fopen("/proc/net/wireless", "r");
    if (!f)
        return -32768;
    char line[256];
    int level = -32768;
    while (fgets(line, sizeof(line), f)) {
        char name[32];
        float link, lev, noise;
        if (sscanf(line, " %31[^:]: %f %f %f", name, &link, &lev, &noise) != 4)
            continue;
        if (strcmp(name, ifname) != 0)
            continue;
        level = (int)lev;
        break;
    }
    fclose(f);
    return level;
}

static void connection_name(const char *ifname, char *buf, size_t n)
{
    buf[0] = 0;
    char cmd[160];
    snprintf(cmd, sizeof(cmd),
             "nmcli -t -g GENERAL.CONNECTION device show %s 2>/dev/null",
             ifname);
    FILE *p = popen(cmd, "r");
    if (!p)
        return;
    if (fgets(buf, (int)n, p)) {
        size_t len = strlen(buf);
        while (len && (buf[len - 1] == '\n' || buf[len - 1] == '\r'))
            buf[--len] = 0;
    }
    pclose(p);
}

/* Some kernels build without /proc/net/wireless (no wireless extensions).
 * NetworkManager still knows the active link quality; ask it for the row
 * marked IN-USE.  Returns -1 when it cannot be read. */
static int nm_signal_percent(void)
{
    FILE *p = popen("nmcli -t -g IN-USE,SIGNAL device wifi list "
                    "--rescan no 2>/dev/null", "r");
    if (!p)
        return -1;
    int pct = -1;
    char line[64];
    while (fgets(line, sizeof(line), p)) {
        int v;
        if (sscanf(line, "*:%d", &v) == 1) {
            pct = v;
            break;
        }
    }
    pclose(p);
    return pct;
}

static void fmt_rate(double bytes_per_s, char *buf, size_t n)
{
    if (bytes_per_s < 0) {
        snprintf(buf, n, "--");
    } else if (bytes_per_s >= 1024.0 * 1024.0) {
        snprintf(buf, n, "%.1f MB/s", bytes_per_s / (1024.0 * 1024.0));
    } else if (bytes_per_s >= 1024.0) {
        snprintf(buf, n, "%.1f kB/s", bytes_per_s / 1024.0);
    } else {
        snprintf(buf, n, "%.0f B/s", bytes_per_s);
    }
}

static char s_ssid[40];
static int s_signal_pct = -1;

static void sample(void)
{
    char ifname[16] = "", gateway[40] = "";
    int has_route = default_route(ifname, sizeof(ifname), gateway,
                                  sizeof(gateway));
    EchoNetInfo next;
    memset(&next, 0, sizeof(next));
    next.valid = 1;
    next.signal_dbm = -32768;
    next.signal_pct = -1;
    snprintf(next.rx_rate, sizeof(next.rx_rate), "--");
    snprintf(next.tx_rate, sizeof(next.tx_rate), "--");

    if (!has_route || !ifname[0]) {
        snprintf(next.state, sizeof(next.state), "Disconnected");
        pthread_mutex_lock(&s_lock);
        s_info = next;
        pthread_mutex_unlock(&s_lock);
        return;
    }
    snprintf(next.ifname, sizeof(next.ifname), "%s", ifname);
    snprintf(next.gateway, sizeof(next.gateway), "%s", gateway);
    ipv4_address(ifname, next.ip, sizeof(next.ip));
    resolvers(next.dns, sizeof(next.dns));
    next.signal_dbm = wireless_signal(ifname);
    snprintf(next.ssid, sizeof(next.ssid), "%s", s_ssid);
    next.signal_pct = s_signal_pct;
    next.connected = interface_up(ifname);
    if (!next.connected) {
        snprintf(next.state, sizeof(next.state), "Disconnected");
        pthread_mutex_lock(&s_lock);
        s_info = next;
        pthread_mutex_unlock(&s_lock);
        return;
    }
    snprintf(next.state, sizeof(next.state), "Connected");

    char path[128];
    uint64_t rx = 0, tx = 0;
    snprintf(path, sizeof(path), "/sys/class/net/%s/statistics/rx_bytes",
             ifname);
    int have_rx = read_u64(path, &rx) == 0;
    snprintf(path, sizeof(path), "/sys/class/net/%s/statistics/tx_bytes",
             ifname);
    int have_tx = read_u64(path, &tx) == 0;

    pthread_mutex_lock(&s_lock);
    static uint64_t last_ns, last_rx, last_tx;
    static int have_last;
    uint64_t now = monotonic_ns();
    double dt = have_last ? (double)(now - last_ns) / 1e9 : 0.0;
    if (have_last && dt > 0.2) {
        if (have_rx && rx >= last_rx)
            fmt_rate((double)(rx - last_rx) / dt, next.rx_rate,
                     sizeof(next.rx_rate));
        if (have_tx && tx >= last_tx)
            fmt_rate((double)(tx - last_tx) / dt, next.tx_rate,
                     sizeof(next.tx_rate));
    }
    if (have_rx && have_tx) {
        last_rx = rx;
        last_tx = tx;
        last_ns = now;
        have_last = 1;
    }
    static uint64_t connected_since_ns;
    if (!s_info.connected || strcmp(s_info.ifname, ifname) != 0)
        connected_since_ns = now;
    next.uptime_s = connected_since_ns ? (now - connected_since_ns) / 1000000000ULL
                                       : 0;
    s_info = next;
    pthread_mutex_unlock(&s_lock);
}

static void refresh_ssid(void)
{
    char ifname[16] = "";
    char gw[40];
    if (!default_route(ifname, sizeof(ifname), gw, sizeof(gw)))
        return;
    char name[40];
    connection_name(ifname, name, sizeof(name));
    int pct = nm_signal_percent();
    snprintf(s_ssid, sizeof(s_ssid), "%s", name);
    s_signal_pct = pct;
    pthread_mutex_lock(&s_lock);
    snprintf(s_info.ssid, sizeof(s_info.ssid), "%s", name);
    s_info.signal_pct = pct;
    pthread_mutex_unlock(&s_lock);
}

static void *net_thread(void *arg)
{
    (void)arg;
    uint64_t next = 0, next_ssid = 0;
    int first = 1;
    while (s_running) {
        uint64_t now = monotonic_ns();
        if (now >= next) {
            sample();
            /* A second sample one second later fills in RX/TX rates instead
             * of leaving them at "--" for the first five seconds. */
            next = now + (first ? NET_FIRST_PERIOD_NS : NET_PERIOD_NS);
            first = 0;
        }
        if (now >= next_ssid) {
            refresh_ssid();
            next_ssid = now + SSID_PERIOD_NS;
        }
        sleep_ns(200000000ULL);
    }
    return NULL;
}

int echo_net_provider_start(void)
{
    if (s_started)
        return 0;
    memset(&s_info, 0, sizeof(s_info));
    snprintf(s_info.state, sizeof(s_info.state), "No interface");
    s_running = 1;
    if (pthread_create(&s_thread, NULL, net_thread, NULL) != 0) {
        s_running = 0;
        fprintf(stderr, "net provider: cannot create thread: %s\n",
                strerror(errno));
        return -1;
    }
    pthread_setname_np(s_thread, "echo-net");
    s_started = 1;
    return 0;
}

void echo_net_provider_stop(void)
{
    if (!s_started)
        return;
    s_running = 0;
    pthread_join(s_thread, NULL);
    s_started = 0;
}

int echo_net_provider_snapshot(EchoNetInfo *out)
{
    if (!out)
        return -1;
    pthread_mutex_lock(&s_lock);
    *out = s_info;
    pthread_mutex_unlock(&s_lock);
    return out->valid ? 0 : -1;
}
