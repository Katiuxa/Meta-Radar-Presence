#include <M5Cardputer.h>
#include <WiFi.h>

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "config.h"
#include "notifier.h"
#include "scanner.h"
#include "storage.h"
#include "ui.h"
#include "web.h"

static AppConfig cfg;
static Screen screen = SCR_WIFI_LIST;
static Screen rest_back = SCR_MENU;
static Screen rename_back = SCR_DEVICES;
static char cur_net[SSID_MAX];

static int menu_idx = 0;
static int ap_sel = 0;
static int dev_sel = 0;
static int alert_sel = 0;
static int log_sel = 0;
static bool log_new = false;
static bool log_confirm = false;
static int help_page = 0;
static int rename_slot = -1;
static bool pass_show = false;
static bool had_wifi = false;
static bool quiet_join = false;
static bool auto_join = false;
static uint32_t fail_at = 0;
static uint32_t joined_at = 0;
static uint32_t rest_at = 0;

static char edit[PASS_MAX];
static int edit_len = 0;
static char pending_ssid[SSID_MAX];
static uint8_t pending_open = 0;
static char name_ssid[SSID_MAX];

static Popup popup;
static uint32_t siren_at = 0;

static uint32_t remote_t0 = 0;
static char remote_msg[24];
static uint32_t remote_msg_until = 0;
static bool online_sent = false;

static uint32_t save_at = 0;
static bool cfg_dirty = false;

static uint8_t bright_now = 255;

static void bright(uint8_t v) {
    if (v == bright_now) return;
    bright_now = v;
    M5Cardputer.Display.setBrightness(v);
}

static void mark_save(uint32_t delay_ms) {
    uint32_t at = millis() + delay_ms;
    if (!save_at || (int32_t)(at - save_at) > 0) save_at = at;
}

static void edit_set(const char* s) {
    snprintf(edit, sizeof(edit), "%s", s ? s : "");
    edit_len = (int)strlen(edit);
}

static void edit_add(char c, int max_len) {
    if (edit_len >= max_len || edit_len + 1 >= (int)sizeof(edit)) return;
    edit[edit_len++] = c;
    edit[edit_len] = 0;
}

static void edit_bs() {
    if (edit_len <= 0) return;
    edit[--edit_len] = 0;
}

struct Step {
    uint16_t hz;
    uint16_t ms;
};
static Step steps[10];
static int step_n = 0;
static int step_i = 0;
static uint32_t step_at = 0;

static void sound_stop() {
    step_n = 0;
    step_i = 0;
    step_at = 0;
    M5Cardputer.Speaker.stop();
}

static void sound_apply() {
    uint8_t v = cfg.sound_enabled ? SOUND_VOL : 0;
    M5Cardputer.Speaker.setVolume(v);
    M5Cardputer.Speaker.setAllChannelVolume(v);
    if (!cfg.sound_enabled) sound_stop();
}

static void sound_beeps() {
    if (!cfg.sound_enabled) return;
    step_n = 0;
    for (int i = 0; i < 5; ++i) {
        steps[step_n++] = {1760, 100};
        steps[step_n++] = {0, 60};
    }
    step_i = 0;
    step_at = 0;
}

static void sound_loop() {
    if (!cfg.sound_enabled || step_i >= step_n) return;
    if (step_at && (int32_t)(millis() - step_at) < 0) return;
    uint16_t hz = steps[step_i].hz;
    uint16_t ms = steps[step_i].ms;
    if (hz == 0) M5Cardputer.Speaker.stop();
    else M5Cardputer.Speaker.tone((float)hz, ms, 0, true);
    step_at = millis() + ms;
    step_i++;
}

static void toggle_sound() {
    cfg.sound_enabled = cfg.sound_enabled ? 0 : 1;
    sound_apply();
    if (cfg.sound_enabled && popup.up && popup.sticky) siren_at = millis();
    storage_save_config(&cfg);
}

static void save_devices() {
    if (!cur_net[0]) return;
    static StoredDev stored[MAX_DEVICES];
    int n = scanner_export(stored, MAX_DEVICES);
    storage_save_seen(stored, n);
}

static void activate_net(const char* ssid) {
    if (!ssid || !ssid[0] || strcmp(cur_net, ssid) == 0) return;
    if (cur_net[0]) save_devices();
    storage_use_net(ssid);
    scanner_reset();
    static StoredDev stored[MAX_DEVICES];
    int n = storage_load_seen(stored, MAX_DEVICES);
    scanner_import(stored, n);
    snprintf(cur_net, sizeof(cur_net), "%s", ssid);
    online_sent = false;
}

static const char* saved_pass(const char* ssid, bool* found) {
    *found = false;
    if (!ssid || !ssid[0]) return "";
    for (int i = 0; i < cfg.net_count; ++i) {
        if (strcmp(cfg.nets[i].ssid, ssid) == 0) {
            *found = true;
            return cfg.nets[i].pass;
        }
    }
    return "";
}

static void remember_wifi(const char* ssid, const char* pass) {
    if (!ssid || !ssid[0]) return;
    SavedNet tmp[MAX_SAVED_NETS];
    memset(tmp, 0, sizeof(tmp));
    snprintf(tmp[0].ssid, sizeof(tmp[0].ssid), "%s", ssid);
    snprintf(tmp[0].pass, sizeof(tmp[0].pass), "%s", pass ? pass : "");
    int n = 1;
    for (int i = 0; i < cfg.net_count && n < MAX_SAVED_NETS; ++i) {
        if (strcmp(cfg.nets[i].ssid, ssid) == 0) continue;
        tmp[n++] = cfg.nets[i];
    }
    memcpy(cfg.nets, tmp, sizeof(tmp));
    cfg.net_count = (uint8_t)n;
    snprintf(cfg.ssid, sizeof(cfg.ssid), "%s", tmp[0].ssid);
    snprintf(cfg.pass, sizeof(cfg.pass), "%s", tmp[0].pass);
    had_wifi = true;
    cfg_dirty = true;
    mark_save(4000);
}

static void set_net_alias(const char* ssid, const char* alias) {
    char clean[NET_ALIAS + 1];
    snprintf(clean, sizeof(clean), "%s", alias ? alias : "");
    int len = (int)strlen(clean);
    while (len > 0 && clean[len - 1] == ' ') clean[--len] = 0;
    int at = -1;
    for (int i = 0; i < cfg.name_count; ++i) {
        if (strcmp(cfg.names[i].ssid, ssid) == 0) at = i;
    }
    if (at >= 0) {
        for (int i = at; i + 1 < cfg.name_count; ++i) cfg.names[i] = cfg.names[i + 1];
        cfg.name_count--;
    }
    if (clean[0]) {
        if (cfg.name_count >= MAX_NET_NAMES) {
            for (int i = 0; i + 1 < cfg.name_count; ++i) cfg.names[i] = cfg.names[i + 1];
            cfg.name_count--;
        }
        NetName* nn = &cfg.names[cfg.name_count++];
        snprintf(nn->ssid, sizeof(nn->ssid), "%s", ssid);
        snprintf(nn->alias, sizeof(nn->alias), "%s", clean);
    }
    storage_save_config(&cfg);
}

static bool monitoring_screen() {
    return screen != SCR_WIFI_LIST && screen != SCR_WIFI_PASS && screen != SCR_WIFI_JOIN && screen != SCR_NET_NAME;
}

static void go_menu() {
    screen = SCR_MENU;
    log_confirm = false;
    scanner_monitor(true);
    bright(BRIGHT_NORMAL);
}

static void go_rest_info() {
    rest_back = screen == SCR_REMOTE ? SCR_REMOTE : SCR_MENU;
    rest_at = millis() + REST_INFO_MS;
    screen = SCR_REST_INFO;
}

static bool rest_quiet() {
    return rest_back == SCR_REMOTE;
}

static void enter_rest() {
    popup.up = 0;
    siren_at = 0;
    sound_stop();
    screen = SCR_REST;
    ui_rest();
    bright(0);
    M5Cardputer.Display.sleep();
}

static void wake_from_rest() {
    siren_at = 0;
    sound_stop();
    M5Cardputer.Display.wakeup();
    screen = rest_back;
    bright(BRIGHT_NORMAL);
}

static void open_wifi_list(bool keep_saved) {
    had_wifi = keep_saved && cfg.ssid[0];
    ap_sel = 0;
    fail_at = 0;
    scanner_monitor(false);
    scanner_start_ap_scan();
    screen = SCR_WIFI_LIST;
    bright(BRIGHT_NORMAL);
}

static void start_join() {
    scanner_connect(pending_ssid, edit);
    fail_at = 0;
    joined_at = 0;
    screen = SCR_WIFI_JOIN;
}

static void choose_ap() {
    const ApInfo* ap = scanner_ap(ap_sel);
    if (!ap) return;
    snprintf(pending_ssid, sizeof(pending_ssid), "%s", ap->ssid);
    pending_open = ap->open;
    bool known = false;
    const char* pw = saved_pass(ap->ssid, &known);
    auto_join = false;
    if (known || ap->open) {
        edit_set(known ? pw : "");
        start_join();
        return;
    }
    edit_set("");
    pass_show = false;
    screen = SCR_WIFI_PASS;
}

static KeyIn poll_keys() {
    KeyIn k;
    memset(&k, 0, sizeof(k));
    auto st = M5Cardputer.Keyboard.keysState();

    static bool pe = false, pd = false, pt = false, ps = false;
    static uint32_t del_since = 0;
    static uint32_t del_rep = 0;
    static char prev[12];
    static int pn = 0;

    if (st.del) {
        if (!pd) {
            k.del = true;
            del_since = millis();
            del_rep = millis();
        } else if (millis() - del_since > 380 && millis() - del_rep > 70) {
            k.del = true;
            del_rep = millis();
        }
    }
    pd = st.del;
    k.enter = st.enter && !pe;
    k.tab = st.tab && !pt;
    k.space = st.space && !ps;
    pe = st.enter;
    pt = st.tab;
    ps = st.space;

    char cur[12];
    int cn = 0;
    for (char c : st.word) {
        if (c == ' ') continue;
        if (cn < 11) cur[cn++] = c;
    }
    for (int i = 0; i < cn; ++i) {
        bool was = false;
        for (int j = 0; j < pn; ++j) {
            if (prev[j] == cur[i]) was = true;
        }
        if (was) continue;
        char c = cur[i];
        if (c == '`' || c == '~' || c == '\x1b') {
            k.esc = true;
            continue;
        }
        if (c == ';' || c == ':') k.up = true;
        else if (c == '.' || c == '>') k.down = true;
        else if (c == ',' || c == '<') k.left = true;
        else if (c == '/' || c == '?') k.right = true;
        if (k.text_n < 7) k.text[k.text_n++] = c;
        char low = c;
        if (low >= 'A' && low <= 'Z') low = (char)(low - 'A' + 'a');
        if (low >= 'a' && low <= 'z') k.letter[low - 'a'] = true;
    }
    memcpy(prev, cur, (size_t)cn);
    pn = cn;
    return k;
}

static bool name_char(char c) {
    if (c >= 'a' && c <= 'z') return true;
    if (c >= 'A' && c <= 'Z') return true;
    if (c >= '0' && c <= '9') return true;
    return c == '-' || c == '_';
}

static void type_into(const KeyIn& k, int max_len, bool any_char) {
    if (k.del) edit_bs();
    if (k.space) edit_add(' ', max_len);
    for (int i = 0; i < k.text_n; ++i) {
        char c = k.text[i];
        if (any_char ? (c >= 32 && c < 127) : name_char(c)) edit_add(c, max_len);
    }
}

static bool key(const KeyIn& k, char c) { return k.letter[c - 'a']; }

static uint8_t remote_mode(int* progress) {
    *progress = 0;
    if (!cfg.remote_on) return REMOTE_OFF;
    if (!scanner_connected() || WiFi.localIP()[0] == 0) return REMOTE_FAIL;
    char url[80];
    if (!web_public_url(url, sizeof(url))) return REMOTE_LINKING;
    return REMOTE_LIVE;
}

static void remote_link() {
    char body[80];
    const char* net = ui_net_label(cur_net);
    snprintf(body, sizeof(body), "Remote watch is on. Watching %s.", net[0] ? net : "the Wi-Fi");
    remote_t0 = millis();
    notifier_set(cfg.topic, true);
    notifier_link(body);
}

static void remote_toggle(bool on) {
    cfg.remote_on = on ? 1 : 0;
    web_set(cfg.remote_on != 0);
    remote_msg[0] = 0;
    storage_save_config(&cfg);
}

static void dismiss_popup() {
    popup.up = 0;
    siren_at = 0;
    sound_stop();
    if (screen == SCR_REST) {
        ui_rest();
        bright(0);
        M5Cardputer.Display.sleep();
    }
}

static bool global_keys(const KeyIn& k) {
    if (key(k, 'h')) {
        help_page = 0;
        screen = SCR_HELP;
    } else if (key(k, 'd') && screen != SCR_LOG) {
        log_sel = 0;
        log_new = false;
        log_confirm = false;
        screen = SCR_LOG;
    } else if (key(k, 'r')) {
        go_rest_info();
    } else if (key(k, 'w')) {
        open_wifi_list(true);
    } else if (key(k, 'm')) {
        toggle_sound();
    } else {
        return false;
    }
    return true;
}

static int wrap(int v, int n) { return n <= 0 ? 0 : (v % n + n) % n; }

static void handle_keys(const KeyIn& k) {
    bool any = k.enter || k.del || k.tab || k.esc || k.up || k.down || k.left || k.right || k.space || k.text_n;
    if (!any) return;

    if (popup.up) {
        if (k.enter) dismiss_popup();
        return;
    }

    if (screen == SCR_REST) {
        if (key(k, 'm')) toggle_sound();
        else wake_from_rest();
        return;
    }

    if (screen == SCR_REST_INFO) {
        if (k.esc) screen = rest_back;
        else if (k.enter) enter_rest();
        return;
    }

    if (screen == SCR_WIFI_LIST) {
        int n = scanner_ap_count();
        if (k.up) ap_sel = wrap(ap_sel - 1, n);
        if (k.down) ap_sel = wrap(ap_sel + 1, n);
        if (k.enter) choose_ap();
        if (key(k, 's')) {
            ap_sel = 0;
            scanner_start_ap_scan();
        }
        if (key(k, 'n') && !scanner_ap_busy() && scanner_ap(ap_sel)) {
            snprintf(name_ssid, sizeof(name_ssid), "%s", scanner_ap(ap_sel)->ssid);
            const char* alias = ui_net_label(name_ssid);
            edit_set(alias == name_ssid ? "" : alias);
            screen = SCR_NET_NAME;
        }
        if (k.esc && had_wifi) {
            scanner_abort_scan();
            snprintf(pending_ssid, sizeof(pending_ssid), "%s", cfg.ssid);
            edit_set(cfg.pass);
            scanner_connect(pending_ssid, edit);
            quiet_join = true;
            go_menu();
        }
        return;
    }

    if (screen == SCR_NET_NAME) {
        if (k.esc) {
            screen = SCR_WIFI_LIST;
            return;
        }
        if (k.enter) {
            set_net_alias(name_ssid, edit);
            screen = SCR_WIFI_LIST;
            return;
        }
        type_into(k, NET_ALIAS, false);
        return;
    }

    if (screen == SCR_WIFI_PASS) {
        if (k.tab) pass_show = !pass_show;
        if (k.esc) {
            screen = SCR_WIFI_LIST;
            return;
        }
        if (k.enter) {
            start_join();
            return;
        }
        type_into(k, PASS_MAX - 1, true);
        return;
    }

    if (screen == SCR_WIFI_JOIN) {
        if (k.esc) {
            scanner_cancel_join();
            open_wifi_list(cfg.ssid[0] != 0);
        }
        return;
    }

    if (screen == SCR_RENAME) {
        if (k.esc) {
            screen = rename_back;
            return;
        }
        if (k.enter) {
            scanner_rename(rename_slot, edit);
            save_devices();
            screen = rename_back;
            return;
        }
        type_into(k, ALIAS_LEN, false);
        return;
    }

    if (screen == SCR_LOG && log_confirm) {
        if (k.enter) {
            storage_log_clear();
            log_sel = 0;
            log_confirm = false;
        } else if (k.esc) {
            log_confirm = false;
        }
        return;
    }

    if (screen == SCR_MENU) {
        if (k.up || k.left) menu_idx = wrap(menu_idx - 1, MENU_COUNT);
        if (k.down || k.right) menu_idx = wrap(menu_idx + 1, MENU_COUNT);
        if (k.enter) {
            switch (menu_idx) {
                case MENU_DEVICES: dev_sel = 0; screen = SCR_DEVICES; break;
                case MENU_ALERTS: alert_sel = 0; screen = SCR_ALERTS; break;
                case MENU_REMOTE: screen = SCR_REMOTE; break;
                case MENU_LOG: log_sel = 0; log_new = false; screen = SCR_LOG; break;
                case MENU_SOUND: toggle_sound(); break;
                case MENU_REST: go_rest_info(); break;
                default: help_page = 0; screen = SCR_HELP; break;
            }
            return;
        }
        if (k.esc) {
            open_wifi_list(true);
            return;
        }
        if (key(k, 's')) {
            scanner_scan_now();
            return;
        }
        global_keys(k);
        return;
    }

    if (screen == SCR_DEVICES) {
        int n = scanner_view_count(VIEW_DEVICES);
        if (k.up) dev_sel = wrap(dev_sel - 1, n);
        if (k.down) dev_sel = wrap(dev_sel + 1, n);
        if (k.enter && n > 0) {
            rename_slot = scanner_view_slot(VIEW_DEVICES, dev_sel < n ? dev_sel : 0);
            const Device* d = scanner_device(rename_slot);
            if (d) {
                edit_set(d->name);
                rename_back = SCR_DEVICES;
                screen = SCR_RENAME;
            }
            return;
        }
        if (key(k, 's')) scanner_scan_now();
        if (k.esc) {
            go_menu();
            return;
        }
        global_keys(k);
        return;
    }

    if (screen == SCR_ALERTS) {
        int n = scanner_view_count(VIEW_NAMED);
        if (k.up) alert_sel = wrap(alert_sel - 1, n);
        if (k.down) alert_sel = wrap(alert_sel + 1, n);
        if (k.enter && n > 0) {
            int slot = scanner_view_slot(VIEW_NAMED, alert_sel < n ? alert_sel : 0);
            const Device* d = scanner_device(slot);
            if (d) scanner_set_alarm(slot, !d->alarm);
            return;
        }
        if (key(k, 'a')) {
            cfg.alerts_on = cfg.alerts_on ? 0 : 1;
            storage_save_config(&cfg);
            return;
        }
        if (k.esc) {
            go_menu();
            return;
        }
        global_keys(k);
        return;
    }

    if (screen == SCR_LOG) {
        int n = ui_log_count(log_new);
        if (k.up) log_sel = wrap(log_sel - 1, n);
        if (k.down) log_sel = wrap(log_sel + 1, n);
        if (key(k, 'n') || k.left || k.right) {
            log_new = !log_new;
            log_sel = 0;
            return;
        }
        if (key(k, 'd')) {
            log_new = false;
            log_sel = 0;
            return;
        }
        if (k.del) {
            log_confirm = true;
            return;
        }
        if (k.esc) {
            go_menu();
            return;
        }
        global_keys(k);
        return;
    }

    if (screen == SCR_REMOTE) {
        int prog = 0;
        uint8_t mode = remote_mode(&prog);
        if (k.esc) {
            go_menu();
            return;
        }
        if (k.enter) {
            remote_toggle(mode == REMOTE_OFF);
            return;
        }
        if ((k.del) && mode != REMOTE_OFF) {
            remote_toggle(false);
            return;
        }
        global_keys(k);
        return;
    }

    if (screen == SCR_HELP) {
        if (k.esc) {
            go_menu();
            return;
        }
        if ((k.left || k.up) && help_page > 0) help_page--;
        if ((k.right || k.down) && help_page < HELP_PAGES - 1) help_page++;
        if (k.enter) help_page = (help_page + 1) % HELP_PAGES;
        return;
    }
}

static void poll_join() {
    if (screen != SCR_WIFI_JOIN) return;
    int prog = 0;
    int st = scanner_join_poll(&prog);
    ui_wifi_join(pending_ssid, prog, st);
    if (st > 0) {
        if (!joined_at) joined_at = millis();
        if (millis() - joined_at > 350) {
            joined_at = 0;
            remember_wifi(pending_ssid, edit);
            activate_net(pending_ssid);
            auto_join = false;
            ui_menu_reset(menu_idx);
            go_menu();
        }
        return;
    }
    joined_at = 0;
    if (st < 0) {
        if (!fail_at) fail_at = millis();
        if (millis() - fail_at > 1400) {
            fail_at = 0;
            if (auto_join) {
                auto_join = false;
                open_wifi_list(true);
            } else {
                screen = SCR_WIFI_PASS;
            }
        }
    }
}

static void draw_screen() {
    if (screen != SCR_REST) {
        int prog = 0;
        bool qr = screen == SCR_REMOTE && remote_mode(&prog) == REMOTE_LIVE;
        bright(qr ? BRIGHT_QR : BRIGHT_NORMAL);
    }
    switch (screen) {
        case SCR_WIFI_LIST: ui_wifi_list(ap_sel, had_wifi); break;
        case SCR_WIFI_PASS: ui_wifi_pass(pending_ssid, edit, pass_show, pending_open); break;
        case SCR_WIFI_JOIN: break;
        case SCR_NET_NAME: ui_net_name(name_ssid, edit); break;
        case SCR_MENU: ui_menu(menu_idx, cfg.remote_on != 0); break;
        case SCR_DEVICES: ui_devices(dev_sel); break;
        case SCR_RENAME: ui_rename(rename_slot, edit); break;
        case SCR_ALERTS: ui_alerts(alert_sel); break;
        case SCR_LOG: ui_log(log_sel, log_new, log_confirm); break;
        case SCR_REMOTE: {
            int prog = 0;
            uint8_t mode = remote_mode(&prog);
            char url[80];
            url[0] = 0;
            if (mode == REMOTE_LIVE) web_public_url(url, sizeof(url));
            ui_remote(mode, prog, url, "");
            break;
        }
        case SCR_REST_INFO: {
            int32_t left = (int32_t)(rest_at - millis());
            if (left <= 0) {
                enter_rest();
            } else {
                ui_rest_info((int)((left + 999) / 1000), rest_quiet());
            }
            break;
        }
        case SCR_REST: break;
        case SCR_HELP: ui_help(help_page); break;
    }
    if (popup.up) ui_popup(&popup);
}

static void alert_push(const PresenceEvent& ev) {
    const char* net = ui_net_label(cur_net);
    if (!net[0]) net = "the Wi-Fi";
    char body[80];
    if (ev.fresh) {
        snprintf(body, sizeof(body), "NEW device on %s: %s", net, ev.name);
        notifier_push(body, "warning", true);
    } else if (ev.arrived) {
        snprintf(body, sizeof(body), "%s connected to %s", ev.name, net);
        notifier_push(body, "green_circle", true);
    } else {
        snprintf(body, sizeof(body), "%s disconnected from %s", ev.name, net);
        notifier_push(body, "red_circle", true);
    }
}

static void show_popup(const PresenceEvent& ev) {
    if (screen == SCR_REST && rest_quiet()) return;
    memset(&popup, 0, sizeof(popup));
    snprintf(popup.name, sizeof(popup.name), "%s", ev.name);
    snprintf(popup.mac, sizeof(popup.mac), "%s", ev.mac);
    snprintf(popup.ip, sizeof(popup.ip), "%s", ev.ip);
    time_t now = time(nullptr);
    popup.epoch = now > 1700000000 ? (uint32_t)now : 0;
    popup.arrived = ev.arrived;
    popup.fresh = ev.fresh;
    popup.sticky = ev.alarm ? 1 : 0;
    popup.until = millis() + (ev.alarm ? 0 : POPUP_MS);
    popup.up = 1;
    bool resting = screen == SCR_REST;
    if (resting) {
        M5Cardputer.Display.wakeup();
        bright(BRIGHT_ALERT);
    }
    if (popup.sticky || resting) sound_beeps();
    siren_at = popup.sticky ? millis() + 1500 : 0;
}

static void consume_events() {
    PresenceEvent ev;
    while (scanner_poll_event(&ev)) {
        storage_log_add(ev.arrived ? LOG_IN : LOG_OUT, ev.fresh, ev.name, ev.mac);
        mark_save(3000);
        if (!cfg.alerts_on) continue;
        show_popup(ev);
        alert_push(ev);
    }
}

static void popup_loop() {
    if (screen == SCR_REST) {
        if (!popup.up) return;
        if (!popup.sticky && (int32_t)(millis() - popup.until) >= 0) {
            dismiss_popup();
            return;
        }
        if (siren_at && cfg.sound_enabled && (int32_t)(millis() - siren_at) >= 0) {
            sound_beeps();
            siren_at = millis() + 1500;
        }
        return;
    }
    if (!popup.up) return;
    if (!popup.sticky && (int32_t)(millis() - popup.until) >= 0) {
        dismiss_popup();
        return;
    }
    if (siren_at && cfg.sound_enabled && (int32_t)(millis() - siren_at) >= 0) {
        sound_beeps();
        siren_at = millis() + 1500;
    }
}

void setup() {
    auto m5cfg = M5.config();
    m5cfg.fallback_board = m5::board_t::board_M5CardputerADV;
    m5cfg.internal_spk = true;
    m5cfg.internal_mic = false;
    m5cfg.internal_imu = false;
    m5cfg.internal_rtc = false;
    m5cfg.clear_display = true;
    M5Cardputer.begin(m5cfg, true);
    M5Cardputer.Display.setRotation(0);
    if (M5Cardputer.Display.width() < M5Cardputer.Display.height()) M5Cardputer.Display.setRotation(1);
    bright(BRIGHT_NORMAL);
    M5Cardputer.Speaker.setVolume(SOUND_VOL);
    M5Cardputer.Speaker.begin();

    ui_begin(&cfg);
    ui_splash(0);
    if (!ui_ready()) {
        M5Cardputer.Display.fillScreen(COL_BG);
        M5Cardputer.Display.setCursor(8, 60);
        M5Cardputer.Display.println("No RAM for the screen");
    }
    uint32_t t0 = millis();

    storage_begin();
    storage_load_config(&cfg);
    sound_apply();
    scanner_begin();
    notifier_begin();
    notifier_set(cfg.topic, false);
    web_set(cfg.remote_on != 0);
    memset(&popup, 0, sizeof(popup));
    memset(cur_net, 0, sizeof(cur_net));

    const uint32_t intro_ms = 3200;
    while (millis() - t0 < intro_ms) {
        ui_splash((float)(millis() - t0) / (float)intro_ms);
        delay(16);
    }
    ui_splash(1);
    delay(250);

    if (cfg.ssid[0]) {
        snprintf(pending_ssid, sizeof(pending_ssid), "%s", cfg.ssid);
        edit_set(cfg.pass);
        had_wifi = true;
        auto_join = true;
        start_join();
    } else {
        open_wifi_list(false);
    }
    Serial.println("META RADAR PRESENCE ready");
}

void loop() {
    M5Cardputer.update();
    if (!ui_ready()) {
        delay(200);
        return;
    }
    KeyIn keys = poll_keys();
    handle_keys(keys);

    if (screen == SCR_WIFI_LIST && !scanner_ap_busy()) {
        static int ap_seen = -1;
        int epoch = scanner_ap_epoch();
        if (epoch != ap_seen) {
            scanner_apply_saved(cfg.nets, cfg.net_count);
            ap_seen = epoch;
        }
    }
    if (quiet_join && screen != SCR_WIFI_JOIN) {
        int st = scanner_join_poll(nullptr);
        if (st != 0) quiet_join = false;
    }
    if (monitoring_screen()) scanner_monitor(true);
    scanner_loop();
    notifier_allow(scanner_allow_http());
    web_loop();
    if (cfg.remote_on && !online_sent && cur_net[0] && scanner_allow_http() && notifier_link_state() == LINK_IDLE) {
        char body[80];
        snprintf(body, sizeof(body), "Radar back online. Watching %s.", ui_net_label(cur_net));
        notifier_push(body, "satellite", false);
        online_sent = true;
    }
    sound_loop();
    if (scanner_take_dirty()) save_devices();
    consume_events();
    popup_loop();

    if (save_at && (int32_t)(millis() - save_at) >= 0 && !scanner_ap_busy() && screen != SCR_WIFI_JOIN) {
        if (cfg_dirty) storage_save_config(&cfg);
        storage_log_flush();
        cfg_dirty = false;
        save_at = 0;
    }

    poll_join();
    static uint32_t drawn_at = 0;
    ui_hold(popup.up && screen != SCR_WIFI_JOIN);
    if (screen == SCR_REST) {
        if (popup.up) {
            if (millis() - drawn_at >= 33) {
                drawn_at = millis();
                ui_rest();
                ui_popup(&popup);
            }
            delay(1);
        } else {
            delay(20);
        }
        return;
    }
    if (screen != SCR_WIFI_JOIN && millis() - drawn_at >= 33) {
        drawn_at = millis();
        draw_screen();
    }
    delay(1);
}
