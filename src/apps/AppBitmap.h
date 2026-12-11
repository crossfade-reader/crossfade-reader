#pragma once

#include <cstdint>

#include "AppCanvas.h"

namespace apps {

// True when pixel (x, y) of a 1-bit, MSB-first, byte-padded bitmap (the
// AppCanvas::drawBitmap format) is set.
inline bool bitmapBit(const uint8_t* bitmap, const int w, const int x, const int y) {
  return bitmap[y * ((w + 7) / 8) + x / 8] & (0x80 >> (x & 7));
}

// Draws a w x h bitmap scaled (nearest neighbour) to dw x dh; set bits only.
// Lets fixed-size artwork follow cell sizes that depend on the screen.
inline void drawBitmapScaled(AppCanvas& d, const int x, const int y, const uint8_t* bitmap, const int w, const int h,
                             const int dw, const int dh, const bool color) {
  if (!bitmap || dw <= 0 || dh <= 0) return;
  for (int j = 0; j < dh; j++) {
    const int sy = j * h / dh;
    int runStart = -1;
    for (int i = 0; i <= dw; i++) {
      const bool set = i < dw && bitmapBit(bitmap, w, i * w / dw, sy);
      if (set && runStart < 0) runStart = i;
      if (!set && runStart >= 0) {
        d.drawFastHLine(x + runStart, y + j, i - runStart, color);
        runStart = -1;
      }
    }
  }
}

}  // namespace apps
