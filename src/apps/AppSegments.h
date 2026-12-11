#pragma once

#include <cstring>

#include "AppCanvas.h"

// Large seven-segment digits for timers and clocks. The theme's UI fonts top
// out at a small heading size, and a countdown should be readable from arm's
// length, so these are drawn from filled rectangles at any height.
// Supports '0'-'9', ':', '.', '-' and ' '.
namespace apps::segments {

// Width of one glyph at digit height h.
inline int glyphWidth(const char c, const int h) {
  switch (c) {
    case ':':
    case '.':
      return h / 4;
    case ' ':
      return h / 3;
    default:
      return h / 2 + h / 8;  // Digit plus spacing.
  }
}

inline int textWidth(const char* text, const int h) {
  int w = 0;
  for (const char* p = text; *p; ++p) w += glyphWidth(*p, h);
  return w;
}

// Bit order: a (top), b (top right), c (bottom right), d (bottom), e (bottom
// left), f (top left), g (middle).
inline unsigned char digitMask(const char c) {
  static constexpr unsigned char kDigits[10] = {0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F};
  if (c >= '0' && c <= '9') return kDigits[c - '0'];
  if (c == '-') return 0x40;
  return 0;
}

inline void drawGlyph(AppCanvas& d, const char c, const int x, const int y, const int h) {
  const int t = h / 9 > 2 ? h / 9 : 2;  // Stroke thickness.
  const int w = h / 2;
  if (c == ':') {
    const int cx = x + (glyphWidth(c, h) - t) / 2;
    d.fillRect(cx, y + h / 3 - t / 2, t, t, GxEPD_BLACK);
    d.fillRect(cx, y + 2 * h / 3 - t / 2, t, t, GxEPD_BLACK);
    return;
  }
  if (c == '.') {
    d.fillRect(x + (glyphWidth(c, h) - t) / 2, y + h - t, t, t, GxEPD_BLACK);
    return;
  }
  const unsigned char m = digitMask(c);
  const int half = h / 2;
  if (m & 0x01) d.fillRect(x + t, y, w - 2 * t, t, GxEPD_BLACK);                      // a
  if (m & 0x02) d.fillRect(x + w - t, y + t, t, half - t, GxEPD_BLACK);               // b
  if (m & 0x04) d.fillRect(x + w - t, y + half, t, half - t, GxEPD_BLACK);            // c
  if (m & 0x08) d.fillRect(x + t, y + h - t, w - 2 * t, t, GxEPD_BLACK);              // d
  if (m & 0x10) d.fillRect(x, y + half, t, half - t, GxEPD_BLACK);                    // e
  if (m & 0x20) d.fillRect(x, y + t, t, half - t, GxEPD_BLACK);                       // f
  if (m & 0x40) d.fillRect(x + t, y + half - t / 2, w - 2 * t, t, GxEPD_BLACK);       // g
}

// Draws text with its top-left at (x, y), digits h pixels tall.
inline void draw(AppCanvas& d, const char* text, int x, const int y, const int h) {
  for (const char* p = text; *p; ++p) {
    drawGlyph(d, *p, x, y, h);
    x += glyphWidth(*p, h);
  }
}

// Largest digit height (capped at maxH) at which text fits in width.
inline int fitHeight(const char* text, const int width, const int maxH) {
  int h = maxH;
  while (h > 8 && textWidth(text, h) > width) --h;
  return h;
}

// Draws text centered horizontally in [0, d.width()) at top y.
inline void drawCentered(AppCanvas& d, const char* text, const int y, const int h) {
  draw(d, text, (d.width() - textWidth(text, h)) / 2 + h / 16, y, h);
}

}  // namespace apps::segments
