#pragma once

#include <stdint.h>

// Remote watch: avisos push por http://ntfy.sh/<topic>, enviados en una tarea aparte.

enum LinkState : int8_t {
    LINK_IDLE = 0,
    LINK_BUSY = 1,
    LINK_OK   = 2,
    LINK_FAIL = -1,
};

void notifier_begin();
void notifier_set(const char* topic, bool enabled);
void notifier_allow(bool ok);
void notifier_push(const char* body, const char* tags, bool high);
void notifier_link(const char* body);
int8_t notifier_link_state();
void notifier_new_topic(char* dst, int n);
