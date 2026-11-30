#pragma once

#include <stddef.h>

// Phone page. The QR is a public https link opened by the radar, never a home IP.

void web_set(bool on);
void web_loop();
bool web_public_url(char* dst, size_t n);
