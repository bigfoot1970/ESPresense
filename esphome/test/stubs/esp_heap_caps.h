#pragma once
#include <cstddef>
#define MALLOC_CAP_INTERNAL 0
#define MALLOC_CAP_8BIT 0
inline size_t heap_caps_get_largest_free_block(int) { return 100000; }
