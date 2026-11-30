#pragma once

#include <stdint.h>

// META RADAR PRESENCE — constantes, paleta y tablas estaticas.
// Toda la RAM de trabajo vive en estos tamanos fijos: no hay PSRAM.

#define APP_NAME    "META RADAR PRESENCE"
#define APP_VERSION "1.0.21"

constexpr uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b) {
    return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

constexpr uint16_t COL_BG     = rgb565(0x03, 0x08, 0x06);
constexpr uint16_t COL_CARD   = rgb565(0x0B, 0x16, 0x12);
constexpr uint16_t COL_TILE   = rgb565(0x06, 0x12, 0x0D);
constexpr uint16_t COL_SEL    = rgb565(0x0C, 0x2A, 0x1C);
constexpr uint16_t COL_BORDER = rgb565(0x1F, 0x3D, 0x2E);
constexpr uint16_t COL_EDGE   = rgb565(0x17, 0x34, 0x26);
constexpr uint16_t COL_ACCENT = rgb565(0x00, 0xFF, 0x9C);
constexpr uint16_t COL_TEXT   = rgb565(0xD8, 0xFF, 0xEA);
constexpr uint16_t COL_MUTED  = rgb565(0x5E, 0x9E, 0x7C);
constexpr uint16_t COL_HOME   = rgb565(0x00, 0xE6, 0x76);
constexpr uint16_t COL_NEW    = rgb565(0xFF, 0xAB, 0x00);
constexpr uint16_t COL_NEWBG  = rgb565(0x2A, 0x1C, 0x00);
constexpr uint16_t COL_WIFI   = rgb565(0x5D, 0xFF, 0xB0);

constexpr int MAX_DEVICES = 32;
constexpr int MAX_AP      = 12;

constexpr uint32_t SWEEP_GAP_MS = 3000;
constexpr uint32_t SWEEP_COLLECT_MS = 2000;
constexpr uint32_t SWEEP_CONFIRM_MS = 2000;
constexpr uint32_t QUIET_PERSON_MS = 60UL * 1000UL;
constexpr uint32_t QUIET_OTHER_MS = 90UL * 1000UL;
constexpr uint32_t NEW_HOLD_MS = 2UL * 3600UL * 1000UL;
constexpr int      ARP_BATCH   = 8;
constexpr uint32_t POPUP_MS    = 6000;
constexpr uint32_t REST_INFO_MS = 6000;

constexpr uint8_t BRIGHT_NORMAL = 180;
constexpr uint8_t BRIGHT_ALERT  = 150;
constexpr uint8_t BRIGHT_QR     = 90;
constexpr uint8_t SOUND_VOL     = 120;

constexpr int ALIAS_LEN = 18;
constexpr int NET_ALIAS = 16;
constexpr int MAC_MAX   = 18;
constexpr int IP_MAX    = 16;
constexpr int SSID_MAX  = 33;
constexpr int PASS_MAX  = 65;
constexpr int TOPIC_MAX = 32;

enum Screen : uint8_t {
    SCR_WIFI_LIST = 0,
    SCR_WIFI_PASS,
    SCR_WIFI_JOIN,
    SCR_NET_NAME,
    SCR_MENU,
    SCR_DEVICES,
    SCR_RENAME,
    SCR_ALERTS,
    SCR_REMOTE,
    SCR_LOG,
    SCR_REST_INFO,
    SCR_REST,
    SCR_HELP,
};

enum LogKind : uint8_t {
    LOG_IN  = 1,
    LOG_OUT = 2,
};

constexpr int MAX_LOG = 50;

struct LogLine {
    uint32_t epoch;
    uint8_t kind;
    uint8_t fresh;
    char text[ALIAS_LEN + 2];
    char mac[MAC_MAX];
};

struct Device {
    char mac[MAC_MAX];
    char ip[IP_MAX];
    char name[ALIAS_LEN + 1];
    char guess[16];
    uint8_t home;
    uint8_t named;
    uint8_t used;
    uint8_t known;
    uint8_t fresh;
    uint8_t alarm;
    uint8_t was_away;
    uint8_t misses;
    uint16_t seen_sweep;
    uint32_t last_ms;
    uint32_t new_ms;
    uint32_t arrive_ms;
};

struct StoredDev {
    char mac[MAC_MAX];
    char ip[IP_MAX];
    char name[ALIAS_LEN + 1];
    char guess[16];
    uint8_t alarm;
};

constexpr int MAX_SAVED_NETS = 5;
constexpr int MAX_NET_NAMES  = 8;

struct ApInfo {
    char ssid[SSID_MAX];
    int8_t rssi;
    uint8_t open;
    uint8_t saved;
};

struct SavedNet {
    char ssid[SSID_MAX];
    char pass[PASS_MAX];
};

struct NetName {
    char ssid[SSID_MAX];
    char alias[NET_ALIAS + 1];
};

struct AppConfig {
    char ssid[SSID_MAX];
    char pass[PASS_MAX];
    SavedNet nets[MAX_SAVED_NETS];
    uint8_t net_count;
    NetName names[MAX_NET_NAMES];
    uint8_t name_count;
    char topic[TOPIC_MAX + 1];
    uint8_t remote_on;
    uint8_t alerts_on;
    uint8_t sound_enabled;
};

struct PresenceEvent {
    char name[ALIAS_LEN + 1];
    char mac[MAC_MAX];
    char ip[IP_MAX];
    uint8_t arrived;
    uint8_t fresh;
    uint8_t named;
    uint8_t alarm;
};

struct KeyIn {
    bool enter, del, tab, esc;
    bool up, down, left, right, space;
    bool letter[26];
    char text[8];
    int text_n;
};
