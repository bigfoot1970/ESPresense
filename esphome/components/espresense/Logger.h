#pragma once
// ESPHome port: the firmware's Log (serial + TCP) becomes ESPHome's logger, tag "espresense".
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>

#include "esphome/core/log.h"

struct EsprLog {
    void printf(const char* fmt, ...) __attribute__((format(printf, 2, 3))) {
        char buf[192];
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(buf, sizeof buf, fmt, ap);
        va_end(ap);
        size_t n = strlen(buf);
        while (n && (buf[n - 1] == '\n' || buf[n - 1] == '\r')) buf[--n] = 0;
        esphome::esp_log_printf_(ESPHOME_LOG_LEVEL_DEBUG, "espresense", __LINE__, "%s", buf);
    }
    void println(const std::string& s) { esphome::esp_log_printf_(ESPHOME_LOG_LEVEL_DEBUG, "espresense", __LINE__, "%s", s.c_str()); }
    void println(const char* s) { esphome::esp_log_printf_(ESPHOME_LOG_LEVEL_DEBUG, "espresense", __LINE__, "%s", s); }
    void print(const std::string& s) { println(s); }
    void print(const char* s) { println(s); }
};
inline EsprLog Log;
