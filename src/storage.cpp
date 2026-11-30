#include "storage.h"

#define ARDUINOJSON_ENABLE_STD_STRING 0
#define ARDUINOJSON_ENABLE_ARDUINO_STRING 0
#include <ArduinoJson.h>

#include <M5Cardputer.h>
#include <Preferences.h>
#include <SD.h>
#include <SPI.h>

#include <stdio.h>
#include <string.h>
#include <time.h>

static const int kSck = 40;
static const int kMiso = 39;
static const int kMosi = 14;
static const int kCs = 12;

static const char* kDir = "/metaradar";
static const char* kCfgPath = "/metaradar/config.json";
static bool sd_ok = false;
static char io_buf[5120];
static StaticJsonDocument<6144> json_doc;

static char net_key[9] = "";
static char net_dir[24] = "";
static char seen_path[40] = "";
static char log_path[40] = "";
static char seen_nvs[12] = "";
static char log_nvs[12] = "";

static void copy_str(char* dst, size_t n, const char* src) {
    if (!src) src = "";
    snprintf(dst, n, "%s", src);
}

static bool read_sd(const char* path) {
    if (!sd_ok || !SD.exists(path)) return false;
    File f = SD.open(path, FILE_READ);
    if (!f) return false;
    size_t n = f.read((uint8_t*)io_buf, sizeof(io_buf) - 1);
    f.close();
    io_buf[n] = 0;
    return n > 0;
}

static bool write_sd(const char* path, const char* dir) {
    if (!sd_ok) return false;
    if (!SD.exists(kDir)) SD.mkdir(kDir);
    if (dir && dir[0] && !SD.exists(dir)) SD.mkdir(dir);
    File f = SD.open(path, FILE_WRITE);
    if (!f) return false;
    size_t len = strlen(io_buf);
    size_t w = f.write((const uint8_t*)io_buf, len);
    f.close();
    return w == len;
}

static bool read_nvs(const char* key) {
    Preferences p;
    if (!p.begin("metaradar", true)) return false;
    size_t n = p.getBytes(key, io_buf, sizeof(io_buf) - 1);
    p.end();
    if (n == 0) return false;
    io_buf[n] = 0;
    return true;
}

static bool write_nvs(const char* key) {
    size_t n = strlen(io_buf);
    if (n == 0 || n >= sizeof(io_buf)) return false;
    Preferences p;
    if (!p.begin("metaradar", false)) return false;
    size_t w = p.putBytes(key, io_buf, n);
    p.end();
    return w == n;
}

static void erase_nvs(const char* key) {
    Preferences p;
    if (!p.begin("metaradar", false)) return;
    p.remove(key);
    p.end();
}

static bool parse_config(AppConfig* cfg) {
    json_doc.clear();
    if (deserializeJson(json_doc, io_buf)) return false;
    copy_str(cfg->ssid, sizeof(cfg->ssid), json_doc["ssid"] | "");
    copy_str(cfg->pass, sizeof(cfg->pass), json_doc["pass"] | "");
    copy_str(cfg->topic, sizeof(cfg->topic), json_doc["topic"] | "");
    cfg->remote_on = (uint8_t)((int)(json_doc["remote"] | 0) ? 1 : 0);
    cfg->alerts_on = (uint8_t)((int)(json_doc["alerts"] | 1) ? 1 : 0);
    cfg->sound_enabled = (uint8_t)((int)(json_doc["sound_enabled"] | 1) ? 1 : 0);
    cfg->net_count = 0;
    for (JsonObject o : json_doc["nets"].as<JsonArray>()) {
        if (cfg->net_count >= MAX_SAVED_NETS) break;
        const char* ssid = o["ssid"] | "";
        if (!ssid[0]) continue;
        SavedNet* net = &cfg->nets[cfg->net_count++];
        copy_str(net->ssid, sizeof(net->ssid), ssid);
        copy_str(net->pass, sizeof(net->pass), o["pass"] | "");
    }
    if (cfg->net_count == 0 && cfg->ssid[0]) {
        copy_str(cfg->nets[0].ssid, sizeof(cfg->nets[0].ssid), cfg->ssid);
        copy_str(cfg->nets[0].pass, sizeof(cfg->nets[0].pass), cfg->pass);
        cfg->net_count = 1;
    }
    cfg->name_count = 0;
    for (JsonObject o : json_doc["names"].as<JsonArray>()) {
        if (cfg->name_count >= MAX_NET_NAMES) break;
        const char* ssid = o["ssid"] | "";
        const char* alias = o["name"] | "";
        if (!ssid[0] || !alias[0]) continue;
        NetName* nn = &cfg->names[cfg->name_count++];
        copy_str(nn->ssid, sizeof(nn->ssid), ssid);
        copy_str(nn->alias, sizeof(nn->alias), alias);
    }
    return true;
}

static void fill_config_json(const AppConfig* cfg) {
    json_doc.clear();
    json_doc["ssid"] = cfg->ssid;
    json_doc["pass"] = cfg->pass;
    json_doc["topic"] = cfg->topic;
    json_doc["remote"] = cfg->remote_on ? 1 : 0;
    json_doc["alerts"] = cfg->alerts_on ? 1 : 0;
    json_doc["sound_enabled"] = cfg->sound_enabled ? 1 : 0;
    JsonArray arr = json_doc.createNestedArray("nets");
    for (int i = 0; i < cfg->net_count && i < MAX_SAVED_NETS; ++i) {
        if (!cfg->nets[i].ssid[0]) continue;
        JsonObject o = arr.createNestedObject();
        o["ssid"] = cfg->nets[i].ssid;
        o["pass"] = cfg->nets[i].pass;
    }
    JsonArray names = json_doc.createNestedArray("names");
    for (int i = 0; i < cfg->name_count && i < MAX_NET_NAMES; ++i) {
        if (!cfg->names[i].ssid[0] || !cfg->names[i].alias[0]) continue;
        JsonObject o = names.createNestedObject();
        o["ssid"] = cfg->names[i].ssid;
        o["name"] = cfg->names[i].alias;
    }
}

void storage_begin() {
    SPI.begin(kSck, kMiso, kMosi, kCs);
    sd_ok = SD.begin(kCs, SPI, 4000000);
    Serial.printf("META RADAR sd=%d\n", sd_ok ? 1 : 0);
}

bool storage_sd_ok() { return sd_ok; }

bool storage_load_config(AppConfig* cfg) {
    memset(cfg, 0, sizeof(*cfg));
    cfg->sound_enabled = 1;
    cfg->alerts_on = 1;
    bool ok = false;
    if (read_sd(kCfgPath)) ok = parse_config(cfg);
    if (!ok && read_nvs("cfg")) ok = parse_config(cfg);
    return ok;
}

bool storage_save_config(const AppConfig* cfg) {
    fill_config_json(cfg);
    size_t n = serializeJson(json_doc, io_buf, sizeof(io_buf));
    if (n == 0 || json_doc.overflowed()) return false;
    io_buf[n] = 0;
    bool sd = write_sd(kCfgPath, nullptr);
    bool nvs = write_nvs("cfg");
    return sd || nvs;
}

static void copy_field(char* dst, size_t n, const char* src) {
    size_t i = 0;
    if (!src) src = "";
    while (src[i] && i + 1 < n) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = 0;
}

static int parse_seen(StoredDev* out, int max) {
    int n = 0;
    char* p = io_buf;
    while (*p && n < max) {
        char* eol = strchr(p, '\n');
        if (eol) *eol = 0;
        char* f[5] = {p, nullptr, nullptr, nullptr, nullptr};
        int k = 1;
        for (char* c = p; *c && k < 5; ++c) {
            if (*c != ',') continue;
            *c = 0;
            f[k++] = c + 1;
        }
        if (k >= 4 && f[0][0]) {
            StoredDev* d = &out[n++];
            copy_field(d->mac, sizeof(d->mac), f[0]);
            copy_field(d->ip, sizeof(d->ip), f[1]);
            copy_field(d->guess, sizeof(d->guess), f[2]);
            copy_field(d->name, sizeof(d->name), f[3]);
            d->alarm = (k >= 5 && f[4][0] == '1') ? 1 : 0;
        }
        if (!eol) break;
        p = eol + 1;
    }
    return n;
}

int storage_load_seen(StoredDev* out, int max) {
    if (!out || max <= 0 || !net_key[0]) return 0;
    memset(out, 0, sizeof(StoredDev) * (size_t)max);
    if (read_sd(seen_path) || read_nvs(seen_nvs)) return parse_seen(out, max);
    return 0;
}

bool storage_save_seen(const StoredDev* in, int count) {
    if (!net_key[0]) return false;
    if (!in || count < 0) count = 0;
    if (count > MAX_DEVICES) count = MAX_DEVICES;
    size_t used = 0;
    io_buf[0] = 0;
    for (int i = 0; i < count; ++i) {
        if (!in[i].mac[0]) continue;
        char line[96];
        snprintf(line, sizeof(line), "%s,%s,%s,%s,%d\n", in[i].mac, in[i].ip, in[i].guess, in[i].name,
                 in[i].alarm ? 1 : 0);
        size_t len = strlen(line);
        if (used + len >= sizeof(io_buf)) break;
        memcpy(io_buf + used, line, len);
        used += len;
        io_buf[used] = 0;
    }
    if (used == 0) return false;
    bool sd = write_sd(seen_path, net_dir);
    bool nvs = sd ? true : write_nvs(seen_nvs);
    return sd || nvs;
}

static LogLine diary[MAX_LOG];
static int diary_n = 0;
static bool diary_dirty = false;

static void diary_parse() {
    json_doc.clear();
    if (deserializeJson(json_doc, io_buf)) return;
    diary_n = 0;
    for (JsonObject o : json_doc["log"].as<JsonArray>()) {
        if (diary_n >= MAX_LOG) break;
        const char* text = o["n"] | "";
        if (!text[0]) continue;
        LogLine* L = &diary[diary_n++];
        memset(L, 0, sizeof(*L));
        L->epoch = (uint32_t)(o["t"] | 0);
        L->kind = (uint8_t)(int)(o["k"] | 0);
        L->fresh = (uint8_t)(int)(o["f"] | 0);
        copy_str(L->text, sizeof(L->text), text);
        copy_str(L->mac, sizeof(L->mac), o["m"] | "");
    }
}

static uint32_t fnv(const char* s) {
    uint32_t h = 2166136261u;
    for (; s && *s; ++s) {
        h ^= (uint8_t)*s;
        h *= 16777619u;
    }
    return h;
}

void storage_use_net(const char* ssid) {
    storage_log_flush();
    snprintf(net_key, sizeof(net_key), "%08lx", (unsigned long)fnv(ssid));
    snprintf(net_dir, sizeof(net_dir), "%s/n_%s", kDir, net_key);
    snprintf(seen_path, sizeof(seen_path), "%s/seen.txt", net_dir);
    snprintf(log_path, sizeof(log_path), "%s/log.json", net_dir);
    snprintf(seen_nvs, sizeof(seen_nvs), "s%s", net_key);
    snprintf(log_nvs, sizeof(log_nvs), "l%s", net_key);
    diary_n = 0;
    diary_dirty = false;
    if (read_sd(log_path) || read_nvs(log_nvs)) diary_parse();
}

void storage_log_add(uint8_t kind, bool fresh, const char* text, const char* mac) {
    if (!text || !text[0]) return;
    if (mac && mac[0]) {
        for (int i = diary_n - 1; i >= 0; --i) {
            if (!diary[i].mac[0] || strcmp(diary[i].mac, mac) != 0) continue;
            if (diary[i].kind == kind) return;
            break;
        }
    }
    if (diary_n >= MAX_LOG) {
        memmove(&diary[0], &diary[1], sizeof(LogLine) * (MAX_LOG - 1));
        diary_n = MAX_LOG - 1;
    }
    LogLine* L = &diary[diary_n++];
    memset(L, 0, sizeof(*L));
    time_t now = time(nullptr);
    L->epoch = (now > 1700000000) ? (uint32_t)now : 0;
    L->kind = kind;
    L->fresh = fresh ? 1 : 0;
    copy_str(L->text, sizeof(L->text), text);
    copy_str(L->mac, sizeof(L->mac), mac ? mac : "");
    diary_dirty = true;
}

void storage_log_clear() {
    diary_n = 0;
    diary_dirty = false;
    if (sd_ok && log_path[0] && SD.exists(log_path)) SD.remove(log_path);
    if (log_nvs[0]) erase_nvs(log_nvs);
}

bool storage_log_flush() {
    if (!diary_dirty || !net_key[0]) return true;
    json_doc.clear();
    JsonArray arr = json_doc.createNestedArray("log");
    for (int i = 0; i < diary_n; ++i) {
        JsonObject o = arr.createNestedObject();
        o["t"] = diary[i].epoch;
        o["k"] = diary[i].kind;
        if (diary[i].fresh) o["f"] = 1;
        o["n"] = diary[i].text;
        if (diary[i].mac[0]) o["m"] = diary[i].mac;
    }
    if (json_doc.overflowed()) return false;
    size_t n = serializeJson(json_doc, io_buf, sizeof(io_buf));
    if (n == 0) return false;
    io_buf[n] = 0;
    bool sd = write_sd(log_path, net_dir);
    bool nvs = sd ? true : write_nvs(log_nvs);
    if (sd || nvs) diary_dirty = false;
    return sd || nvs;
}

int storage_log_count() { return diary_n; }

const LogLine* storage_log_at(int index) {
    if (index < 0 || index >= diary_n) return nullptr;
    return &diary[diary_n - 1 - index];
}
