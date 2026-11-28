/* Network page: live Linux interface information.
 *
 * Values come from the daemon's network provider (default route, addresses,
 * resolvers, kernel counters and NetworkManager's connection name).  When
 * the device has no default route the page says Disconnected and shows no
 * stale or made-up values.
 */
#include <stdio.h>
#include <string.h>

#include "ui/components/ui_components.h"
#include "ui/core/ui_page.h"
#include "ui/core/ui_theme.h"
#include "ui/core/ui_tokens.h"
#include "ui/fonts/ui_fonts.h"

typedef struct {
    lv_obj_t *screen;
    lv_obj_t *state, *ifname, *ssid, *ip, *gateway, *dns;
    lv_obj_t *signal, *rx, *tx, *uptime;
    lv_obj_t *note;
} NetworkPage;

static NetworkPage s_page;

static lv_obj_t *row(lv_obj_t *scr, int y, const char *label)
{
    lv_obj_t *v = ui_kv_create(scr, 6, y, 130, 78, label);
    lv_label_set_long_mode(v, LV_LABEL_LONG_MODE_DOTS);
    return v;
}

static void build(lv_obj_t *scr)
{
    const EchoUiTheme *t = ui_theme();
    lv_obj_clean(scr);
    lv_obj_set_style_bg_color(scr, lv_color_hex(t->bg), 0);

    ui_label_create(scr, 6, 3, 130, "NETWORK", t->text, UI_FONT_TITLE,
                    LV_TEXT_ALIGN_LEFT);
    ui_divider_create(scr, 0, 23, UI_SCREEN_W);

    int y = 32;
    s_page.state = row(scr, y, "State"); y += 21;
    s_page.ifname = row(scr, y, "Iface"); y += 21;
    s_page.ssid = row(scr, y, "SSID"); y += 21;
    s_page.ip = row(scr, y, "IPv4"); y += 21;
    s_page.gateway = row(scr, y, "GW"); y += 21;
    s_page.dns = row(scr, y, "DNS"); y += 21;
    s_page.signal = row(scr, y, "Signal"); y += 21;
    s_page.rx = row(scr, y, "RX"); y += 21;
    s_page.tx = row(scr, y, "TX"); y += 21;
    s_page.uptime = row(scr, y, "Uptime"); y += 25;

    ui_divider_create(scr, 6, y + 4, 130);
    s_page.note = ui_label_create(scr, 6, y + 12, 130, "Source: Linux kernel",
                                  t->text_muted, UI_FONT_LABEL,
                                  LV_TEXT_ALIGN_LEFT);
    lv_obj_invalidate(scr);
}

static lv_obj_t *network_create(void)
{
    s_page.screen = ui_screen_create();
    build(s_page.screen);
    return s_page.screen;
}

static void network_theme_changed(void)
{
    if (s_page.screen)
        build(s_page.screen);
}

static const char *fmt_dur(uint64_t sec, char *buf, size_t n)
{
    unsigned long long d = sec / 86400, h = (sec % 86400) / 3600,
                        m = (sec % 3600) / 60;
    if (d)
        snprintf(buf, n, "%llud%02lluh", d, h);
    else if (h)
        snprintf(buf, n, "%lluh%02llum", h, m);
    else
        snprintf(buf, n, "%llum", m);
    return buf;
}

static void network_update(const DashboardSnapshot *s)
{
    if (!s_page.screen || !s)
        return;
    static uint32_t last_ms;
    uint32_t now = lv_tick_get();
    if (last_ms && now - last_ms < 400)
        return;
    last_ms = now;

    const EchoUiTheme *t = ui_theme();
    const EchoNetInfo *n = &s->net;
    char buf[48];
    int connected = n->valid && n->connected;

    ui_label_set(s_page.state, n->valid ? n->state : "NO DATA");
    ui_label_set_color(s_page.state, connected ? t->ok : t->error);

    if (!connected) {
        const char *dash = "--";
        ui_label_set(s_page.ifname, n->ifname[0] ? n->ifname : dash);
        ui_label_set(s_page.ssid, dash);
        ui_label_set(s_page.ip, dash);
        ui_label_set(s_page.gateway, dash);
        ui_label_set(s_page.dns, dash);
        ui_label_set(s_page.signal, dash);
        ui_label_set(s_page.rx, dash);
        ui_label_set(s_page.tx, dash);
        ui_label_set(s_page.uptime, dash);
        ui_label_set_color(s_page.ssid, t->text_muted);
        ui_label_set_color(s_page.ip, t->text_muted);
        ui_label_set(s_page.note,
                     n->valid ? "No default route" : "Waiting for network data");
        ui_label_set_color(s_page.note, n->valid ? t->warn : t->text_muted);
        return;
    }

    ui_label_set(s_page.ifname, n->ifname);
    ui_label_set(s_page.ssid, n->ssid[0] ? n->ssid : "--");
    ui_label_set(s_page.ip, n->ip[0] ? n->ip : "--");
    ui_label_set(s_page.gateway, n->gateway[0] ? n->gateway : "--");
    ui_label_set(s_page.dns, n->dns[0] ? n->dns : "--");
    if (n->signal_pct >= 0) {
        snprintf(buf, sizeof(buf), "%d %%", n->signal_pct);
        ui_label_set(s_page.signal, buf);
        ui_label_set_color(s_page.signal,
                           n->signal_pct >= 60 ? t->ok
                           : n->signal_pct >= 40 ? t->warn : t->error);
    } else if (n->signal_dbm > -32768) {
        snprintf(buf, sizeof(buf), "%d dBm", n->signal_dbm);
        ui_label_set(s_page.signal, buf);
        ui_label_set_color(s_page.signal,
                           n->signal_dbm >= -60 ? t->ok
                           : n->signal_dbm >= -75 ? t->warn : t->error);
    } else {
        ui_label_set(s_page.signal, "n/a");
        ui_label_set_color(s_page.signal, t->text_muted);
    }
    ui_label_set(s_page.rx, n->rx_rate);
    ui_label_set(s_page.tx, n->tx_rate);
    ui_label_set(s_page.uptime, fmt_dur(n->uptime_s, buf, sizeof(buf)));
    ui_label_set(s_page.note, "Source: Linux kernel");
    ui_label_set_color(s_page.note, t->text_muted);
}

static const UiPage s_network_page = {
    .id = "network",
    .create = network_create,
    .update = network_update,
    .theme_changed = network_theme_changed,
};

__attribute__((constructor)) static void network_page_register(void)
{
    ui_page_register(&s_network_page);
}
