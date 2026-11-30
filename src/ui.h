#pragma once

#include <stdint.h>

#include "config.h"

enum MenuId : uint8_t {
    MENU_DEVICES = 0,
    MENU_ALERTS,
    MENU_REMOTE,
    MENU_LOG,
    MENU_REST,
    MENU_SOUND,
    MENU_HELP,
    MENU_COUNT,
};

constexpr int HELP_PAGES = 9;

enum RemoteMode : uint8_t {
    REMOTE_OFF = 0,
    REMOTE_LINKING,
    REMOTE_FAIL,
    REMOTE_LIVE,
};

struct Popup {
    char name[ALIAS_LEN + 1];
    char mac[MAC_MAX];
    char ip[IP_MAX];
    uint32_t epoch;
    uint32_t until;
    uint8_t arrived;
    uint8_t fresh;
    uint8_t sticky;
    uint8_t up;
};

void ui_begin(const AppConfig* cfg);
void ui_hold(bool on);
bool ui_ready();
void ui_splash(float t);
void ui_menu_reset(int idx);
const char* ui_net_label(const char* ssid);

void ui_wifi_list(int sel, bool can_back);
void ui_wifi_pass(const char* ssid, const char* pass, bool show, bool open_net);
void ui_wifi_join(const char* ssid, int progress, int state);
void ui_net_name(const char* ssid, const char* edit);
void ui_menu(int idx, bool remote_on);
void ui_devices(int sel);
void ui_rename(int slot, const char* edit);
void ui_alerts(int sel);
int  ui_log_count(bool new_only);
void ui_log(int sel, bool new_only, bool confirm);
void ui_remote(uint8_t mode, int progress, const char* topic, const char* msg);
void ui_rest_info(int secs_left, bool from_remote);
void ui_rest();
void ui_help(int page);
void ui_popup(const Popup* p);
