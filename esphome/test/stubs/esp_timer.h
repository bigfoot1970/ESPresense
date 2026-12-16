#pragma once
#include <cstdint>
// Test clock, in microseconds; tests move it forward.
inline int64_t &fakeNowUs() { static int64_t t = 1000000; return t; }
inline int64_t esp_timer_get_time() { return fakeNowUs(); }
