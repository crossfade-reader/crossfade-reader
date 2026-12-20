#pragma once

// The characters the reader's fallback font has (ReaderFallbackFont.h), from the generated table. Pure: host-tested
// in test/reader_fallback_font.

#include <cstdint>

#include "builtinFonts/reader_fallback_ranges.h"

namespace readerfallback {

inline bool covers(const uint32_t cp) {
  int lo = 0;
  int hi = reader_fallback::kRangeCount - 1;
  while (lo <= hi) {
    const int mid = (lo + hi) / 2;
    if (cp < reader_fallback::kRanges[mid][0]) {
      hi = mid - 1;
    } else if (cp > reader_fallback::kRanges[mid][1]) {
      lo = mid + 1;
    } else {
      return true;
    }
  }
  return false;
}

}  // namespace readerfallback
