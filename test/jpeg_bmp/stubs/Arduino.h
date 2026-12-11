#pragma once
// Host stand-in: what lib/JpegToBmpConverter asks of Arduino (the free heap, which is plenty here).
#include <cstddef>
#include <cstdint>

struct EspClass {
  uint32_t getFreeHeap() const { return 512 * 1024; }
};
inline EspClass ESP;
