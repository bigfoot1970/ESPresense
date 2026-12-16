#pragma once
#include <cstdarg>
#include <cstdio>
#define ESPHOME_LOG_LEVEL_DEBUG 5
namespace esphome {
inline void esp_log_printf_(int, const char *tag, int, const char *fmt, ...) {
    va_list a;
    va_start(a, fmt);
    printf("D %s: ", tag);
    vprintf(fmt, a);
    printf("\n");
    va_end(a);
}
}  // namespace esphome
