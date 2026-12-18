#pragma once

#include <esp_heap_caps.h>

#include <cstdlib>
#include <string>
#include <vector>

// 7a-26: containers whose storage comes from PSRAM first (the internal heap when PSRAM is short), as MusicLibrary.h's
// list of found files does since 4b. For text a page lays out on the render task: next to streaming earbuds, Wi-Fi
// and a station the internal heap has 10-18 KB free, and a page's strings from there took it under 1 KB (7a-25, the
// Horoscope page). Not for anything read from an interrupt, with the flash cache off, or by DMA.
namespace psram {

template <class T>
struct First {
  using value_type = T;
  First() = default;
  template <class U>
  First(const First<U>&) {}
  T* allocate(const size_t n) {
    void* p = heap_caps_malloc(n * sizeof(T), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!p) p = malloc(n * sizeof(T));
    if (!p) abort();  // what operator new does in this build (no exceptions)
    return static_cast<T*>(p);
  }
  void deallocate(T* p, size_t) { free(p); }
  template <class U>
  bool operator==(const First<U>&) const {
    return true;
  }
  template <class U>
  bool operator!=(const First<U>&) const {
    return false;
  }
};

using String = std::basic_string<char, std::char_traits<char>, First<char>>;
template <class T>
using Vector = std::vector<T, First<T>>;

}  // namespace psram
