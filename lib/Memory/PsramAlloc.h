#pragma once

// PSRAM-first allocation for the book indexing path (5i).
//
// On every reader (all are ESP32-S3 boards with PSRAM) each malloc / new below 4 KB is served from internal RAM
// first, so parsing and laying out a chapter (expat's blocks, word chunks, strings, container nodes, page objects)
// drained the internal RAM the earbud link needs. This header routes those to PSRAM, with the normal heap as the
// fallback when PSRAM has no room:
//
//   psram::alloc / psram::grow   malloc / realloc that try PSRAM first. Release with free().
//   psram::Scope                 while one is alive on a task, that task's operator new tries PSRAM first
//                                (src/PsramNew.cpp replaces operator new in builds where kRouted is true).
//                                Scopes nest. Memory taken inside a scope may be freed anywhere, by any task.
//   psram::bulkHeap()            free / largest block of the heap those allocations come from, for memory gates.
//   psram::Allocator<T>          the same for one standard container, without a Scope.
//
// Nothing here may be used for memory that an interrupt handler reads while the flash cache is off, or that is
// handed to a peripheral as a DMA buffer. The indexing path has neither: SD card transfers go through the block
// device's own internal buffer.
//
// Builds that do not route (the simulator, host tests, a board without PSRAM) get plain malloc and a Scope that does
// nothing. Which builds route is decided in PsramSwitch.h only (CROSSFADE_PSRAM_INDEXING): every reader, since
// 1.0.2; before that the Picco only.

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>

// The switch, before anything here reads it. PsramSwitch.h refuses one set anywhere else and reads only facts every
// file of a build is given alike, so every file that includes this header routes exactly when src/PsramNew.cpp
// does: that file replaces operator new, and a Scope does nothing while the toolchain's operator new is in place
// (a routed file beside an unrouted src/PsramNew.cpp: the other readers' state in 1.0.1).
#include "PsramSwitch.h"

#if defined(ESP_PLATFORM)
#include <esp_heap_caps.h>
#endif
#if CROSSFADE_PSRAM_INDEXING
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#endif

namespace psram {

inline constexpr bool kRouted = CROSSFADE_PSRAM_INDEXING != 0;

// Which tasks are inside a Scope. A task enters and leaves only its own entry; other tasks only compare against
// it. Kept free of any RTOS call so the host test can drive it with made-up task ids.
class ScopeTable {
 public:
  static constexpr int kSlots = 4;

  // False when all slots are taken by other tasks: the scope then has no effect (leave() is still safe).
  bool enter(const void* task) {
    for (int i = 0; i < kSlots; i++) {
      if (who_[i].load(std::memory_order_relaxed) == task) {
        depth_[i]++;
        return true;
      }
    }
    for (int i = 0; i < kSlots; i++) {
      const void* none = nullptr;
      if (who_[i].compare_exchange_strong(none, task)) {
        depth_[i] = 1;
        any_.fetch_add(1);
        return true;
      }
    }
    return false;
  }
  void leave(const void* task) {
    for (int i = 0; i < kSlots; i++) {
      if (who_[i].load(std::memory_order_relaxed) != task) continue;
      if (--depth_[i] == 0) {
        who_[i].store(nullptr);
        any_.fetch_sub(1);
      }
      return;
    }
  }
  // Cheap when no task is in a scope (one load), which is the case for every allocation outside indexing.
  bool anyActive() const { return any_.load(std::memory_order_relaxed) != 0; }
  bool active(const void* task) const {
    if (!anyActive()) return false;
    for (int i = 0; i < kSlots; i++) {
      if (who_[i].load(std::memory_order_relaxed) == task) return true;
    }
    return false;
  }

 private:
  std::atomic<const void*> who_[kSlots] = {};
  uint16_t depth_[kSlots] = {};
  std::atomic<uint32_t> any_{0};
};

struct HeapRoom {
  size_t freeBytes;
  size_t largestBlock;
};

#if CROSSFADE_PSRAM_INDEXING

inline ScopeTable g_scopes;

inline void* alloc(const size_t bytes) noexcept {
  void* p = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  return p ? p : std::malloc(bytes);
}
inline void* grow(void* ptr, const size_t bytes) noexcept {
  void* p = heap_caps_realloc(ptr, bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  return (p || bytes == 0) ? p : std::realloc(ptr, bytes);
}
// The scheduler is running whenever a scope is active, so the task handle is only asked for then (operator new
// also runs in static constructors, before there is a current task).
inline bool scopeActive() noexcept { return g_scopes.anyActive() && g_scopes.active(xTaskGetCurrentTaskHandle()); }

class Scope {
 public:
  Scope() : task_(xTaskGetCurrentTaskHandle()), entered_(g_scopes.enter(task_)) {}
  ~Scope() {
    if (entered_) g_scopes.leave(task_);
  }
  Scope(const Scope&) = delete;
  Scope& operator=(const Scope&) = delete;

 private:
  const void* task_;
  bool entered_;
};

// What operator new does in a routed build (src/PsramNew.cpp).
inline void* newBytes(size_t bytes) noexcept {
  if (bytes == 0) bytes = 1;
  if (scopeActive()) {
    void* p = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (p) return p;
  }
  return std::malloc(bytes);
}

inline HeapRoom bulkHeap() {
  if (heap_caps_get_total_size(MALLOC_CAP_SPIRAM) > 0) {
    return {heap_caps_get_free_size(MALLOC_CAP_SPIRAM), heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM)};
  }
  return {heap_caps_get_free_size(MALLOC_CAP_INTERNAL), heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)};
}

#else  // not routed

inline void* alloc(const size_t bytes) noexcept { return std::malloc(bytes); }
inline void* grow(void* ptr, const size_t bytes) noexcept { return std::realloc(ptr, bytes); }
inline bool scopeActive() noexcept { return false; }

class Scope {
 public:
  Scope() {}  // user-provided so an unused local Scope is not warned about
  ~Scope() {}
  Scope(const Scope&) = delete;
  Scope& operator=(const Scope&) = delete;
};

inline HeapRoom bulkHeap() {
#if defined(ESP_PLATFORM)
  // As ESP.getFreeHeap() / ESP.getMaxAllocHeap(): the gates that use this are unchanged on these boards.
  return {heap_caps_get_free_size(MALLOC_CAP_INTERNAL), heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)};
#else
  return {SIZE_MAX / 2, SIZE_MAX / 2};
#endif
}

#endif

// Internal RAM, for log lines and the earbud margin. Zeros off the device.
struct InternalRoom {
  size_t freeBytes;
  size_t largestBlock;
  size_t minFreeBytes;
};
inline InternalRoom internalHeap() {
#if defined(ESP_PLATFORM)
  return {heap_caps_get_free_size(MALLOC_CAP_INTERNAL), heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
          heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL)};
#else
  return {0, 0, 0};
#endif
}

// std::allocator stand-in for one container. Aborts when both heaps are full, as the default allocator does in
// this build (no exceptions).
template <typename T>
struct Allocator {
  using value_type = T;
  Allocator() noexcept = default;
  template <typename U>
  Allocator(const Allocator<U>&) noexcept {}
  T* allocate(const std::size_t n) {
    void* p = alloc(n * sizeof(T));
    if (!p) std::abort();
    return static_cast<T*>(p);
  }
  void deallocate(T* p, std::size_t) noexcept { std::free(p); }
};
template <typename A, typename B>
bool operator==(const Allocator<A>&, const Allocator<B>&) noexcept {
  return true;
}
template <typename A, typename B>
bool operator!=(const Allocator<A>&, const Allocator<B>&) noexcept {
  return false;
}

}  // namespace psram
