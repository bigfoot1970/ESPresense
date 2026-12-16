#pragma once
#include <cstdint>
#define ESP_MAC_EFUSE_FACTORY 0
inline int esp_read_mac(uint8_t *m, int) { for (int i = 0; i < 6; i++) m[i] = 0x10 + i; return 0; }
