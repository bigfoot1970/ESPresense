#pragma once
#include <cstdint>
#include <cstdlib>
inline uint32_t esp_get_free_heap_size() { return 100000; }
inline void esp_restart() { abort(); }
