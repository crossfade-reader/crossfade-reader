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
// SIM_INTERNAL_FREE=<bytes> (7a-15): internal RAM reports that much free (its largest block and ESP.getFreeHeap()
// too), as beside Wi-Fi and the earbud link on the device; PSRAM stays as it is. Unset: 6 MB of everything.
inline size_t simInternalFree() {
  static const size_t v = [] {
    const char* e = getenv("SIM_INTERNAL_FREE");
    return e && *e ? static_cast<size_t>(strtoul(e, nullptr, 10)) : static_cast<size_t>(6u << 20);
  }();
  return v;
}
inline size_t heap_caps_get_free_size(uint32_t caps) {
  return (caps & MALLOC_CAP_INTERNAL) ? simInternalFree() : 6u << 20;
}
inline size_t heap_caps_get_total_size(uint32_t) { return 8u << 20; }
inline size_t heap_caps_get_minimum_free_size(uint32_t) { return 5u << 20; }
inline size_t heap_caps_get_largest_free_block(uint32_t caps) {
  return (caps & MALLOC_CAP_INTERNAL) && simInternalFree() < (4u << 20) ? simInternalFree() * 2 / 3 : 4u << 20;
}
inline uint32_t esp_get_free_heap_size() { return 6u << 20; }
inline uint32_t esp_get_minimum_free_heap_size() { return 5u << 20; }
inline uint32_t esp_get_free_internal_heap_size() { return 6u << 20; }
