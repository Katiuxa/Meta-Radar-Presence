#pragma once

#include "config.h"

// microSD (/metaradar/) y, si no hay tarjeta, respaldo en NVS.
// Cada red Wi-Fi tiene su propia lista de dispositivos y su propio log.

void storage_begin();
bool storage_sd_ok();

bool storage_load_config(AppConfig* cfg);
bool storage_save_config(const AppConfig* cfg);

void storage_use_net(const char* ssid);

int  storage_load_seen(StoredDev* out, int max);
bool storage_save_seen(const StoredDev* in, int count);

void storage_log_add(uint8_t kind, bool fresh, const char* text, const char* mac);
void storage_log_clear();
bool storage_log_flush();
int  storage_log_count();
const LogLine* storage_log_at(int index);
