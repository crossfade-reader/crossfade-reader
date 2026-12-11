#pragma once

#include <cstddef>
#include <cstdlib>

#define MALLOC_CAP_SPIRAM 1
#define MALLOC_CAP_8BIT 2
#define MALLOC_CAP_INTERNAL 4
inline void* heap_caps_malloc(const size_t n, int) { return std::malloc(n); }
// c.9.7: the player's route trace prints the internal RAM; the host has no such figure.
inline size_t heap_caps_get_free_size(int) { return 0; }
inline size_t heap_caps_get_largest_free_block(int) { return 0; }
