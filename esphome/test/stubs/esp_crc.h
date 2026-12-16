#pragma once
#include <cstdint>
// Same algorithm as the ESP ROM's esp_crc16_le (CRC-16/CCITT reflected, poly 0x8408).
inline uint16_t esp_crc16_le(uint16_t crc, const uint8_t *buf, uint32_t len) {
    crc = ~crc;
    for (uint32_t i = 0; i < len; i++) {
        crc ^= buf[i];
        for (int b = 0; b < 8; b++) crc = (crc & 1) ? (crc >> 1) ^ 0x8408 : crc >> 1;
    }
    return ~crc;
}
