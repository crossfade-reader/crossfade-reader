#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include <Arduino.h>
#include <HalPowerManager.h>
#include <I18n.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "AudioUi.h"
#include "WheelUi.h"
#include "audio/AudioLog.h"
#include "audio/AudioOutput.h"
#include "audio/AudioPlayer.h"
#include "audio/AudioSettings.h"
#include "audio/CoverArt.h"
#include "crossfade/ui/CfGfx.h"
#include "fontIds.h"

namespace apps::audioui {

namespace {

constexpr float kPi = 3.14159265f;

int px(const float v, const float s) { return static_cast<int>(lroundf(v * s)); }

void use(AppCanvas& d, const Face f) { d.setFace(f.id, f.style); }

void tri(AppCanvas& d, const int x, const int y, const float s, const float ax, const float ay, const float bx,
         const float by, const float cx, const float cy, const bool black) {
  d.fillTriangle(x + px(ax, s), y + px(ay, s), x + px(bx, s), y + px(by, s), x + px(cx, s), y + px(cy, s), black);
}

void box(AppCanvas& d, const int x, const int y, const float s, const float rx, const float ry, const float rw,
         const float rh, const bool black) {
  d.fillRect(x + px(rx, s), y + px(ry, s), std::max(1, px(rw, s)), std::max(1, px(rh, s)), black);
}

void poly(AppCanvas& d, const int x, const int y, const float s, const float* pts, const int n, const float t,
          const bool black) {
  const int w = std::max(2, px(t, s));
  for (int i = 0; i + 1 < n; i++) {
    thickLine(d, x + px(pts[2 * i], s), y + px(pts[2 * i + 1], s), x + px(pts[2 * i + 2], s), y + px(pts[2 * i + 3], s),
              w, black);
  }
}

// A ring segment: pixels at radius r..r-t whose angle passes `keep`.
template <typename Keep>
void arc(AppCanvas& d, const int cx, const int cy, const float r, const float t, Keep keep, const bool black) {
  const int ri = static_cast<int>(ceilf(r));
  const float inner = r - t;
  for (int dy = -ri; dy <= ri; dy++) {
    for (int dx = -ri; dx <= ri; dx++) {
      const float dd = sqrtf(static_cast<float>(dx * dx + dy * dy));
      if (dd > r || dd < inner) continue;
      if (keep(dx, dy)) d.drawPixel(cx + dx, cy + dy, black);
    }
  }
}

void round30(AppCanvas& d, const int x, const int y, const int size, const bool forward, const bool black) {
  const float s = size / 48.0f;
  const int cx = x + size / 2;
  const int cy = y + size / 2;
  const float r = 16.0f * s + 1.0f;
  arc(
      d, cx, cy, r, std::max(2.5f, 3.5f * s),
      [forward](const int dx, const int dy) { return !(dy < 0 && (forward ? dx < 0 : dx > 0)); }, black);
  // Arrow head at the top, pointing along the turn.
  const float m = forward ? -1.0f : 1.0f;
  const auto X = [&](const float v) { return cx + static_cast<int>(lroundf(m * (v - 24.0f) * s)); };
  const auto Y = [&](const float v) { return y + static_cast<int>(lroundf(v * s)); };
  d.fillTriangle(X(15), Y(8), X(26), Y(1), X(26), Y(15), black);
  const Face f{UI_10_FONT_ID, EpdFontFamily::BOLD};
  use(d, f);
  const char* label = "30";
  const int w = d.getTextWidth(label);
  d.setTextColor(black);
  d.setCursor(cx - w / 2, cy + d.getAscender() / 2 - 1);
  d.print(label);
  d.setTextColor(true);
}

}  // namespace

// The faces are the firmware's UI fonts (Ubuntu 8, 10 and 12; there is no italic and nothing larger), so several
// roles share a face. The screens were laid out for larger serif and sans faces and keep those names.
Face serifTitle() { return {UI_12_FONT_ID, EpdFontFamily::BOLD}; }
Face serifLarge() { return {UI_12_FONT_ID, EpdFontFamily::BOLD}; }
Face serifRow() { return {UI_12_FONT_ID, EpdFontFamily::BOLD}; }
Face serifRowRegular() { return {UI_12_FONT_ID, EpdFontFamily::REGULAR}; }
Face serifItalic() { return {UI_10_FONT_ID, EpdFontFamily::REGULAR}; }
Face serifSmall() { return {UI_10_FONT_ID, EpdFontFamily::REGULAR}; }
Face sansLarge() { return {UI_12_FONT_ID, EpdFontFamily::BOLD}; }
Face sansBody() { return {UI_12_FONT_ID, EpdFontFamily::REGULAR}; }
Face sansBodyBold() { return {UI_12_FONT_ID, EpdFontFamily::BOLD}; }
Face sansSmall() { return {UI_10_FONT_ID, EpdFontFamily::REGULAR}; }
Face sansTiny() { return {UI_10_FONT_ID, EpdFontFamily::REGULAR}; }
Face label() { return {UI_10_FONT_ID, EpdFontFamily::BOLD}; }
Face sansMini() { return {SMALL_FONT_ID, EpdFontFamily::REGULAR}; }

int lineHeight(AppCanvas& d, const Face f) {
  use(d, f);
  return d.getLineHeight();
}

int lineStep(AppCanvas& d, const Face f) {
  use(d, f);
  return d.getAscender() * 13 / 10;
}

int textWidth(AppCanvas& d, const Face f, const char* s) {
  use(d, f);
  return d.getTextWidth(s);
}

void fit(AppCanvas& d, const Face f, const char* s, const int maxW, char* out, const size_t cap) {
  use(d, f);
  snprintf(out, cap, "%s", s ? s : "");
  if (maxW <= 0 || d.getTextWidth(out) <= maxW) return;
  const char* kDots = "\xE2\x80\xA6";  // ellipsis
  const int dots = d.getTextWidth(kDots);
  size_t n = strlen(out);
  while (n > 0) {
    // Back up one UTF-8 code point.
    n--;
    while (n > 0 && (static_cast<uint8_t>(out[n]) & 0xC0) == 0x80) n--;
    while (n > 0 && out[n - 1] == ' ') n--;
    if (d.getTextWidth(out, n) + dots <= maxW) break;
  }
  if (n + 4 > cap) n = cap - 4;
  memcpy(out + n, kDots, 4);
}

std::vector<std::string> wrapCut(AppCanvas& d, const Face f, const char* s, const int w, const int maxLines) {
  if (maxLines <= 0 || !s || !s[0]) return {};
  d.setFace(f.id, f.style);
  std::vector<std::string> lines = d.wrapText(s, w, maxLines + 1);
  if (static_cast<int>(lines.size()) <= maxLines) return lines;
  lines.resize(static_cast<size_t>(maxLines));
  std::string& last = lines.back();
  static const char kDots[] = "\xE2\x80\xA6";
  // The renderer may have ended the line with its own mark: one only.
  while (!last.empty() && (last.back() == '.' || last.back() == ' ')) last.pop_back();
  if (last.size() >= 3 && last.compare(last.size() - 3, 3, kDots) == 0) last.resize(last.size() - 3);
  for (;;) {
    const std::string tried = last + kDots;
    if (last.empty() || d.getTextWidth(tried.c_str()) <= w) break;
    last.pop_back();
    while (!last.empty() && (static_cast<unsigned char>(last.back()) & 0xC0) == 0x80) last.pop_back();
    if (!last.empty() && static_cast<unsigned char>(last.back()) >= 0xC0) last.pop_back();  // a lead byte left alone
  }
  last += kDots;
  return lines;
}

int text(AppCanvas& d, const Face f, const int x, const int y, const char* s, const int maxW, const bool black) {
  if (!s || !s[0]) return 0;
  char buf[200];
  fit(d, f, s, maxW, buf, sizeof(buf));
  use(d, f);
  d.setTextColor(black);
  d.setCursor(x, y + d.getAscender());
  d.print(buf);
  d.setTextColor(true);
  return d.getTextWidth(buf);
}

int textRight(AppCanvas& d, const Face f, const int xRight, const int y, const char* s, const bool black) {
  const int w = textWidth(d, f, s);
  text(d, f, xRight - w, y, s, 0, black);
  return w;
}

int textCenter(AppCanvas& d, const Face f, const int cx, const int y, const char* s, const int maxW, const bool black) {
  char buf[200];
  fit(d, f, s, maxW, buf, sizeof(buf));
  const int w = textWidth(d, f, buf);
  text(d, f, cx - w / 2, y, buf, 0, black);
  return w;
}

int mirrorX(const AppCanvas& d, const int x, const int w) { return cf::rtl() ? d.width() - x - w : x; }

int textFrom(AppCanvas& d, const Face f, const int x, const int y, const char* s, const int maxW, const bool black) {
  if (!cf::rtl()) return text(d, f, x, y, s, maxW, black);
  if (!s || !s[0]) return 0;
  char buf[200];
  fit(d, f, s, maxW, buf, sizeof(buf));
  return textRight(d, f, d.width() - x, y, buf, black);
}

int textTo(AppCanvas& d, const Face f, const int xRight, const int y, const char* s, const bool black) {
  if (!cf::rtl()) return textRight(d, f, xRight, y, s, black);
  return text(d, f, d.width() - xRight, y, s, 0, black);
}

int textOwn(AppCanvas& d, const Face f, const int x, const int w, const int y, const char* s, const bool black,
            const int maxW) {
  if (!cf::rtlText(s)) return text(d, f, x, y, s, maxW > 0 ? maxW : w, black);
  char buf[200];
  fit(d, f, s, w, buf, sizeof(buf));
  return textRight(d, f, x + w, y, buf, black);
}

int labelWidth(AppCanvas& d, const char* s) {
  if (!s || !s[0]) return 0;
  const Face f = label();
  // 6p: capitals in any script (cf::upper: Cyrillic, Greek, accented Latin; Turkish and Azerbaijani i), not only
  // a to z; a script without capitals is left as it is.
  char up[160];
  cf::upper(s, up, sizeof(up));
  if (cf::rtlText(up)) return textWidth(d, f, up);
  use(d, f);
  int w = 0;
  for (const char* p = up; *p;) {
    const uint8_t c = static_cast<uint8_t>(*p);
    const int n = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
    char ch[5] = {};
    for (int i = 0; i < n && p[i]; i++) ch[i] = p[i];
    w += (ch[0] == ' ' ? std::max(d.getTextWidth(ch), d.getTextWidth("n") / 2 + 2) : d.getTextWidth(ch)) + 1;
    p += strlen(ch);
  }
  return w;
}

int labelText(AppCanvas& d, const int x, const int y, const char* s, const bool black, const int maxW) {
  const Face f = label();
  char up[160];
  cf::upper(s, up, sizeof(up));
  if (cf::rtlText(up)) return text(d, f, x, y, up, maxW, black);
  use(d, f);
  d.setTextColor(black);
  const int base = y + d.getAscender();
  int cx = x;
  char ch[5];
  for (const char* p = up; *p;) {
    // One UTF-8 code point at a time, spaced.
    int n = 1;
    const uint8_t c = static_cast<uint8_t>(*p);
    if (c >= 0xF0)
      n = 4;
    else if (c >= 0xE0)
      n = 3;
    else if (c >= 0xC0)
      n = 2;
    int got = 0;
    while (got < n && p[got]) {
      ch[got] = p[got];
      got++;
    }
    ch[got] = '\0';
    const int w = ch[0] == ' ' ? std::max(d.getTextWidth(ch), d.getTextWidth("n") / 2 + 2) : d.getTextWidth(ch);
    if (maxW > 0 && cx + w > x + maxW) break;
    d.setCursor(cx, base);
    d.print(ch);
    cx += w + 1;
    p += got;
  }
  d.setTextColor(true);
  return cx - x;
}

void thickLine(AppCanvas& d, const int x0, const int y0, const int x1, const int y1, const int t, const bool black) {
  const float half = t / 2.0f;
  const int minX = std::min(x0, x1) - t;
  const int maxX = std::max(x0, x1) + t;
  const int minY = std::min(y0, y1) - t;
  const int maxY = std::max(y0, y1) + t;
  const float dx = static_cast<float>(x1 - x0);
  const float dy = static_cast<float>(y1 - y0);
  const float len2 = dx * dx + dy * dy;
  for (int y = minY; y <= maxY; y++) {
    for (int x = minX; x <= maxX; x++) {
      float u = len2 > 0 ? ((x - x0) * dx + (y - y0) * dy) / len2 : 0.0f;
      u = std::max(0.0f, std::min(1.0f, u));
      const float ex = x0 + u * dx - x;
      const float ey = y0 + u * dy - y;
      if (ex * ex + ey * ey <= half * half + 0.25f) d.drawPixel(x, y, black);
    }
  }
}

void ring(AppCanvas& d, const int cx, const int cy, const int r, const int t, const bool black) {
  arc(d, cx, cy, static_cast<float>(r), static_cast<float>(t), [](int, int) { return true; }, black);
}

void thickRect(AppCanvas& d, const int x, const int y, const int w, const int h, const int t, const bool black) {
  for (int i = 0; i < t; i++) d.drawRect(x + i, y + i, w - 2 * i, h - 2 * i, black);
}

void thickRoundRect(AppCanvas& d, const int x, const int y, const int w, const int h, const int r, const int t,
                    const bool black) {
  for (int i = 0; i < t; i++) d.drawRoundRect(x + i, y + i, w - 2 * i, h - 2 * i, std::max(1, r - i), black);
}

void dither(AppCanvas& d, const int x, const int y, const int w, const int h, const int level) {
  for (int yy = 0; yy < h; yy++) {
    for (int xx = 0; xx < w; xx++) {
      const int gx = (x + xx) & 3;
      const int gy = (y + yy) & 3;
      const bool a = gx < 2 && gy < 2;
      const bool b = gx >= 2 && gy >= 2;
      const bool black = level <= 1 ? a : level == 2 ? (a || b) : !a;
      d.drawPixel(x + xx, y + yy, black);
    }
  }
}

void magnifier(AppCanvas& d, const int x, const int y, const int size) {
  const int r = size * 8 / 24;
  const int cx = x + size * 10 / 24;
  const int cy = y + size * 10 / 24;
  ring(d, cx, cy, r, 2);
  thickLine(d, cx + r * 7 / 10, cy + r * 7 / 10, x + size * 22 / 24, y + size * 22 / 24, 3);
}

void findChart(AppCanvas& d, const int x, const int y, const int size) {
  const int base = y + size * 21 / 24;
  const int w = std::max(3, size / 8);
  const int heights[3] = {size * 8 / 24, size * 17 / 24, size * 12 / 24};
  for (int i = 0; i < 3; i++) {
    const int bx = x + size * (4 + 7 * i) / 24;
    d.fillRect(bx, base - heights[i], w, heights[i], true);
  }
}

void findGrid(AppCanvas& d, const int x, const int y, const int size) {
  const int s = size * 9 / 24;
  const int a = x + size * 2 / 24;
  const int b = x + size * 13 / 24;
  const int c = y + size * 2 / 24;
  const int e = y + size * 13 / 24;
  thickRect(d, a, c, s, s, 2, true);
  thickRect(d, b, c, s, s, 2, true);
  thickRect(d, a, e, s, s, 2, true);
  thickRect(d, b, e, s, s, 2, true);
}

void findGlobe(AppCanvas& d, const int x, const int y, const int size) {
  const int cx = x + size / 2;
  const int cy = y + size / 2;
  const int r = size * 11 / 24;
  ring(d, cx, cy, r, 2);
  thickLine(d, cx - r, cy, cx + r, cy, 2);
  // The meridian: an ellipse half as wide as the globe.
  const int rx = r / 2;
  for (int dy = -r; dy <= r; dy++) {
    for (int dx = -rx - 1; dx <= rx + 1; dx++) {
      const float u = static_cast<float>(dx) / rx;
      const float v = static_cast<float>(dy) / r;
      const float k = u * u + v * v;
      const float inner =
          (rx - 2 > 0) ? (static_cast<float>(dx) / (rx - 2)) * (static_cast<float>(dx) / (rx - 2)) + v * v : 2.0f;
      if (k <= 1.0f && inner >= 1.0f) d.drawPixel(cx + dx, cy + dy, true);
    }
  }
}

void findCheck(AppCanvas& d, const int x, const int y, const int size, const bool black) {
  thickLine(d, x + size * 3 / 24, y + size * 12 / 24, x + size * 9 / 24, y + size * 18 / 24, 3, black);
  thickLine(d, x + size * 9 / 24, y + size * 18 / 24, x + size * 21 / 24, y + size * 6 / 24, 3, black);
}

void findSpark(AppCanvas& d, const int x, const int y, const int size) {
  // A small burst: eight rays round an empty middle.
  const auto px = [&](const float u) { return x + static_cast<int>(u * size / 24.0f + 0.5f); };
  const auto py = [&](const float v) { return y + static_cast<int>(v * size / 24.0f + 0.5f); };
  thickLine(d, px(12), py(3), px(12), py(8), 2);
  thickLine(d, px(12), py(16), px(12), py(21), 2);
  thickLine(d, px(3), py(12), px(8), py(12), 2);
  thickLine(d, px(16), py(12), px(21), py(12), 2);
  thickLine(d, px(5.6f), py(5.6f), px(8.8f), py(8.8f), 2);
  thickLine(d, px(15.2f), py(15.2f), px(18.4f), py(18.4f), 2);
  thickLine(d, px(18.4f), py(5.6f), px(15.2f), py(8.8f), 2);
  thickLine(d, px(8.8f), py(15.2f), px(5.6f), py(18.4f), 2);
}

void findRow(AppCanvas& d, const int width, const int y, const int h, const Face f, const char* label) {
  constexpr int kCoverCol = 64;
  constexpr int kGlyph = 26;
  magnifier(d, mirrorX(d, kPageMargin + (kCoverCol - kGlyph) / 2, kGlyph), y + (h - kGlyph) / 2, kGlyph);
  textFrom(d, f, kPageMargin + kCoverCol + 14, y + (h - lineHeight(d, f)) / 2, label,
           width - 2 * kPageMargin - kCoverCol - 14 - 30);
  icon(d, cf::rtl() ? Icon::ChevronLeft : Icon::ChevronRight, mirrorX(d, width - kPageMargin - 20, 20), y + h / 2 - 10,
       20);
  d.fillRect(kPageMargin, y + h - 2, width - 2 * kPageMargin, 2, true);
}

void circle(AppCanvas& d, const int x, const int y, const int diam, const bool inverted, const bool focus,
            const bool whiteRing) {
  const int r = diam / 2;
  const int cx = x + r;
  const int cy = y + r;
  if (focus) {
    ring(d, cx, cy, r + 8, 4, true);
  }
  if (inverted) {
    d.fillCircle(cx, cy, r, true);
  } else {
    d.fillCircle(cx, cy, r, false);
    ring(d, cx, cy, r, 3, !whiteRing);
  }
}

void button(AppCanvas& d, const int x, const int y, const int w, const int h, const bool inverted, const bool focus,
            const int radius) {
  if (focus) thickRoundRect(d, x - 7, y - 7, w + 14, h + 14, radius + 6, 4, true);
  if (focus) thickRoundRect(d, x - 3, y - 3, w + 6, h + 6, radius + 3, 3, false);
  if (inverted) {
    d.fillRoundRect(x, y, w, h, radius, true);
  } else {
    d.fillRoundRect(x, y, w, h, radius, false);
    thickRoundRect(d, x, y, w, h, radius, 3, true);
  }
}

void pill(AppCanvas& d, const int x, const int y, const int w, const int h, const int permille, const bool black) {
  const int r = h / 2;
  d.fillRoundRect(x, y, w, h, r, !black);
  const int p = std::max(0, std::min(1000, permille));
  const int fw = static_cast<int>(static_cast<int64_t>(w) * p / 1000);
  if (fw > 0) d.fillRoundRect(x, y, std::max(fw, h), h, r, black);
  thickRoundRect(d, x, y, w, h, r, std::max(2, h / 6 + 1), black);
}

void volumeBar(AppCanvas& d, const int x, const int y, const int w, const int h, const int percent, const bool black) {
  const int r = h / 2;
  const int p = std::max(0, std::min(100, percent));
  d.fillRoundRect(x, y, w, h, r, !black);
  const int fw = w * p / 100;
  if (fw > 0) d.fillRoundRect(x, y, std::max(fw, h), h, r, black);
  thickRoundRect(d, x, y, w, h, r, 2, black);
}

void volumeCard(AppCanvas& d, const int cx, const int y, const int percent) {
  const int x = cx - kVolumeCardW / 2;
  // A white margin keeps the card clear of whatever is under it.
  d.fillRoundRect(x - 4, y - 4, kVolumeCardW + 8, kVolumeCardH + 8, 18, false);
  d.fillRoundRect(x, y, kVolumeCardW, kVolumeCardH, 14, false);
  thickRoundRect(d, x, y, kVolumeCardW, kVolumeCardH, 14, 3, true);
  icon(d, Icon::Speaker, x + 24, y + 18, 28);
  const Face f = sansLarge();
  const int lh = lineHeight(d, f);
  const int ty = y + 18 + 14 - lh / 2;
  text(d, f, x + 62, ty, tr(STR_AUDIO_VOLUME));
  char buf[12];
  snprintf(buf, sizeof(buf), "%d%%", percent);
  textRight(d, f, x + kVolumeCardW - 24, ty, buf);
  volumeBar(d, x + 24, y + 64, kVolumeCardW - 48, 16, percent);
}

void icon(AppCanvas& d, const Icon which, const int x, const int y, const int size, const bool black) {
  const float s = size / 24.0f;
  switch (which) {
    case Icon::Play:
      tri(d, x, y, s, 7, 4, 20, 12, 7, 20, black);
      return;
    case Icon::Pause:
      box(d, x, y, s, 5.5f, 4, 4.6f, 16, black);
      box(d, x, y, s, 13.9f, 4, 4.6f, 16, black);
      return;
    case Icon::PlayPause:
      tri(d, x, y, s, 2, 5, 11, 12, 2, 19, black);
      box(d, x, y, s, 13.5f, 5, 3.2f, 14, black);
      box(d, x, y, s, 19, 5, 3.2f, 14, black);
      return;
    case Icon::Prev:
      box(d, x, y, s, 3.5f, 5, 3, 14, black);
      tri(d, x, y, s, 12.5f, 5, 6.5f, 12, 12.5f, 19, black);
      tri(d, x, y, s, 20.5f, 5, 14.5f, 12, 20.5f, 19, black);
      return;
    case Icon::Next:
      box(d, x, y, s, 17.5f, 5, 3, 14, black);
      tri(d, x, y, s, 11.5f, 5, 17.5f, 12, 11.5f, 19, black);
      tri(d, x, y, s, 3.5f, 5, 9.5f, 12, 3.5f, 19, black);
      return;
    case Icon::PrevChapter:
      box(d, x, y, s, 4, 5, 3, 14, black);
      tri(d, x, y, s, 20, 5, 8.5f, 12, 20, 19, black);
      return;
    case Icon::NextChapter:
      box(d, x, y, s, 17, 5, 3, 14, black);
      tri(d, x, y, s, 4, 5, 15.5f, 12, 4, 19, black);
      return;
    case Icon::Back30:
      round30(d, x, y, size, false, black);
      return;
    case Icon::Fwd30:
      round30(d, x, y, size, true, black);
      return;
    case Icon::ChevronLeft: {
      const float p[] = {15, 4, 7, 12, 15, 20};
      poly(d, x, y, s, p, 3, 3, black);
      return;
    }
    case Icon::ChevronRight: {
      const float p[] = {9, 4, 17, 12, 9, 20};
      poly(d, x, y, s, p, 3, 3, black);
      return;
    }
    case Icon::Shuffle: {
      const float a[] = {3, 7, 7, 7, 10, 8.5f, 12, 12, 14, 15.5f, 17, 17, 19, 17};
      const float b[] = {3, 17, 7, 17, 10, 15.5f, 12, 12, 14, 8.5f, 17, 7, 19, 7};
      poly(d, x, y, s, a, 7, 2.4f, black);
      poly(d, x, y, s, b, 7, 2.4f, black);
      tri(d, x, y, s, 18, 3.5f, 22.5f, 7, 18, 10.5f, black);
      tri(d, x, y, s, 18, 13.5f, 22.5f, 17, 18, 20.5f, black);
      return;
    }
    case Icon::Repeat: {
      const float a[] = {4, 12, 4, 9, 6, 7, 17, 7};
      const float b[] = {20, 12, 20, 15, 18, 17, 7, 17};
      poly(d, x, y, s, a, 4, 2.4f, black);
      poly(d, x, y, s, b, 4, 2.4f, black);
      tri(d, x, y, s, 16.5f, 3.5f, 21, 7, 16.5f, 10.5f, black);
      tri(d, x, y, s, 7.5f, 13.5f, 3, 17, 7.5f, 20.5f, black);
      return;
    }
    case Icon::Speaker: {
      box(d, x, y, s, 3, 9, 4, 6, black);
      tri(d, x, y, s, 7, 9, 13, 4, 13, 20, black);
      tri(d, x, y, s, 7, 9, 13, 20, 7, 15, black);
      const int cx = x + px(12, s);
      const int cy = y + px(12, s);
      const auto right = [](const int dx, const int dy) { return dx > 0 && std::abs(dy) * 10 < dx * 14; };
      arc(d, cx, cy, 5.0f * s, std::max(2.0f, 2.2f * s), right, black);
      arc(d, cx, cy, 9.0f * s, std::max(2.0f, 2.2f * s), right, black);
      return;
    }
    case Icon::Headphones: {
      const int cx = x + px(12, s);
      const int cy = y + px(12, s);
      arc(d, cx, cy, 8.0f * s + 1, std::max(2.0f, 2.4f * s), [](int, const int dy) { return dy <= 0; }, black);
      box(d, x, y, s, 4 - 1.2f, 12, 2.4f, 3, black);
      box(d, x, y, s, 20 - 1.2f, 12, 2.4f, 3, black);
      d.fillRoundRect(x + px(3, s), y + px(14, s), px(5, s), px(7, s), std::max(1, px(1.5f, s)), black);
      d.fillRoundRect(x + px(16, s), y + px(14, s), px(5, s), px(7, s), std::max(1, px(1.5f, s)), black);
      return;
    }
    case Icon::Note:
      d.fillCircle(x + px(8, s), y + px(18, s), std::max(2, px(3.5f, s)), black);
      box(d, x, y, s, 10.2f, 4, 2.4f, 14, black);
      tri(d, x, y, s, 12.6f, 4, 18.6f, 10, 12.6f, 7.5f, black);
      return;
    case Icon::Person:
      d.fillCircle(x + px(12, s), y + px(8, s), std::max(2, px(4, s)), black);
      d.fillRoundRect(x + px(4, s), y + px(13.5f, s), px(16, s), px(7.5f, s), std::max(1, px(4, s)), black);
      return;
    case Icon::Album:
      thickRoundRect(d, x + px(3, s), y + px(3, s), px(18, s), px(18, s), std::max(1, px(2, s)),
                     std::max(2, px(2.4f, s)), black);
      ring(d, x + px(12, s), y + px(12, s), std::max(3, px(4.5f, s)), std::max(2, px(2.4f, s)), black);
      return;
    case Icon::Playlist:
      box(d, x, y, s, 3, 5, 11, 2.4f, black);
      box(d, x, y, s, 3, 10, 11, 2.4f, black);
      box(d, x, y, s, 3, 15, 7, 2.4f, black);
      d.fillCircle(x + px(16, s), y + px(18.5f, s), std::max(2, px(2.6f, s)), black);
      box(d, x, y, s, 17.6f, 7, 2.2f, 11.5f, black);
      return;
    case Icon::Gear: {
      const int cx = x + px(12, s);
      const int cy = y + px(12, s);
      ring(d, cx, cy, std::max(4, px(7.5f, s)), std::max(2, px(2.6f, s)), black);
      for (int i = 0; i < 8; i++) {
        const float a = i * kPi / 4;
        const int tx = cx + static_cast<int>(lroundf(cosf(a) * 8.5f * s));
        const int ty = cy + static_cast<int>(lroundf(sinf(a) * 8.5f * s));
        const int h = std::max(2, px(1.6f, s));
        d.fillRect(tx - h, ty - h, 2 * h, 2 * h, black);
      }
      return;
    }
    case Icon::Moon:
      // A disc less a smaller one up and to its right, set pixel by pixel (its edge has no steps from two filled
      // circles). Widest about 7 of the 24 units; the horns thin to a point.
      for (int row = 0; row < size; row++) {
        for (int col = 0; col < size; col++) {
          const float u = (col + 0.5f) / s;
          const float v = (row + 0.5f) / s;
          const float inDisc = (u - 12.0f) * (u - 12.0f) + (v - 12.0f) * (v - 12.0f);
          const float inBite = (u - 16.2f) * (u - 16.2f) + (v - 8.4f) * (v - 8.4f);
          if (inDisc <= 9.5f * 9.5f && inBite > 8.2f * 8.2f) d.drawPixel(x + col, y + row, black);
        }
      }
      return;
  }
}

bool cover(AppCanvas& d, const audio::CoverRef& ref, const int x, const int y, const int size, const bool create,
           const audio::blankart::Kind kind) {
  char path[128];
  bool drawn = false;
  if (audio::cover::thumbnail(ref, size, path, sizeof(path), create)) {
    d.fillRect(x, y, size, size, false);
    drawn = d.drawBmpFile(path, x, y, size, size);
  }
  if (!drawn) {
    // No picture: a grey tile with a white sign for what the item is.
    dither(d, x, y, size, size, 2);
    audio::blankart::drawSign(kind, x, y, size, [&](const int px, const int py) { d.drawPixel(px, py, false); });
  }
  thickRect(d, x, y, size, size, size >= 60 ? 3 : 2, true);
  return drawn || !ref.valid();
}

void noteNoCover(AppCanvas&, const audio::NowPlaying& np, const int size) {
  char path[128];
  if (np.cover.valid() && audio::cover::thumbnail(np.cover, size, path, sizeof(path), false)) return;
  audio::cover::logNone("player", np.cover, np.bookPath);
}

void battery(AppCanvas& d, const int x, const int y, const int w, const int h, const int percent, const bool black) {
  thickRoundRect(d, x, y, w - 3, h, 2, 2, black);
  const int inner = w - 3 - 6;
  const int fill = std::max(0, std::min(inner, inner * percent / 100));
  if (fill > 0) d.fillRect(x + 3, y + 3, fill, h - 6, black);
  d.fillRect(x + w - 3, y + h / 3, 3, h / 3 + 1, black);
}

int batteryPercent() { return powerManager.getBatteryPercentage(); }

void clock(const uint32_t ms, char* out, const size_t cap) {
  const uint32_t s = ms / 1000;
  if (s >= 3600) {
    snprintf(out, cap, "%lu:%02lu:%02lu", static_cast<unsigned long>(s / 3600), static_cast<unsigned long>(s / 60 % 60),
             static_cast<unsigned long>(s % 60));
  } else {
    snprintf(out, cap, "%lu:%02lu", static_cast<unsigned long>(s / 60), static_cast<unsigned long>(s % 60));
  }
}

void remaining(const uint32_t ms, char* out, const size_t cap) {
  char t[24];
  clock(ms, t, sizeof(t));
  snprintf(out, cap, "\xE2\x80\x93%s", t);  // en dash (the faces have no U+2212)
}

audio::rules::DurationWords durationWords() {
  return {tr(STR_CF_TILE_MIN_FORMAT), tr(STR_CF_TILE_HOURS_FORMAT), tr(STR_AUDIO_LEFT_FORMAT)};
}

void hoursMinutes(const uint32_t ms, char* out, const size_t cap) {
  const uint32_t m = (ms + 30000) / 60000;
  if (m >= 60) {
    snprintf(out, cap, "%lu h %02lu m", static_cast<unsigned long>(m / 60), static_cast<unsigned long>(m % 60));
  } else {
    snprintf(out, cap, "%lu m", static_cast<unsigned long>(m));
  }
}

// --- Shared behaviour of the two audio apps --------------------------------

void CoverMaker::want(const audio::CoverRef& ref, const int size) {
  if (!ref.valid()) return;
  uint32_t key = 2166136261u;
  const auto mix = [&key](const void* p, const size_t n) {
    for (size_t i = 0; i < n; i++) {
      key ^= static_cast<const uint8_t*>(p)[i];
      key *= 16777619u;
    }
  };
  mix(ref.path, strlen(ref.path));
  mix(&ref.offset, sizeof(ref.offset));
  mix(&size, sizeof(size));
  if (std::find(tried_.begin(), tried_.end(), key) != tried_.end()) return;
  for (const Item& item : queue_) {
    if (item.key == key) return;
  }
  queue_.push_back(Item{key, ref, size});
}

bool CoverMaker::tick() {
  if (queue_.empty()) return false;
  // Making a cover reads and writes the card the decoder also reads. c.9.9: while sound plays it waited until the
  // ring held half its size. c.9.10.2 (c10.log: a 3.6 s hold of the card by one write, just after a skip, emptied
  // a ring that had passed that gate): three quarters, here before the job begins and again inside it before
  // every write (audio::CoverGate, cover::thumbnail()).
  {
    uint32_t ringMs = 0;
    uint32_t needMs = 0;
    if (!audio::cover::cardWorkAllowed(&ringMs, &needMs)) {
      if (!deferred_) {
        deferred_ = true;
        audio::log::line("cover work deferred: the audio ring holds %u ms, %u ms needed", static_cast<unsigned>(ringMs),
                         static_cast<unsigned>(needMs));
      }
      return false;
    }
    deferred_ = false;
  }
  if (!audio::cover::pacedNow()) return false;  // 7a-20: one at a time beside the sound, spaced, none after a strain
  Item item = queue_.back();
  queue_.pop_back();
  if (tried_.size() >= 512) tried_.clear();
  tried_.push_back(item.key);
  char path[128];
  if (!audio::cover::thumbnail(item.ref, item.size, path, sizeof(path), false)) {
    const uint32_t t0 = millis();
    made_ |= audio::cover::thumbnail(item.ref, item.size, path, sizeof(path), true);
    audio::cover::stepDone("a thumbnail made (the picture decoded, its 1-bit copy written)", millis() - t0);
    // Put off for the audio ring: once more, when the ring allows (then it waits for the screen to ask again).
    if (audio::cover::wasPutOff() && !item.retried) {
      item.retried = true;
      queue_.push_back(item);
    }
  }
  if (!queue_.empty()) return false;
  const bool redraw = made_;
  made_ = false;
  return redraw;
}

void VolumeKeys::key(const int direction, const bool repeat) {
  audio::Player& p = audio::Player::get();
  const auto shown = [&p] { return p.volume() < 0 ? static_cast<int>(audio::settings().bookStartVolume) : p.volume(); };
  const int before = shown();
  p.volumeStep(direction * 5);
  const int now = shown();
  // One line per step (not for a held key resting at 0 or 100 %).
  if (now != before || !repeat) {
    audio::log::line("key %s%s: volume %d%% -> %d%%", direction > 0 ? "up" : "down", repeat ? " (repeat)" : "", before,
                     now);
  }
  cardUntilMs_ = static_cast<uint32_t>(millis()) + kVolumeCardMs;
  redraw_.note();
}

bool VolumeKeys::cardTimeUp() const {
  return static_cast<int32_t>(static_cast<uint32_t>(millis()) - cardUntilMs_.load()) >= 0;
}

}  // namespace apps::audioui

#endif  // CROSSFADE_AUDIO
