#pragma once
// ESPHome port of ESPresense's util.h: the native helpers the fingerprint code uses.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

inline unsigned long millis() { return (unsigned long)(esp_timer_get_time() / 1000); }
inline unsigned long micros() { return (unsigned long)esp_timer_get_time(); }
inline uint32_t freeHeap() { return esp_get_free_heap_size(); }
inline uint32_t maxAllocHeap() { return heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT); }
uint64_t getNowMs();

// Same as the firmware: factory MAC bytes 3..5, little-endian. The node iBeacon's major/minor
// and the default room id come from it, so it must stay bit-identical to ESPresense.
inline uint32_t chipId() {
    uint8_t mac[6] = {0};
    esp_read_mac(mac, ESP_MAC_EFUSE_FACTORY);
    return (uint32_t)mac[3] | ((uint32_t)mac[4] << 8) | ((uint32_t)mac[5] << 16);
}
#define CHIPID chipId()

#define Sprintf(f, ...) ({ char* s = nullptr; std::string r; if (asprintf(&s, f, __VA_ARGS__) >= 0 && s) { r = s; free(s); } r; })

inline std::string toStr(int v) { return std::to_string(v); }
inline std::string toStr(long v) { return std::to_string(v); }
inline std::string toStr(unsigned v) { return std::to_string(v); }
inline std::string toStr(unsigned long v) { return std::to_string(v); }
inline std::string toStr(bool v) { return v ? "1" : "0"; }
inline std::string toStr(float v, int decimals = 2) { return Sprintf("%.*f", decimals, (double)v); }
inline std::string toStr(double v, int decimals = 2) { return Sprintf("%.*f", decimals, v); }
inline long toInt(const std::string& s) { return strtol(s.c_str(), nullptr, 10); }
inline float toFloat(const std::string& s) { return strtof(s.c_str(), nullptr); }
inline bool startsWith(const std::string& s, const char* p) { return s.compare(0, strlen(p), p) == 0; }
inline bool endsWith(const std::string& s, const char* p) { size_t n = strlen(p); return s.size() >= n && s.compare(s.size() - n, n, p) == 0; }

#define ESPR_TAG "espresense"
#define log_e(f, ...) ESP_LOGE(ESPR_TAG, f, ##__VA_ARGS__)
#define log_w(f, ...) ESP_LOGW(ESPR_TAG, f, ##__VA_ARGS__)
#define log_i(f, ...) ESP_LOGI(ESPR_TAG, f, ##__VA_ARGS__)
#define log_d(f, ...) ESP_LOGD(ESPR_TAG, f, ##__VA_ARGS__)
