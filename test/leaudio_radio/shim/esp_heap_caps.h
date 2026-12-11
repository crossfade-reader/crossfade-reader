// Host stand-in for esp_heap_caps.h (PSRAM allocations become plain calloc).
#pragma once
#include <stdlib.h>
#define MALLOC_CAP_SPIRAM 1
#define MALLOC_CAP_8BIT 2
#define MALLOC_CAP_INTERNAL 4
static inline void *heap_caps_calloc(size_t n, size_t size, unsigned) { return calloc(n, size); }
