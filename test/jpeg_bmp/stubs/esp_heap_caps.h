#pragma once
#include <cstddef>

#define MALLOC_CAP_SPIRAM 1
#define MALLOC_CAP_INTERNAL 2
inline size_t heap_caps_get_free_size(int) { return 8u << 20; }
