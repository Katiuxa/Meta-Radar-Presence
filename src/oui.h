#pragma once

#include <stdint.h>

// Vendor from the first three MAC bytes. Empty if unknown.
const char* oui_vendor(uint8_t a, uint8_t b, uint8_t c);
