#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include <Bitmap.h>
#include <GfxRenderer.h>
#include <HalStorage.h>

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>

#include "AppCanvas.h"
#include "crossfade/ui/CfGfx.h"
#include "fontIds.h"

namespace apps {

namespace {
EpdFontFamily::Style styleFor(const bool bold) { return bold ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR; }

// The CrossFade pages' direction rule (cf::rtlText): on a right-to-left UI a text that holds a right-to-left letter is
// set right to left as a whole, a Latin name or a number in it keeping its own order; any other text keeps its own
// direction (a Latin title reads left to right). Left-to-right UIs draw exactly as before.
BidiUtils::BidiBaseDir dirOf(const char* text) {
  return cf::rtlText(text) ? BidiUtils::BidiBaseDir::RTL : BidiUtils::BidiBaseDir::AUTO;
}
}  // namespace

void AppCanvas::setArea(const int x, const int y, const int width, const int height) {
  originX_ = x;
  originY_ = y;
  width_ = width;
  height_ = height;
}

int AppCanvas::fontId() const {
  if (face_ != 0) return face_;
  switch (font_) {
    case AppFont::Small:
      return SMALL_FONT_ID;
    case AppFont::Body:
      return UI_10_FONT_ID;
    case AppFont::Large:
      return UI_12_FONT_ID;
  }
  return UI_10_FONT_ID;
}

EpdFontFamily::Style AppCanvas::style() const { return face_ != 0 ? faceStyle_ : styleFor(bold()); }

void AppCanvas::addTarget(const int x, const int y, const int w, const int h, const int id) {
  if (w <= 0 || h <= 0) return;
  const Target target{static_cast<int16_t>(x), static_cast<int16_t>(y), static_cast<int16_t>(w),
                      static_cast<int16_t>(h), static_cast<int16_t>(id)};
  for (int i = 0; i < targetCount_; i++) {
    if (targets_[i].id == id) {
      targets_[i] = target;
      return;
    }
  }
  if (targetCount_ < kMaxTargets) targets_[targetCount_++] = target;
}

bool AppCanvas::targetAt(const int x, const int y, int& id) const {
  for (int i = targetCount_ - 1; i >= 0; i--) {
    const Target& t = targets_[i];
    if (x >= t.x && x < t.x + t.w && y >= t.y && y < t.y + t.h) {
      id = t.id;
      return true;
    }
  }
  return false;
}

void AppCanvas::fillScreen(const bool color) { gfx_.fillRect(originX_, originY_, width_, height_, color); }

void AppCanvas::print(const char* text) {
  if (!text || !text[0]) return;
  // GxEPD2's cursor y is the baseline; GfxRenderer::drawText takes the top.
  const int top = cursorY_ - gfx_.getFontAscenderSize(fontId());
  const BidiUtils::BidiBaseDir dir = dirOf(text);
  gfx_.drawText(fontId(), originX_ + cursorX_, originY_ + top, text, textBlack_, style(), dir);
  cursorX_ += gfx_.getTextWidth(fontId(), text, style(), dir);
}

void AppCanvas::print(const char c) {
  const char buf[2] = {c, '\0'};
  print(buf);
}

void AppCanvas::print(const int value) {
  char buf[12];
  snprintf(buf, sizeof(buf), "%d", value);
  print(buf);
}

void AppCanvas::print(const unsigned int value) {
  char buf[12];
  snprintf(buf, sizeof(buf), "%u", value);
  print(buf);
}

void AppCanvas::print(const long value) {
  char buf[24];
  snprintf(buf, sizeof(buf), "%ld", value);
  print(buf);
}

void AppCanvas::print(const unsigned long value) {
  char buf[24];
  snprintf(buf, sizeof(buf), "%lu", value);
  print(buf);
}

void AppCanvas::println(const char* text) {
  print(text);
  cursorX_ = 0;
  cursorY_ += getLineHeight();
}

void AppCanvas::printf(const char* fmt, ...) {
  char buf[128];
  va_list args;
  va_start(args, fmt);
  vsnprintf(buf, sizeof(buf), fmt, args);
  va_end(args);
  print(buf);
}

void AppCanvas::getTextBounds(const char* text, int, int, int16_t* x1, int16_t* y1, uint16_t* w, uint16_t* h) {
  const int ascender = getAscender();
  if (x1) *x1 = 0;
  if (y1) *y1 = static_cast<int16_t>(-ascender);
  if (w) *w = static_cast<uint16_t>(getTextWidth(text));
  if (h) *h = static_cast<uint16_t>(ascender);
}

int AppCanvas::getTextWidth(const char* text) const {
  return text ? gfx_.getTextWidth(fontId(), text, style(), dirOf(text)) : 0;
}

int AppCanvas::getTextWidth(const char* text, size_t length) const {
  char buf[256];
  if (!text || length == 0) return 0;
  if (length >= sizeof(buf)) length = sizeof(buf) - 1;
  memcpy(buf, text, length);
  buf[length] = '\0';
  return gfx_.getTextWidth(fontId(), buf, style(), dirOf(buf));
}

int AppCanvas::getLineHeight() const { return gfx_.getLineHeight(fontId()); }

int AppCanvas::getAscender() const { return gfx_.getFontAscenderSize(fontId()); }

std::vector<std::string> AppCanvas::wrapText(const char* text, const int maxWidth, const int maxLines) const {
  if (!text) return {};
  return gfx_.wrappedText(fontId(), text, maxWidth, maxLines, style());
}

void AppCanvas::drawPixel(const int x, const int y, const bool color) {
  gfx_.drawPixel(originX_ + x, originY_ + y, color);
}

void AppCanvas::drawLine(const int x1, const int y1, const int x2, const int y2, const bool color) {
  gfx_.drawLine(originX_ + x1, originY_ + y1, originX_ + x2, originY_ + y2, color);
}

void AppCanvas::drawFastHLine(const int x, const int y, const int w, const bool color) {
  if (w > 0) drawLine(x, y, x + w - 1, y, color);
}

void AppCanvas::drawFastVLine(const int x, const int y, const int h, const bool color) {
  if (h > 0) drawLine(x, y, x, y + h - 1, color);
}

void AppCanvas::drawRect(const int x, const int y, const int w, const int h, const bool color) {
  gfx_.drawRect(originX_ + x, originY_ + y, w, h, color);
}

void AppCanvas::fillRect(const int x, const int y, const int w, const int h, const bool color) {
  gfx_.fillRect(originX_ + x, originY_ + y, w, h, color);
}

void AppCanvas::fillRectGray(const int x, const int y, const int w, const int h) {
  gfx_.fillRectDither(originX_ + x, originY_ + y, w, h, Color::LightGray);
}

void AppCanvas::drawRoundRect(const int x, const int y, const int w, const int h, const int r, const bool color) {
  gfx_.drawRoundedRect(originX_ + x, originY_ + y, w, h, 1, r, color);
}

void AppCanvas::fillRoundRect(const int x, const int y, const int w, const int h, const int r, const bool color) {
  gfx_.fillRoundedRect(originX_ + x, originY_ + y, w, h, r, color ? Color::Black : Color::White);
}

void AppCanvas::drawCircle(const int cx, const int cy, const int r, const bool color) {
  // Bresenham midpoint circle, from SUMI's PluginRenderer.
  int x = 0;
  int y = r;
  int d = 3 - 2 * r;
  while (y >= x) {
    drawPixel(cx + x, cy + y, color);
    drawPixel(cx - x, cy + y, color);
    drawPixel(cx + x, cy - y, color);
    drawPixel(cx - x, cy - y, color);
    drawPixel(cx + y, cy + x, color);
    drawPixel(cx - y, cy + x, color);
    drawPixel(cx + y, cy - x, color);
    drawPixel(cx - y, cy - x, color);
    if (d < 0) {
      d += 4 * x + 6;
    } else {
      d += 4 * (x - y) + 10;
      y--;
    }
    x++;
  }
}

void AppCanvas::fillCircle(const int cx, const int cy, const int r, const bool color) {
  for (int dy = -r; dy <= r; dy++) {
    // r * r + r rounds the rim: no one-pixel nubs at the four extremes.
    const int dx = static_cast<int>(std::sqrt(static_cast<float>(r * r + r - dy * dy)));
    drawFastHLine(cx - dx, cy + dy, 2 * dx + 1, color);
  }
}

void AppCanvas::drawTriangle(const int x0, const int y0, const int x1, const int y1, const int x2, const int y2,
                             const bool color) {
  drawLine(x0, y0, x1, y1, color);
  drawLine(x1, y1, x2, y2, color);
  drawLine(x2, y2, x0, y0, color);
}

void AppCanvas::fillTriangle(const int x0, const int y0, const int x1, const int y1, const int x2, const int y2,
                             const bool color) {
  const int xs[3] = {originX_ + x0, originX_ + x1, originX_ + x2};
  const int ys[3] = {originY_ + y0, originY_ + y1, originY_ + y2};
  gfx_.fillPolygon(xs, ys, 3, color);
}

void AppCanvas::drawBitmap(const int x, const int y, const uint8_t* bitmap, const int w, const int h,
                           const bool color) {
  if (!bitmap) return;
  const int byteWidth = (w + 7) / 8;
  for (int j = 0; j < h; j++) {
    for (int i = 0; i < w; i++) {
      if (bitmap[j * byteWidth + i / 8] & (0x80 >> (i & 7))) drawPixel(x + i, y + j, color);
    }
  }
}

void AppCanvas::drawBitmap(const int x, const int y, const uint8_t* bitmap, const int w, const int h,
                           const bool bgColor, const bool fgColor) {
  if (!bitmap) return;
  const int byteWidth = (w + 7) / 8;
  for (int j = 0; j < h; j++) {
    for (int i = 0; i < w; i++) {
      const bool set = bitmap[j * byteWidth + i / 8] & (0x80 >> (i & 7));
      drawPixel(x + i, y + j, set ? fgColor : bgColor);
    }
  }
}

bool AppCanvas::drawBmpFile(const char* path, const int x, const int y, const int w, const int h) {
  HalFile file;
  if (!path || !Storage.openFileForRead("APPS", path, file)) return false;
  Bitmap bitmap(file);
  if (bitmap.parseHeaders() != BmpReaderError::Ok) return false;
  // A picture smaller than its box (a wide station logo fitted into a square) sits in the middle of it.
  const int dx = bitmap.getWidth() < w ? (w - bitmap.getWidth()) / 2 : 0;
  const int dy = bitmap.getHeight() < h ? (h - bitmap.getHeight()) / 2 : 0;
  return gfx_.drawBitmap(bitmap, originX_ + x + dx, originY_ + y + dy, w, h);
}

}  // namespace apps

#endif  // CROSSFADE_AUDIO
