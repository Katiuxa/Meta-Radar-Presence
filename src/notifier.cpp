#include "notifier.h"

#include "config.h"

#include <WiFi.h>
#include <WiFiClient.h>
#include <esp_random.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <stdio.h>
#include <string.h>

struct Note {
    char body[80];
    char tags[24];
    uint8_t high;
    uint8_t hello;
    uint8_t used;
};

static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
static Note queue[6];
static char topic[TOPIC_MAX + 1];
static volatile bool enabled = false;
static volatile bool allowed = false;
static volatile int8_t link_state = LINK_IDLE;

static bool enqueue(const char* body, const char* tags, bool high, bool hello) {
    bool ok = false;
    portENTER_CRITICAL(&mux);
    int slot = -1;
    for (int i = 0; i < 6; ++i) {
        if (!queue[i].used) {
            slot = i;
            break;
        }
    }
    if (slot < 0 && !hello) {
        for (int i = 1; i < 6; ++i) queue[i - 1] = queue[i];
        slot = 5;
    }
    if (slot >= 0) {
        Note* n = &queue[slot];
        memset(n, 0, sizeof(*n));
        snprintf(n->body, sizeof(n->body), "%s", body ? body : "");
        snprintf(n->tags, sizeof(n->tags), "%s", tags ? tags : "");
        n->high = high ? 1 : 0;
        n->hello = hello ? 1 : 0;
        n->used = 1;
        ok = true;
    }
    portEXIT_CRITICAL(&mux);
    return ok;
}

static bool take(Note* out) {
    bool got = false;
    portENTER_CRITICAL(&mux);
    for (int i = 0; i < 6; ++i) {
        if (queue[i].used && queue[i].hello) {
            *out = queue[i];
            queue[i].used = 0;
            got = true;
            break;
        }
    }
    for (int i = 0; i < 6 && !got; ++i) {
        if (!queue[i].used) continue;
        *out = queue[i];
        queue[i].used = 0;
        got = true;
    }
    portEXIT_CRITICAL(&mux);
    return got;
}

static bool post(const Note* n, const char* to) {
    WiFiClient client;
    client.setTimeout(4);
    if (!client.connect("ntfy.sh", 80, 4000)) return false;
    int blen = (int)strlen(n->body);
    char head[360];
    int h = snprintf(head, sizeof(head),
                     "POST /%s HTTP/1.1\r\n"
                     "Host: ntfy.sh\r\n"
                     "Title: " APP_NAME "\r\n"
                     "Priority: %s\r\n",
                     to, n->high ? "high" : "default");
    if (n->tags[0]) h += snprintf(head + h, sizeof(head) - h, "Tags: %s\r\n", n->tags);
    snprintf(head + h, sizeof(head) - h,
             "Content-Type: text/plain; charset=utf-8\r\n"
             "Content-Length: %d\r\n"
             "Connection: close\r\n\r\n",
             blen);
    client.print(head);
    client.print(n->body);
    char status[16];
    int got = 0;
    uint32_t t0 = millis();
    while (client.connected() && got < 15 && (millis() - t0) < 5000) {
        while (client.available() && got < 15) status[got++] = (char)client.read();
        delay(5);
    }
    status[got] = 0;
    client.stop();
    return strstr(status, " 200") != nullptr;
}

static void task(void*) {
    Note n;
    uint32_t pause_until = 0;
    for (;;) {
        if (!allowed || (int32_t)(millis() - pause_until) < 0) {
            vTaskDelay(pdMS_TO_TICKS(200));
            continue;
        }
        if (!take(&n)) {
            vTaskDelay(pdMS_TO_TICKS(150));
            continue;
        }
        if (!enabled && !n.hello) continue;
        char to[TOPIC_MAX + 1];
        portENTER_CRITICAL(&mux);
        memcpy(to, topic, sizeof(to));
        portEXIT_CRITICAL(&mux);
        if (!to[0]) continue;
        bool ok = post(&n, to);
        if (n.hello) {
            link_state = ok ? LINK_OK : LINK_FAIL;
        } else if (!ok) {
            enqueue(n.body, n.tags, n.high, false);
            pause_until = millis() + 10000;
        }
    }
}

void notifier_begin() {
    xTaskCreatePinnedToCore(task, "ntfy", 6144, nullptr, 1, nullptr, 0);
}

void notifier_set(const char* t, bool on) {
    portENTER_CRITICAL(&mux);
    snprintf(topic, sizeof(topic), "%s", t ? t : "");
    portEXIT_CRITICAL(&mux);
    enabled = on && t && t[0];
}

void notifier_allow(bool ok) { allowed = ok; }

void notifier_push(const char* body, const char* tags, bool high) {
    if (!enabled || !body || !body[0]) return;
    enqueue(body, tags, high, false);
}

void notifier_link(const char* body) {
    portENTER_CRITICAL(&mux);
    for (int i = 0; i < 6; ++i) {
        if (queue[i].hello) queue[i].used = 0;
    }
    portEXIT_CRITICAL(&mux);
    link_state = LINK_BUSY;
    if (!enqueue(body, "satellite", false, true)) link_state = LINK_FAIL;
}

int8_t notifier_link_state() { return link_state; }

void notifier_new_topic(char* dst, int n) {
    static const char abc[] = "abcdefghijkmnpqrstuvwxyz23456789";
    if (!dst || n < 16) return;
    int k = snprintf(dst, n, "mrp-");
    for (int i = 0; i < 10 && k + 1 < n; ++i) dst[k++] = abc[esp_random() % 32];
    dst[k] = 0;
}
