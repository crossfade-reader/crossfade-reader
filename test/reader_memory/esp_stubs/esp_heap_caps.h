#pragma once
// Host stand-in for ESP-IDF's heap_caps API, for test/reader_memory/PsramRoutingTest.cpp only: the routed build of
// lib/Memory/PsramAlloc.h compiled on the host. The test defines these functions over two pretend heaps.
#include <cstddef>
#include <cstdint>

#define MALLOC_CAP_8BIT (1 << 2)
#define MALLOC_CAP_SPIRAM (1 << 10)
#define MALLOC_CAP_INTERNAL (1 << 11)

extern "C" {
void* heap_caps_malloc(size_t size, uint32_t caps);
void* heap_caps_realloc(void* ptr, size_t size, uint32_t caps);
size_t heap_caps_get_total_size(uint32_t caps);
size_t heap_caps_get_free_size(uint32_t caps);
size_t heap_caps_get_largest_free_block(uint32_t caps);
size_t heap_caps_get_minimum_free_size(uint32_t caps);
}
