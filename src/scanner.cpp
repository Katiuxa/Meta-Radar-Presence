#include "scanner.h"
#include "oui.h"

#include <WiFi.h>
#include <esp_netif.h>
#include <esp_netif_net_stack.h>
#include <esp_wifi_types.h>
#include <lwip/etharp.h>
#include <lwip/ip4_addr.h>
#include <lwip/tcpip.h>

#include <stdio.h>
#include <string.h>
#include <time.h>

static Device devs[MAX_DEVICES];
static ApInfo aps[MAX_AP];
static int ap_count = 0;
static int ap_epoch = 0;
static bool ap_busy = false;
static uint32_t ap_t0 = 0;

static bool monitor = false;
static bool joining = false;
static uint8_t join_phase = 0;
static uint32_t join_t0 = 0;
static uint32_t join_hold = 0;
static uint32_t ntp_after = 0;
static char try_ssid[SSID_MAX];
static char try_pass[PASS_MAX];
static char saved_ssid[SSID_MAX];
static bool auto_on = false;
static uint32_t retry_at = 0;
static bool ntp_started = false;

enum Phase : uint8_t { PH_IDLE = 0, PH_ARP = 1 };
static Phase phase = PH_IDLE;
static uint8_t arp_host = 1;
static uint32_t arp_until = 0;
static bool sweep_wrapped = false;
static bool sweep_active = false;
static uint32_t next_sweep = 0;
static uint32_t sweep_mark = 0;
static uint32_t primed_at = 0;
static bool primed = false;
static bool armed = false;
static uint16_t sweep_id = 0;
static uint8_t sweep_phase = 0;
static bool manual_sweep = false;
static bool sweep_again = false;
static uint32_t sweep_began = 0;
static uint32_t latest_arrive = 0;
constexpr uint32_t LIST_HOLD_MS = 10UL * 60UL * 1000UL;
static uint8_t learn_left = 3;
static uint32_t collect_until = 0;
static int confirm_i = 0;

static bool dirty = false;
static uint32_t dev_stamp = 1;
static uint8_t view_k = 255;
static uint32_t view_stamp = 0;
static int view_n = 0;
static uint8_t view_idx[MAX_DEVICES];

static PresenceEvent evq[8];
static int ev_h = 0;
static int ev_t = 0;

static void bump() { dev_stamp++; }

static void copy_vis(char* dst, size_t n, const char* src) {
    if (!src) src = "";
    size_t i = 0;
    for (; i + 1 < n && src[i]; ++i) {
        unsigned char c = (unsigned char)src[i];
        dst[i] = (c >= 32 && c < 127) ? (char)c : ' ';
    }
    dst[i] = 0;
}

static bool mac_eq(const char* a, const char* b) {
    if (!a || !b) return false;
    for (int i = 0; i < MAC_MAX; ++i) {
        char ca = a[i];
        char cb = b[i];
        if (ca >= 'a' && ca <= 'z') ca = (char)(ca - 32);
        if (cb >= 'a' && cb <= 'z') cb = (char)(cb - 32);
        if (ca != cb) return false;
        if (!ca) return true;
    }
    return true;
}

static void format_mac_be(char* dst, size_t n, const uint8_t* v) {
    snprintf(dst, n, "%02X:%02X:%02X:%02X:%02X:%02X", v[0], v[1], v[2], v[3], v[4], v[5]);
}

static bool worth_alert(const Device* d) {
    if (!d) return false;
    if (d->named) return true;
    static const char* yes[] = {"Phone/tablet", "Phone/PC", "Apple", "Samsung", "Google", "Xiaomi", "Huawei", "Motorola",
                                "Nokia",    "Intel",    "Microsoft", "Dell", "HP",     "Lenovo", "Asus"};
    for (const char* s : yes) {
        if (strcmp(d->guess, s) == 0) return true;
    }
    return false;
}

static void push_event(const Device* d, bool arrived, bool fresh) {
    if (!d) return;
    // Every arrival is announced. A leave is kept for a named device or a phone, not for a plug.
    if (!arrived && !d->named && !worth_alert(d)) return;
    int next = (ev_h + 1) % 8;
    if (next == ev_t) return;
    PresenceEvent* e = &evq[ev_h];
    memset(e, 0, sizeof(*e));
    const char* who = d->named && d->name[0] ? d->name : (d->guess[0] ? d->guess : "Unknown");
    copy_vis(e->name, sizeof(e->name), who);
    copy_vis(e->mac, sizeof(e->mac), d->mac);
    copy_vis(e->ip, sizeof(e->ip), d->ip);
    e->arrived = arrived ? 1 : 0;
    e->fresh = fresh ? 1 : 0;
    e->named = d->named;
    e->alarm = d->alarm;
    ev_h = next;
}

static void apply_guess(Device* d) {
    if (!d || !d->mac[0]) return;
    unsigned a = 0, b = 0, c = 0;
    if (sscanf(d->mac, "%02X:%02X:%02X", &a, &b, &c) != 3) return;
    IPAddress gw = WiFi.gatewayIP();
    IPAddress ip;
    if (d->ip[0] && ip.fromString(d->ip) && gw[0] && ip == gw) {
        copy_vis(d->guess, sizeof(d->guess), "Router");
        return;
    }
    if (a & 0x02) {
        copy_vis(d->guess, sizeof(d->guess), "Phone/tablet");
        return;
    }
    const char* v = oui_vendor((uint8_t)a, (uint8_t)b, (uint8_t)c);
    copy_vis(d->guess, sizeof(d->guess), v && v[0] ? v : "Unknown");
}

static int find_mac(const char* mac) {
    for (int i = 0; i < MAX_DEVICES; ++i) {
        if (devs[i].used && mac_eq(devs[i].mac, mac)) return i;
    }
    return -1;
}

static int alloc_slot() {
    for (int i = 0; i < MAX_DEVICES; ++i) {
        if (!devs[i].used) return i;
    }
    int best = -1;
    for (int pass = 0; pass < 2 && best < 0; ++pass) {
        uint32_t oldest = 0xFFFFFFFF;
        for (int i = 0; i < MAX_DEVICES; ++i) {
            if (!devs[i].used || devs[i].named) continue;
            if (pass == 0 && devs[i].home) continue;
            if (devs[i].last_ms <= oldest) {
                oldest = devs[i].last_ms;
                best = i;
            }
        }
    }
    if (best >= 0) memset(&devs[best], 0, sizeof(devs[best]));
    return best;
}

static void consider_wifi(const char* mac, const char* ip) {
    int idx = find_mac(mac);
    if (idx < 0) {
        idx = alloc_slot();
        if (idx < 0) return;
        memset(&devs[idx], 0, sizeof(devs[idx]));
        copy_vis(devs[idx].mac, sizeof(devs[idx].mac), mac);
        devs[idx].used = 1;
        bump();
    }
    Device* d = &devs[idx];
    bool was = d->home != 0;
    d->home = 1;
    d->last_ms = millis();
    // The opening scan is the household. Last starts with the next arrival.
    if (!was && armed) d->arrive_ms = d->last_ms;
    d->seen_sweep = sweep_id;
    d->misses = 0;
    if (ip && ip[0] && strncmp(d->ip, ip, IP_MAX) != 0) {
        copy_vis(d->ip, sizeof(d->ip), ip);
        if (d->named) dirty = true;
    }
    apply_guess(d);
    if (was) return;
    bump();
    if (!armed) return;
    if (!d->known) {
        d->known = 1;
        d->fresh = d->named ? 0 : 1;
        d->new_ms = millis();
        dirty = true;
        if (armed) push_event(d, true, d->fresh != 0);
    } else if (d->was_away) {
        d->was_away = 0;
        if (armed) push_event(d, true, false);
    }
}

static void age_devices() {
    uint32_t now = millis();
    for (int i = 0; i < MAX_DEVICES; ++i) {
        Device* d = &devs[i];
        if (!d->used) continue;
        if (d->fresh && (now - d->new_ms) > NEW_HOLD_MS) {
            d->fresh = 0;
            bump();
        }
    }
}

static void close_sweep() {
    bool asked = manual_sweep;
    bool follow = sweep_again;
    sweep_again = false;
    sweep_mark = millis();
    manual_sweep = follow;
    if (learn_left) {
        if (!primed) {
            primed = true;
            primed_at = millis();
        }
        learn_left--;
        bool learned = learn_left == 0;
        for (int i = 0; i < MAX_DEVICES; ++i) {
            if (!devs[i].used) continue;
            devs[i].known = 1;
            devs[i].fresh = 0;
            // Opening the radar is not an arrival. Only a later leave counts.
            if (devs[i].home || learned) devs[i].was_away = 0;
            if (learned) devs[i].arrive_ms = 0;
        }
        dirty = true;
        if (learned) armed = true;
        return;
    }
    for (int i = 0; i < MAX_DEVICES; ++i) {
        Device* d = &devs[i];
        if (!d->used || !d->home) continue;
        if (d->seen_sweep == sweep_id) {
            d->misses = 0;
            continue;
        }
        if (!asked) {
            uint32_t quiet = millis() - d->last_ms;
            uint32_t hold = (d->named || worth_alert(d)) ? QUIET_PERSON_MS : QUIET_OTHER_MS;
            if (quiet < hold) continue;
        }
        d->home = 0;
        d->was_away = 1;
        d->misses = 0;
        bump();
        push_event(d, false, false);
    }
}

static struct netif* sta_netif() {
    esp_netif_t* nif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if (!nif) return nullptr;
    struct netif* lw = (struct netif*)esp_netif_get_netif_impl(nif);
    if (!lw || !netif_is_up(lw)) return nullptr;
    return lw;
}

static bool skip_host(uint8_t host) {
    IPAddress ip = WiFi.localIP();
    if (host == 0 || host == 255) return true;
    return host == ip[3];
}

static void harvest_arp() {
    IPAddress lip = WiFi.localIP();
    if (lip[0] == 0) return;
    struct Hit { uint8_t mac[6]; uint8_t host; };
    Hit found[16];
    int n = 0;
    LOCK_TCPIP_CORE();
    for (size_t i = 0; i < 32 && n < 16; ++i) {
        ip4_addr_t* ip = nullptr;
        struct netif* nif = nullptr;
        struct eth_addr* eth = nullptr;
        if (!etharp_get_entry(i, &ip, &nif, &eth) || !ip || !eth) continue;
        if (ip4_addr1(ip) != lip[0] || ip4_addr2(ip) != lip[1] || ip4_addr3(ip) != lip[2]) continue;
        bool ok = false;
        bool bcast = true;
        for (int b = 0; b < 6; ++b) {
            found[n].mac[b] = eth->addr[b];
            if (eth->addr[b] != 0) ok = true;
            if (eth->addr[b] != 0xFF) bcast = false;
        }
        if (!ok || bcast) continue;
        found[n].host = ip4_addr4(ip);
        n++;
    }
    UNLOCK_TCPIP_CORE();
    for (int i = 0; i < n; ++i) {
        if (skip_host(found[i].host)) continue;
        char mac[MAC_MAX];
        char ips[IP_MAX];
        format_mac_be(mac, sizeof(mac), found[i].mac);
        snprintf(ips, sizeof(ips), "%u.%u.%u.%u", lip[0], lip[1], lip[2], found[i].host);
        consider_wifi(mac, ips);
    }
}

// lwIP keeps answered entries for 5 minutes: without a flush a device that left
// still looks present. Each sweep starts from an empty table.
static void flush_arp() {
    struct netif* nif = sta_netif();
    if (!nif) return;
    LOCK_TCPIP_CORE();
    etharp_cleanup_netif(nif);
    UNLOCK_TCPIP_CORE();
}

static void send_arp_batch() {
    struct netif* nif = sta_netif();
    if (!nif) return;
    IPAddress lip = WiFi.localIP();
    if (lip[0] == 0) return;
    int sent = 0;
    int guard = 0;
    while (sent < ARP_BATCH && guard < 254) {
        uint8_t host = arp_host;
        arp_host++;
        guard++;
        if (arp_host >= 255) {
            arp_host = 1;
            sweep_wrapped = true;
        }
        if (skip_host(host)) {
            if (sweep_wrapped) break;
            continue;
        }
        ip4_addr_t dst;
        IP4_ADDR(&dst, lip[0], lip[1], lip[2], host);
        LOCK_TCPIP_CORE();
        etharp_request(nif, &dst);
        UNLOCK_TCPIP_CORE();
        sent++;
        if (sweep_wrapped) break;
    }
}

static void on_connected() {
    phase = PH_ARP;
    arp_host = 1;
    uint32_t now = millis();
    arp_until = now + 800;
    sweep_wrapped = false;
    sweep_active = false;
    sweep_phase = 0;
    next_sweep = now + 800;
    WiFi.setSleep(WIFI_PS_MIN_MODEM);
    WiFi.setTxPower(WIFI_POWER_8_5dBm);
    WiFi.setAutoReconnect(false);
    auto_on = false;
    retry_at = now + 12000;
    if (!ntp_started) ntp_after = now + 4000;
}

static int bars_of(int rssi) {
    if (rssi > -55) return 4;
    if (rssi > -67) return 3;
    if (rssi > -75) return 2;
    if (rssi > -90) return 1;
    return 0;
}

static void sort_aps() {
    for (int i = 1; i < ap_count; ++i) {
        ApInfo key = aps[i];
        int j = i - 1;
        while (j >= 0 && aps[j].rssi < key.rssi) {
            aps[j + 1] = aps[j];
            --j;
        }
        aps[j + 1] = key;
    }
}

static void take_ap(const char* ssid, int8_t rssi, uint8_t open) {
    if (!ssid || !ssid[0]) return;
    for (int i = 0; i < ap_count; ++i) {
        if (strcmp(aps[i].ssid, ssid) == 0) {
            if (rssi > aps[i].rssi) {
                aps[i].rssi = rssi;
                aps[i].open = open;
            }
            return;
        }
    }
    if (ap_count < MAX_AP) {
        ApInfo* a = &aps[ap_count++];
        memset(a, 0, sizeof(*a));
        copy_vis(a->ssid, sizeof(a->ssid), ssid);
        a->rssi = rssi;
        a->open = open;
        return;
    }
    int worst = 0;
    for (int i = 1; i < ap_count; ++i) {
        if (aps[i].rssi < aps[worst].rssi) worst = i;
    }
    if (rssi <= aps[worst].rssi) return;
    memset(&aps[worst], 0, sizeof(aps[worst]));
    copy_vis(aps[worst].ssid, sizeof(aps[worst].ssid), ssid);
    aps[worst].rssi = rssi;
    aps[worst].open = open;
}

static void finish_ap_scan(int n) {
    ap_count = 0;
    if (n < 0) n = 0;
    if (n > 24) n = 24;
    for (int i = 0; i < n; ++i) {
        wifi_ap_record_t* ap = (wifi_ap_record_t*)WiFi.getScanInfoByIndex(i);
        if (!ap || ap->ssid[0] == 0) continue;
        char ssid[SSID_MAX];
        int k = 0;
        for (; k < 32 && ap->ssid[k]; ++k) {
            unsigned char c = ap->ssid[k];
            ssid[k] = (c >= 32 && c < 127) ? (char)c : '?';
        }
        ssid[k] = 0;
        uint8_t open = ap->authmode == WIFI_AUTH_OPEN ? 1 : 0;
        take_ap(ssid, ap->rssi, open);
    }
    sort_aps();
    WiFi.scanDelete();
    ap_busy = false;
    ap_epoch++;
}

static void poll_ap() {
    if (!ap_busy) return;
    int n = WiFi.scanComplete();
    if (n == WIFI_SCAN_RUNNING) {
        if (millis() - ap_t0 > 8000) {
            WiFi.scanDelete();
            ap_busy = false;
            ap_count = 0;
            ap_epoch++;
        }
        return;
    }
    finish_ap_scan(n);
}

// A phone often sleeps through the full sweep and answers a direct question.
static void send_confirm() {
    struct netif* nif = sta_netif();
    IPAddress lip = WiFi.localIP();
    if (!nif || lip[0] == 0) {
        confirm_i = MAX_DEVICES;
        return;
    }
    int sent = 0;
    while (confirm_i < MAX_DEVICES && sent < 6) {
        Device* d = &devs[confirm_i++];
        if (!d->used || !d->home || d->seen_sweep == sweep_id || !d->ip[0]) continue;
        IPAddress ip;
        if (!ip.fromString(d->ip)) continue;
        ip4_addr_t dst;
        IP4_ADDR(&dst, ip[0], ip[1], ip[2], ip[3]);
        LOCK_TCPIP_CORE();
        etharp_request(nif, &dst);
        UNLOCK_TCPIP_CORE();
        sent++;
    }
}

static void radio_loop() {
    uint32_t now = millis();
    if ((int32_t)(now - arp_until) < 0) return;
    arp_until = now + 40;
    if (sweep_phase == 0) {
        if ((int32_t)(now - next_sweep) < 0) return;
        flush_arp();
        sweep_began = now;
        sweep_id++;
        if (sweep_id == 0) sweep_id = 1;
        arp_host = 1;
        sweep_wrapped = false;
        sweep_phase = 1;
        sweep_active = true;
    }
    harvest_arp();
    if (sweep_phase == 1) {
        send_arp_batch();
        if (sweep_wrapped) {
            sweep_wrapped = false;
            sweep_phase = 2;
            collect_until = now + SWEEP_COLLECT_MS;
        }
        return;
    }
    if (sweep_phase == 2) {
        if ((int32_t)(now - collect_until) < 0) return;
        confirm_i = 0;
        sweep_phase = 3;
        collect_until = now + SWEEP_CONFIRM_MS;
        send_confirm();
        return;
    }
    send_confirm();
    if (confirm_i < MAX_DEVICES || (int32_t)(now - collect_until) < 0) return;
    close_sweep();
    sweep_phase = 0;
    sweep_active = false;
    next_sweep = manual_sweep ? now : now + SWEEP_GAP_MS;
}

static bool phone_guess(const char* guess) {
    return strcmp(guess, "Phone/tablet") == 0 || strcmp(guess, "Phone/PC") == 0;
}

static bool on_radar(const Device* d) {
    if (!d || !d->used) return false;
    if (d->home || d->named) return true;
    if (!d->last_ms) return false;
    return (int32_t)(millis() - d->last_ms) < (int32_t)LIST_HOLD_MS;
}

static int list_tier(const Device* d) {
    if (d->named && d->home) return 0;
    if (d->home && (d->fresh || (latest_arrive && d->arrive_ms == latest_arrive))) return 1;
    if (!d->home && !d->named) return 2;
    if (d->named) return 3;
    if (!d->named && phone_guess(d->guess)) return 4;
    return 5;
}

static bool before(const Device* a, const Device* b) {
    int ta = list_tier(a);
    int tb = list_tier(b);
    if (ta != tb) return ta < tb;
    if (ta == 1 && a->arrive_ms != b->arrive_ms) return a->arrive_ms > b->arrive_ms;
    if ((ta == 2 || ta == 3) && a->last_ms != b->last_ms) return a->last_ms > b->last_ms;
    const char* na = a->named ? a->name : a->guess;
    const char* nb = b->named ? b->name : b->guess;
    return strcasecmp(na, nb) < 0;
}

static void rebuild_view(uint8_t kind) {
    if (kind == view_k && view_stamp == dev_stamp) return;
    view_n = 0;
    latest_arrive = 0;
    for (int i = 0; i < MAX_DEVICES; ++i) {
        if (devs[i].used && devs[i].home && devs[i].arrive_ms > latest_arrive) latest_arrive = devs[i].arrive_ms;
    }
    for (int i = 0; i < MAX_DEVICES; ++i) {
        const Device* d = &devs[i];
        if (!on_radar(d)) continue;
        if (kind == VIEW_NAMED && !d->named) continue;
        view_idx[view_n++] = (uint8_t)i;
    }
    for (int i = 1; i < view_n; ++i) {
        uint8_t key = view_idx[i];
        int j = i - 1;
        while (j >= 0 && before(&devs[key], &devs[view_idx[j]])) {
            view_idx[j + 1] = view_idx[j];
            --j;
        }
        view_idx[j + 1] = key;
    }
    view_k = kind;
    view_stamp = dev_stamp;
}

void scanner_begin() {
    memset(devs, 0, sizeof(devs));
    WiFi.persistent(false);
    WiFi.mode(WIFI_STA);
    WiFi.setAutoReconnect(false);
    WiFi.disconnect(false, false);
    WiFi.setSleep(WIFI_PS_MIN_MODEM);
    WiFi.setTxPower(WIFI_POWER_8_5dBm);
    WiFi.setHostname("metaradar");
    phase = PH_IDLE;
}

static bool link_up() {
    return WiFi.status() == WL_CONNECTED && WiFi.localIP()[0] != 0;
}

void scanner_loop() {
    poll_ap();
    if (joining || ap_busy) return;
    if (!monitor) return;
    if (!link_up()) {
        phase = PH_IDLE;
        return;
    }
    if (!auto_on && retry_at && (int32_t)(millis() - retry_at) >= 0) {
        WiFi.setAutoReconnect(true);
        auto_on = true;
    }
    if (ntp_after && (int32_t)(millis() - ntp_after) >= 0) {
        configTzTime("CET-1CEST,M3.5.0,M10.5.0/3", "pool.ntp.org", "time.google.com");
        ntp_started = true;
        ntp_after = 0;
    }
    if (phase == PH_IDLE) on_connected();
    radio_loop();
    age_devices();
}

void scanner_connect(const char* ssid, const char* pass) {
    snprintf(try_ssid, sizeof(try_ssid), "%s", ssid ? ssid : "");
    snprintf(try_pass, sizeof(try_pass), "%s", pass ? pass : "");
    joining = true;
    join_phase = 1;
    join_t0 = millis();
    join_hold = 0;
    monitor = false;
    phase = PH_IDLE;
    WiFi.setAutoReconnect(false);
    WiFi.setSleep(WIFI_PS_MIN_MODEM);
    WiFi.setTxPower(WIFI_POWER_8_5dBm);
    if (WiFi.getMode() != WIFI_STA) WiFi.mode(WIFI_STA);
    if (WiFi.status() == WL_CONNECTED) WiFi.disconnect(false, false);
}

void scanner_cancel_join() {
    joining = false;
    join_phase = 0;
    WiFi.setAutoReconnect(false);
    WiFi.disconnect(false, false);
}

int scanner_join_poll(int* progress) {
    uint32_t now = millis();
    uint32_t el = joining ? (now - join_t0) : 0;
    int p = (int)(el / 220);
    if (p > 90) p = 90;
    if (progress) *progress = p;

    if (!joining) {
        if (link_up()) {
            if (progress) *progress = 100;
            return 1;
        }
        return -1;
    }

    // Let the old disconnect event die before begin(), or it drops the new link.
    if (join_phase == 1) {
        if (el < 450) return 0;
        WiFi.setAutoReconnect(false);
        WiFi.setSleep(WIFI_PS_MIN_MODEM);
        WiFi.setTxPower(WIFI_POWER_8_5dBm);
        WiFi.begin(try_ssid, try_pass);
        join_phase = 2;
        return 0;
    }

    if (!link_up()) {
        join_phase = 2;
        if (el > 20000) {
            joining = false;
            join_phase = 0;
            WiFi.disconnect(false, false);
            return -1;
        }
        return 0;
    }

    if (join_phase != 3) {
        join_phase = 3;
        join_hold = now;
        return 0;
    }
    if ((now - join_hold) < 800) return 0;

    joining = false;
    join_phase = 0;
    snprintf(saved_ssid, sizeof(saved_ssid), "%s", try_ssid);
    on_connected();
    if (progress) *progress = 100;
    return 1;
}

void scanner_start_ap_scan() {
    monitor = false;
    joining = false;
    phase = PH_IDLE;
    WiFi.setAutoReconnect(false);
    WiFi.disconnect(false, false);
    WiFi.mode(WIFI_STA);
    WiFi.scanDelete();
    ap_count = 0;
    ap_busy = true;
    ap_t0 = millis();
    WiFi.scanNetworks(true, false);
}

bool scanner_ap_busy() { return ap_busy; }
int scanner_ap_count() { return ap_count; }
int scanner_ap_epoch() { return ap_epoch; }

void scanner_apply_saved(const SavedNet* nets, int count) {
    if (count < 0) count = 0;
    if (count > MAX_SAVED_NETS) count = MAX_SAVED_NETS;
    for (int i = 0; i < ap_count; ++i) {
        aps[i].saved = 0;
        if (!nets) continue;
        for (int j = 0; j < count; ++j) {
            if (nets[j].ssid[0] && strcmp(aps[i].ssid, nets[j].ssid) == 0) {
                aps[i].saved = 1;
                break;
            }
        }
    }
    ApInfo ordered[MAX_AP];
    int n = 0;
    for (int pass = 0; pass < 2; ++pass) {
        for (int i = 0; i < ap_count; ++i) {
            bool want = pass == 0 ? aps[i].saved : !aps[i].saved;
            if (want) ordered[n++] = aps[i];
        }
    }
    if (n == ap_count) memcpy(aps, ordered, sizeof(ApInfo) * (size_t)ap_count);
}

const ApInfo* scanner_ap(int index) {
    if (index < 0 || index >= ap_count) return nullptr;
    return &aps[index];
}

void scanner_monitor(bool on) {
    if (on && !monitor) {
        uint32_t now = millis();
        for (int i = 0; i < MAX_DEVICES; ++i) {
            if (devs[i].used && devs[i].home) devs[i].last_ms = now;
        }
        if (WiFi.status() == WL_CONNECTED && phase == PH_IDLE) {
            phase = PH_ARP;
            if ((int32_t)(arp_until - millis()) < 0) arp_until = millis() + 800;
        }
    }
    if (!on && monitor) phase = PH_IDLE;
    monitor = on;
}

void scanner_scan_now() {
    if (!monitor || WiFi.status() != WL_CONNECTED) return;
    manual_sweep = true;
    if (sweep_phase == 0) next_sweep = millis();
    else sweep_again = true;
    phase = PH_ARP;
    arp_until = millis();
}

void scanner_abort_scan() {
    if (!ap_busy) return;
    WiFi.scanDelete();
    ap_busy = false;
}

bool scanner_allow_http() {
    if (!monitor || !link_up()) return false;
    return !joining && !ap_busy;
}

bool scanner_connected() { return link_up(); }

bool scanner_sweeping() { return monitor && link_up() && phase == PH_ARP && (sweep_active || !primed); }

bool scanner_sweep_hint() {
    if (!scanner_sweeping()) return false;
    if (manual_sweep) return true;
    return sweep_began && (int32_t)(millis() - sweep_began) < 1000;
}

bool scanner_refreshing() { return manual_sweep; }

const char* scanner_ssid() {
    if (!link_up()) return "";
    return saved_ssid;
}

int scanner_wifi_bars() {
    if (WiFi.status() != WL_CONNECTED) return 0;
    return bars_of(WiFi.RSSI());
}

void scanner_clock(char* dst, size_t n) {
    if (!dst || n == 0) return;
    struct tm t;
    if (!getLocalTime(&t, 0)) {
        snprintf(dst, n, "--:--");
        return;
    }
    snprintf(dst, n, "%02d:%02d", t.tm_hour, t.tm_min);
}

bool scanner_sweep_hot() { return sweep_mark != 0 && (millis() - sweep_mark) < 450; }

void scanner_reset() {
    memset(devs, 0, sizeof(devs));
    primed = false;
    armed = false;
    primed_at = 0;
    sweep_id = 0;
    sweep_phase = 0;
    manual_sweep = false;
    learn_left = 3;
    ev_h = ev_t = 0;
    dirty = false;
    bump();
}

void scanner_import(const StoredDev* in, int count) {
    if (!in || count <= 0) return;
    if (count > MAX_DEVICES) count = MAX_DEVICES;
    for (int i = 0; i < count; ++i) {
        if (!in[i].mac[0] || find_mac(in[i].mac) >= 0) continue;
        int idx = alloc_slot();
        if (idx < 0) break;
        Device* d = &devs[idx];
        memset(d, 0, sizeof(*d));
        copy_vis(d->mac, sizeof(d->mac), in[i].mac);
        copy_vis(d->name, sizeof(d->name), in[i].name);
        copy_vis(d->ip, sizeof(d->ip), in[i].ip);
        copy_vis(d->guess, sizeof(d->guess), in[i].guess);
        d->named = d->name[0] ? 1 : 0;
        d->alarm = (d->named && in[i].alarm) ? 1 : 0;
        d->known = 1;
        d->was_away = 1;
        d->used = 1;
    }
    bump();
}

int scanner_export(StoredDev* out, int max) {
    if (!out || max <= 0) return 0;
    int n = 0;
    for (int i = 0; i < MAX_DEVICES && n < max; ++i) {
        if (!devs[i].used || !devs[i].mac[0]) continue;
        if (!devs[i].known && !devs[i].named) continue;
        StoredDev* d = &out[n++];
        memset(d, 0, sizeof(*d));
        copy_vis(d->mac, sizeof(d->mac), devs[i].mac);
        copy_vis(d->name, sizeof(d->name), devs[i].name);
        copy_vis(d->ip, sizeof(d->ip), devs[i].ip);
        copy_vis(d->guess, sizeof(d->guess), devs[i].guess);
        d->alarm = devs[i].alarm;
    }
    return n;
}

bool scanner_take_dirty() {
    bool d = dirty;
    dirty = false;
    return d;
}

int scanner_home_count() {
    int n = 0;
    for (int i = 0; i < MAX_DEVICES; ++i) {
        if (devs[i].used && devs[i].home) n++;
    }
    return n;
}

int scanner_view_count(uint8_t kind) {
    rebuild_view(kind);
    return view_n;
}

int scanner_view_slot(uint8_t kind, int visible) {
    rebuild_view(kind);
    if (visible < 0 || visible >= view_n) return -1;
    return view_idx[visible];
}

const char* scanner_saved_name(const char* mac) {
    if (!mac || !mac[0]) return "";
    int i = find_mac(mac);
    if (i < 0 || !devs[i].named || !devs[i].name[0]) return "";
    return devs[i].name;
}

bool scanner_on_radar(const Device* d) { return on_radar(d); }

bool scanner_is_last(const Device* d) {
    return d && d->home && latest_arrive && d->arrive_ms == latest_arrive;
}

const Device* scanner_device(int slot) {
    if (slot < 0 || slot >= MAX_DEVICES || !devs[slot].used) return nullptr;
    return &devs[slot];
}

int scanner_find(const char* mac) { return find_mac(mac); }

void scanner_rename(int slot, const char* name) {
    if (slot < 0 || slot >= MAX_DEVICES || !devs[slot].used) return;
    char clean[ALIAS_LEN + 1];
    size_t n = 0;
    if (name) {
        for (size_t i = 0; name[i] && n < ALIAS_LEN; ++i) {
            unsigned char c = (unsigned char)name[i];
            if (c < 32 || c > 126) continue;
            clean[n++] = (char)c;
        }
    }
    while (n > 0 && clean[n - 1] == ' ') n--;
    clean[n] = 0;
    size_t start = 0;
    while (start < n && clean[start] == ' ') start++;
    if (start > 0) memmove(clean, clean + start, n - start + 1);
    Device* d = &devs[slot];
    copy_vis(d->name, sizeof(d->name), clean);
    d->named = d->name[0] ? 1 : 0;
    if (d->named) d->fresh = 0;
    else d->alarm = 0;
    dirty = true;
    bump();
}

void scanner_set_alarm(int slot, bool on) {
    if (slot < 0 || slot >= MAX_DEVICES || !devs[slot].used || !devs[slot].named) return;
    devs[slot].alarm = on ? 1 : 0;
    dirty = true;
    bump();
}

bool scanner_poll_event(PresenceEvent* out) {
    if (!out || ev_t == ev_h) return false;
    *out = evq[ev_t];
    ev_t = (ev_t + 1) % 8;
    return true;
}
