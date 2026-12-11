#pragma once
// Host stub: one flat heap, no internal/PSRAM split.
#include <cstddef>
#include <cstdint>
#include <cstdlib>

#define MALLOC_CAP_DEFAULT 0
#define MALLOC_CAP_INTERNAL 1
#define MALLOC_CAP_SPIRAM 2
#define MALLOC_CAP_8BIT 4
#define MALLOC_CAP_32BIT 8
#define MALLOC_CAP_DMA 16
#define MALLOC_CAP_IRAM_8BIT 32

inline void* heap_caps_malloc(size_t n, uint32_t) { return malloc(n); }
inline void* heap_caps_calloc(size_t c, size_t n, uint32_t) { return calloc(c, n); }
inline void* heap_caps_realloc(void* p, size_t n, uint32_t) { return realloc(p, n); }
inline void heap_caps_free(void* p) { free(p); }
inline size_t heap_caps_get_free_size(uint32_t) { return 6u << 20; }
inline size_t heap_caps_get_total_size(uint32_t) { return 8u << 20; }
inline size_t heap_caps_get_minimum_free_size(uint32_t) { return 5u << 20; }
inline size_t heap_caps_get_largest_free_block(uint32_t) { return 4u << 20; }
inline uint32_t esp_get_free_heap_size() { return 6u << 20; }
inline uint32_t esp_get_minimum_free_heap_size() { return 5u << 20; }
inline uint32_t esp_get_free_internal_heap_size() { return 6u << 20; }
