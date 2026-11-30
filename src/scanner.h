#pragma once

#include <stddef.h>

#include "config.h"

enum ViewKind : uint8_t {
    VIEW_DEVICES = 0,
    VIEW_NAMED   = 1,
};

void scanner_begin();
void scanner_loop();

void scanner_connect(const char* ssid, const char* pass);
void scanner_cancel_join();
int  scanner_join_poll(int* progress);

void scanner_start_ap_scan();
bool scanner_ap_busy();
int  scanner_ap_count();
int  scanner_ap_epoch();
void scanner_apply_saved(const SavedNet* nets, int count);
const ApInfo* scanner_ap(int index);

void scanner_monitor(bool on);
void scanner_scan_now();
void scanner_abort_scan();
bool scanner_allow_http();
bool scanner_connected();
bool scanner_sweeping();
bool scanner_sweep_hint();
bool scanner_refreshing();
const char* scanner_ssid();
int  scanner_wifi_bars();
void scanner_clock(char* dst, size_t n);
bool scanner_sweep_hot();

void scanner_reset();
void scanner_import(const StoredDev* in, int count);
int  scanner_export(StoredDev* out, int max);
bool scanner_take_dirty();

int  scanner_home_count();
int  scanner_view_count(uint8_t kind);
int  scanner_view_slot(uint8_t kind, int visible);
const Device* scanner_device(int slot);
bool scanner_on_radar(const Device* d);
bool scanner_is_last(const Device* d);
const char* scanner_saved_name(const char* mac);
int  scanner_find(const char* mac);
void scanner_rename(int slot, const char* name);
void scanner_set_alarm(int slot, bool on);

bool scanner_poll_event(PresenceEvent* out);
