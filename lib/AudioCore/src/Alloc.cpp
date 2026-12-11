#include "Alloc.h"

#include <atomic>
#include <cstdlib>

namespace audio {
namespace {
void* (*g_alloc)(size_t) = [](size_t n) -> void* { return std::malloc(n); };
void (*g_free)(void*) = [](void* p) { std::free(p); };
std::atomic<uint32_t> g_blocks{0}, g_bytes{0};
}  // namespace

void setAllocator(void* (*allocFn)(size_t), void (*freeFn)(void*)) {
  if (allocFn && freeFn) {
    g_alloc = allocFn;
    g_free = freeFn;
  }
}
void* allocate(size_t n) {
  g_blocks.fetch_add(1, std::memory_order_relaxed);
  g_bytes.fetch_add(static_cast<uint32_t>(n), std::memory_order_relaxed);
  return n ? g_alloc(n) : g_alloc(1);
}
AllocTotals allocTotals() {
  return {g_blocks.load(std::memory_order_relaxed), g_bytes.load(std::memory_order_relaxed)};
}
void release(void* p) {
  if (p) g_free(p);
}

}  // namespace audio

// Hooks for the vendored C code (Sonic).
extern "C" {
void* audioCoreAlloc(unsigned long n) { return audio::allocate(n); }
void audioCoreFree(void* p) { audio::release(p); }
}
