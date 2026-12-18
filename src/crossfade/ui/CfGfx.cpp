#include "CfGfx.h"

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include <BidiUtils.h>
#include <CosmosCase.h>
#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <I18n.h>
#include <esp_heap_caps.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace cf {

namespace {

// 4x4 ordered dither: a pixel is ink when its threshold is below the level (0..16).
constexpr uint8_t kBayer[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};

#ifdef SIMULATOR
// Simulator only, for comparing looks in screenshots (never on a device):
//   CF_PREVIEW_CUT=<n>   no dither: a level of n or more is solid ink, anything lighter is left out. Three shots at
//                        16, 8 and 1 stack into a picture of the panel's own four greys.
//   CF_PREVIEW_BLACK=1   secondary text (every face but the Home words) in black.
int previewCut() {
  static const int cut = [] {
    const char* v = getenv("CF_PREVIEW_CUT");
    return v ? atoi(v) : 0;
  }();
  return cut;
}
bool previewBlack() {
  static const bool on = getenv("CF_PREVIEW_BLACK") != nullptr;
  return on;
}
#else
constexpr int previewCut() { return 0; }
constexpr bool previewBlack() { return false; }
#endif

// 3x3 ordered dither for the ninths scale: a pixel is ink when its threshold is below the level (1..8).
constexpr uint8_t kThree[3][3] = {{0, 7, 3}, {6, 5, 2}, {4, 1, 8}};

inline bool inked(const int x, const int y, const uint8_t level) {
  if (level >= kEighthsBase) return kBayer[y & 3][x & 3] < 2 * (level - kEighthsBase);  // 7a-23: unsnapped
  if (level >= kNinthsBase) return kThree[y % 3][x % 3] < level - kNinthsBase;
  if (previewCut() > 0) return level >= previewCut();
  // Only 25, 50 and 75 % are drawn: at those levels this matrix repeats every 2 pixels (one in four, a
  // checkerboard, three in four), the finest grain the panel has. Any level between needs the full 4 pixel
  // period, which shows as a texture on the Picco (owner, 5c).
  const uint8_t snapped = level >= 14 ? 16 : level >= 10 ? 12 : level >= 6 ? 8 : level >= 1 ? 4 : 0;
#ifdef SIMULATOR
  static const bool noSnap = getenv("CF_PREVIEW_NOSNAP") != nullptr;  // simulator only: every level, for comparing
  if (noSnap) return kBayer[y & 3][x & 3] < level;
#endif
  return kBayer[y & 3][x & 3] < snapped;
}

// --- The panel's own greys -----------------------------------------------------------------------------------------
// A grey pixel is black in the frame and marked in one of two masks the size of the frame. Once the frame is on the
// panel the masks go out as the two planes of the grey pass, which lightens just those pixels. A pixel painted white
// afterwards by plain renderer calls drops out by itself (only black frame pixels are sent); one painted black by
// plain renderer calls would stay grey, so ink over a grey ground goes through this file's calls, which unmark it.
enum class Band : uint8_t { Paper, Light, Dark, Ink };
constexpr Band bandOf(const uint8_t level) {
  if (level >= kEighthsBase) return bandOf(static_cast<uint8_t>(2 * (level - kEighthsBase)));  // as sixteenths
  if (level >= kNinthsBase) return level - kNinthsBase >= 8 ? Band::Ink : level - kNinthsBase >= 5 ? Band::Dark : Band::Light;
  return level >= 14 ? Band::Ink : level >= 8 ? Band::Dark : level >= 1 ? Band::Light : Band::Paper;
}

class Greys final : public GfxRenderer::GreyOverlay {
 public:
  void cleared() override {
    if (!any_) return;
    memset(dark_, 0, n_);
    memset(light_, 0, n_);
    any_ = false;
  }
  bool pending() const override { return any_; }
  GreyMode mode = GreyMode::Dither;
  // Grey pixels that are still black in the frame: only those are sent.
  bool someGrey(const uint8_t* fb, const size_t n) const {
    for (size_t i = 0; i < n; ++i) {
      if ((dark_[i] | light_[i]) & static_cast<uint8_t>(~fb[i])) return true;
    }
    return false;
  }
  bool show(const GfxRenderer& r, uint8_t* fb, const size_t n) override {
    if (!any_ || n != n_ || mode != GreyMode::OnePass || !absolute_ || !someGrey(fb, n)) return false;
    // Absolute planes (BitmapHelpers.h grayPlanePixel): a 1 in the first plane for white and dark grey, a 1 in
    // the second for white and light grey; black is 0 in both.
    memcpy(save_, fb, n);
    if (!r.displayGrayscaleBase(HalDisplay::GrayscaleMode::Absolute)) return false;
    for (size_t i = 0; i < n; ++i) fb[i] = save_[i] | dark_[i];
    r.copyGrayscaleLsbBuffers();
    for (size_t i = 0; i < n; ++i) fb[i] = save_[i] | light_[i];
    r.copyGrayscaleMsbBuffers();
    r.displayGrayBuffer();
    memcpy(fb, save_, n);
    r.cleanupGrayscaleWithFrameBuffer();
    return true;
  }
  void shown(const GfxRenderer& r, uint8_t* fb, const size_t n) override {
    if (!any_ || n != n_ || !someGrey(fb, n)) return;
    memcpy(save_, fb, n);
    for (size_t i = 0; i < n; ++i) fb[i] = dark_[i] & static_cast<uint8_t>(~save_[i]);
    r.copyGrayscaleLsbBuffers();
    for (size_t i = 0; i < n; ++i) fb[i] = (dark_[i] | light_[i]) & static_cast<uint8_t>(~save_[i]);
    r.copyGrayscaleMsbBuffers();
    r.displayGrayBuffer();
    memcpy(fb, save_, n);
    r.cleanupGrayscaleWithFrameBuffer();
  }

  // True when greys can be the panel's own now.
  bool active(const GfxRenderer& r) {
#if CF_TRUE_GREYS
    if (!installed_ || mode == GreyMode::Dither || previewCut() > 0 || forcedDither() || display.isInverted())
      return false;
    if (!checked_) {
      checked_ = true;
      absolute_ = r.grayscaleCapabilities(HalDisplay::GrayscaleMode::Absolute).supported();
      supported_ = absolute_ || r.grayscaleCapabilities(HalDisplay::GrayscaleMode::Overlay).supported();
      n_ = r.getBufferSize();
      if (supported_ && n_ > 0) {
        dark_ = static_cast<uint8_t*>(heap_caps_calloc(1, n_, MALLOC_CAP_SPIRAM));
        light_ = static_cast<uint8_t*>(heap_caps_calloc(1, n_, MALLOC_CAP_SPIRAM));
        save_ = static_cast<uint8_t*>(heap_caps_malloc(n_, MALLOC_CAP_SPIRAM));
        supported_ = dark_ && light_ && save_;
      }
    }
    return supported_;
#else
    (void)r;
    return false;
#endif
  }
  void install() { installed_ = true; }

  // Marks (or unmarks) the pixel. A grey is only marked where the frame really is black there (a clipped draw
  // leaves it alone).
  void set(const GfxRenderer& r, const int x, const int y, const Band band) {
    uint32_t i = 0;
    uint8_t m = 0;
    if (!r.panelBit(x, y, i, m)) return;
    const bool grey = (band == Band::Dark || band == Band::Light) && (r.getFrameBuffer()[i] & m) == 0;
    if (!grey && !any_) return;
    if (grey && band == Band::Dark) {
      dark_[i] |= m;
    } else {
      dark_[i] &= static_cast<uint8_t>(~m);
    }
    if (grey && band == Band::Light) {
      light_[i] |= m;
    } else {
      light_[i] &= static_cast<uint8_t>(~m);
    }
    any_ = any_ || grey;
  }
  bool any() const { return any_; }

 private:
  static bool forcedDither() {
#ifdef SIMULATOR
    static const bool on = getenv("CF_PREVIEW_DITHER") != nullptr;  // simulator only: the dither, for comparing
    return on;
#else
    return false;
#endif
  }
  uint8_t* dark_ = nullptr;
  uint8_t* light_ = nullptr;
  uint8_t* save_ = nullptr;
  size_t n_ = 0;
  bool installed_ = false;
  bool checked_ = false;
  bool supported_ = false;
  bool absolute_ = false;
  bool any_ = false;
};

Greys greys;

inline bool framePixelBlack(const GfxRenderer& r, const int x, const int y) {
  uint32_t i = 0;
  uint8_t m = 0;
  return r.panelBit(x, y, i, m) && (r.getFrameBuffer()[i] & m) == 0;
}

// Two snapshots of a text's box for grey text (PSRAM; the largest Home word needs about 3.5 KB each).
constexpr size_t kSnapBytes = 8192;
uint8_t* snapBefore = nullptr;
uint8_t* snapAfter = nullptr;

bool snapshots() {
  if (snapBefore && snapAfter) return true;
  if (!snapBefore) snapBefore = static_cast<uint8_t*>(heap_caps_malloc(kSnapBytes, MALLOC_CAP_SPIRAM));
  if (!snapAfter) snapAfter = static_cast<uint8_t*>(heap_caps_malloc(kSnapBytes, MALLOC_CAP_SPIRAM));
  return snapBefore && snapAfter;
}

// The direction a text is set in (rtl() in CfGfx.h): right to left as a whole when the UI is and the text holds a
// right-to-left letter, else from the text's own first strong letter.
BidiUtils::BidiBaseDir baseDir(const char* s) {
  return rtlText(s) ? BidiUtils::BidiBaseDir::RTL : BidiUtils::BidiBaseDir::AUTO;
}

int advance(const GfxRenderer& r, const Face& f, const char* s) {
  return r.getTextAdvanceX(f.id, s, f.style, f.tracking, baseDir(s));
}

int drawRaw(const GfxRenderer& r, const Face& f, const int x, const int base, const char* s, const bool black) {
  const BidiUtils::BidiBaseDir dir = baseDir(s);
  r.drawText(f.id, x, base - r.getFontAscenderSize(f.id), s, black, f.style, dir, f.tracking);
  return r.getTextAdvanceX(f.id, s, f.style, f.tracking, dir);
}

// Ink a text at a level below kInk: draw it black, then take back the pixels it inked that the dither does not keep.
// Works on the panel bytes of the text's box (GfxRenderer::copyRegionToBuffer), so it needs no pixel reads and
// keeps every pixel that was black before the text. The dither runs in the box's own byte grid.
void drawLevel(const GfxRenderer& r, const Face& f, const int x, const int base, const char* s, const uint8_t level) {
  const int w = advance(r, f, s) + 6;
  const int top = base - r.getFontAscenderSize(f.id);
  const int h = r.getLineHeight(f.id) + 2;
  const int bx = std::max(0, x - 3);
  const int by = std::max(0, top - 1);
  const int bw = std::min(r.getScreenWidth() - bx, w);
  const int bh = std::min(r.getScreenHeight() - by, h);
  if (greys.active(r) && bw > 0 && bh > 0 && static_cast<size_t>(bw) * bh <= kSnapBytes * 8 && snapshots()) {
    // The panel's own grey: draw the text black and mark the pixels it inked (those white before it).
    memset(snapBefore, 0, (static_cast<size_t>(bw) * bh + 7) / 8);
    for (int yy = 0; yy < bh; ++yy) {
      for (int xx = 0; xx < bw; ++xx) {
        if (framePixelBlack(r, bx + xx, by + yy)) {
          const size_t bit = static_cast<size_t>(yy) * bw + xx;
          snapBefore[bit >> 3] |= static_cast<uint8_t>(1u << (bit & 7));
        }
      }
    }
    drawRaw(r, f, x, base, s, true);
    const Band band = bandOf(level);
    for (int yy = 0; yy < bh; ++yy) {
      for (int xx = 0; xx < bw; ++xx) {
        const size_t bit = static_cast<size_t>(yy) * bw + xx;
        if (snapBefore[bit >> 3] & (1u << (bit & 7))) continue;
        if (framePixelBlack(r, bx + xx, by + yy)) greys.set(r, bx + xx, by + yy, band);
      }
    }
    return;
  }
  const size_t n = bw > 0 && bh > 0 ? r.getRegionByteSize(bx, by, bw, bh) : 0;
  if (n == 0 || n > kSnapBytes || !snapshots() || !r.copyRegionToBuffer(bx, by, bw, bh, snapBefore, kSnapBytes)) {
    drawRaw(r, f, x, base, s, true);
    return;
  }
  drawRaw(r, f, x, base, s, true);
  if (!r.copyRegionToBuffer(bx, by, bw, bh, snapAfter, kSnapBytes)) return;
  // Rows of the copy are whole panel rows of the box; their length follows from the panel orientation, so any
  // stride gives a usable dither grid: use the box's rows as copied (n / rows).
  int rows = 1;
  for (const int candidate : {bh, bw}) {
    if (candidate > 0 && n % static_cast<size_t>(candidate) == 0) {
      const size_t stride = n / static_cast<size_t>(candidate);
      const int other = candidate == bh ? bw : bh;
      if (stride * 8 >= static_cast<size_t>(other) && stride * 8 < static_cast<size_t>(other) + 16) {
        rows = candidate;
        break;
      }
    }
  }
  const size_t stride = n / static_cast<size_t>(rows);
  for (int row = 0; row < rows; ++row) {
    for (size_t b = 0; b < stride; ++b) {
      const size_t i = static_cast<size_t>(row) * stride + b;
      const uint8_t newInk = snapBefore[i] & static_cast<uint8_t>(~snapAfter[i]);  // 1 = white before, black now
      if (!newInk) continue;
      uint8_t keep = 0;
      for (int bit = 0; bit < 8; ++bit) {
        if (inked(static_cast<int>(b) * 8 + bit, row, level)) keep |= static_cast<uint8_t>(0x80u >> bit);
      }
      snapAfter[i] |= static_cast<uint8_t>(newInk & ~keep);
    }
  }
  r.copyBufferToRegion(bx, by, bw, bh, snapAfter, kSnapBytes);
}

std::string fitted(const GfxRenderer& r, const Face& f, const char* s, const int maxW) {
  if (maxW <= 0 || r.getTextAdvanceX(f.id, s, f.style, f.tracking) <= maxW) return s;
#ifdef SIMULATOR
  // CF_LOG_CUT=<file>: every text that does not fit and is cut short, one a line (a check of a whole screen set
  // after a font or a translation changes).
  if (const char* path = getenv("CF_LOG_CUT")) {
    if (FILE* log = fopen(path, "a")) {
      fprintf(log, "%d px for %d: %s\n", maxW, r.getTextAdvanceX(f.id, s, f.style, f.tracking), s);
      fclose(log);
    }
  }
#endif
  std::string t = r.truncatedText(f.id, s, maxW, f.style);
  // The renderer shortens without the face's letter spacing: a spaced face (the upper-case labels) is shortened
  // further until it keeps to maxW with it.
  int budget = maxW;
  for (int i = 0; i < 6 && f.tracking != 0 && budget > 0; ++i) {
    const int over = r.getTextAdvanceX(f.id, t.c_str(), f.style, f.tracking) - maxW;
    if (over <= 0) break;
    budget -= over;
    t = r.truncatedText(f.id, s, budget > 0 ? budget : 1, f.style);
  }
  return t;
}

int put(const GfxRenderer& r, const Face& f, const int x, const int base, const char* s, uint8_t level) {
  if (!s || !*s || level == kPaper) return 0;
  // No true greys: small text in black (dithered it is fuzzy); the Home words and fills keep the dither.
  // Every text face is under 34 px (the largest, the Home title at Large, is 33); the page titles and up are not.
  if (f.cssPx < 34 && (level < kInk || level >= kNinthsBase) && !greys.active(r)) level = kInk;
  if (level >= kInk && level < kNinthsBase) return drawRaw(r, f, x, base, s, true);
  drawLevel(r, f, x, base, s, level);
  return advance(r, f, s);
}

}  // namespace

bool rtl() { return I18N.isRtl(); }

bool rtlText(const char* s) { return s && rtl() && BidiUtils::containsRtl(s); }

void installGreys(GfxRenderer& renderer) {
  greys.install();
  renderer.setGreyOverlay(&greys);
}

bool trueGreys(const GfxRenderer& r) { return greys.active(r); }

void setGreyMode(const GreyMode mode) { greys.mode = mode; }

GreyMode greyMode() { return greys.mode; }

bool ditherInk(const int x, const int y, const uint8_t level) { return level >= kInk && level < kNinthsBase ? true : inked(x, y, level); }

void pixel(const GfxRenderer& r, const int x, const int y, const uint8_t level) {
  if (!greys.active(r)) {
    r.drawPixel(x, y, inked(x, y, level));
    return;
  }
  const Band band = bandOf(level);
  r.drawPixel(x, y, band != Band::Paper);
  greys.set(r, x, y, band);
}

int lineBox(const Face& f) { return (f.cssPx * 121 + 50) / 100; }

int baseline(const Face& f, const int lineTop) { return lineTop + (f.cssPx * 969 + 500) / 1000; }

int text(const GfxRenderer& r, const Face& f, const int x, const int base, const char* s, const uint8_t level,
         const int maxW) {
  if (!s || !*s) return 0;
  if (maxW <= 0) return put(r, f, x, base, s, level);
  const std::string t = fitted(r, f, s, maxW);
  return put(r, f, x, base, t.c_str(), level);
}

int textRight(const GfxRenderer& r, const Face& f, const int xRight, const int base, const char* s,
              const uint8_t level, const int maxW) {
  if (!s || !*s) return 0;
  const std::string t = fitted(r, f, s, maxW);
  const int w = textWidth(r, f, t.c_str());
  return put(r, f, xRight - w, base, t.c_str(), level);
}

int textCenter(const GfxRenderer& r, const Face& f, const int cx, const int base, const char* s,
               const uint8_t level, const int maxW) {
  if (!s || !*s) return 0;
  const std::string t = fitted(r, f, s, maxW);
  const int w = textWidth(r, f, t.c_str());
  return put(r, f, cx - w / 2, base, t.c_str(), level);
}

int textAnchored(const GfxRenderer& r, const Face& f, const int x, const int base, const char* s, const uint8_t level,
                 const int ax, const int ay) {
  if (!s || !*s || level == kPaper) return 0;
  if ((level >= kInk && level < kNinthsBase) || greys.active(r)) return put(r, f, x, base, s, level);
  // The text's box, as drawLevel takes it.
  const int adv = advance(r, f, s);
  const int bx = std::max(0, x - 3);
  const int by = std::max(0, base - r.getFontAscenderSize(f.id) - 1);
  const int bw = std::min(r.getScreenWidth() - bx, adv + 6);
  const int bh = std::min(r.getScreenHeight() - by, r.getLineHeight(f.id) + 2);
  if (bw <= 0 || bh <= 0 || static_cast<size_t>(bw) * bh > kSnapBytes * 8 || !snapshots()) {
    return drawRaw(r, f, x, base, s, true);
  }
  // The pixels already black, by screen coordinates (the screen's orientation applies).
  memset(snapBefore, 0, (static_cast<size_t>(bw) * bh + 7) / 8);
  for (int yy = 0; yy < bh; ++yy) {
    for (int xx = 0; xx < bw; ++xx) {
      if (framePixelBlack(r, bx + xx, by + yy)) {
        const size_t bit = static_cast<size_t>(yy) * bw + xx;
        snapBefore[bit >> 3] |= static_cast<uint8_t>(1u << (bit & 7));
      }
    }
  }
  drawRaw(r, f, x, base, s, true);
  // Counted from the anchor; 12 is a whole number of both patterns' periods (2 or 4, and 3), so the phase holds
  // left of and above it too.
  for (int yy = 0; yy < bh; ++yy) {
    for (int xx = 0; xx < bw; ++xx) {
      const size_t bit = static_cast<size_t>(yy) * bw + xx;
      if (snapBefore[bit >> 3] & (1u << (bit & 7))) continue;
      const int px = bx + xx;
      const int py = by + yy;
      if (!framePixelBlack(r, px, py)) continue;
      if (!ditherInk(((px - ax) % 12 + 12) % 12, ((py - ay) % 12 + 12) % 12, level)) r.drawPixel(px, py, false);
    }
  }
  return adv;
}

int textWhite(const GfxRenderer& r, const Face& f, const int x, const int base, const char* s) {
  if (!s || !*s) return 0;
  return drawRaw(r, f, x, base, s, false);
}

int textWhiteIn(const GfxRenderer& r, const Face& f, const int x, const int w, const int base, const char* s,
                const int maxW) {
  if (!s || !*s) return 0;
  const std::string t = fitted(r, f, s, maxW);
  return drawRaw(r, f, x + (w - textWidth(r, f, t.c_str())) / 2, base, t.c_str(), false);
}

int textWidth(const GfxRenderer& r, const Face& f, const char* s) {
  if (!s || !*s) return 0;
  return advance(r, f, s);
}

// 6d: every letter the UI languages have in two cases (cosmos::casing: Latin with its accents, Vietnamese, Cyrillic;
// dotted and dotless i in Turkish and Azerbaijani), not ASCII only ("HORóSCOPO"). A text longer than out ends on a
// whole character (the Arabic UV label was cut inside one). s == out is allowed.
void upper(const char* s, char* out, const int cap) {
  if (cap <= 0) return;
  const char* code = LANGUAGE_CODES[static_cast<uint8_t>(I18N.getLanguage())];
  const bool turkic = code && (strcmp(code, "TR") == 0 || strcmp(code, "AZ") == 0);
  char buf[192];
  int n = 0;
  const int room = std::min<int>(cap, sizeof(buf)) - 1;
  const auto* p = reinterpret_cast<const unsigned char*>(s ? s : "");
  while (*p) {
    int len = *p < 0x80 ? 1 : (*p >> 5) == 6 ? 2 : (*p >> 4) == 14 ? 3 : (*p >> 3) == 30 ? 4 : 1;
    unsigned cp = len == 1 ? *p : *p & (0xFFu >> (len + 1));
    for (int i = 1; i < len; ++i) {
      if ((p[i] & 0xC0) != 0x80) {  // a broken sequence: its bytes go through as they are
        len = i;
        cp = 0xFFFFFFFFu;
        break;
      }
      cp = (cp << 6) | (p[i] & 0x3F);
    }
    char enc[4];
    int en = 0;
    const unsigned u = cp == 0xFFFFFFFFu ? cp : cosmos::casing::upper(cp, turkic);
    if (u == cp) {
      for (; en < len; ++en) enc[en] = static_cast<char>(p[en]);
    } else if (u < 0x80) {
      enc[en++] = static_cast<char>(u);
    } else if (u < 0x800) {
      enc[en++] = static_cast<char>(0xC0 | (u >> 6));
      enc[en++] = static_cast<char>(0x80 | (u & 0x3F));
    } else if (u < 0x10000) {
      enc[en++] = static_cast<char>(0xE0 | (u >> 12));
      enc[en++] = static_cast<char>(0x80 | ((u >> 6) & 0x3F));
      enc[en++] = static_cast<char>(0x80 | (u & 0x3F));
    } else {
      enc[en++] = static_cast<char>(0xF0 | (u >> 18));
      enc[en++] = static_cast<char>(0x80 | ((u >> 12) & 0x3F));
      enc[en++] = static_cast<char>(0x80 | ((u >> 6) & 0x3F));
      enc[en++] = static_cast<char>(0x80 | (u & 0x3F));
    }
    if (n + en > room) break;
    memcpy(buf + n, enc, en);
    n += en;
    p += len;
  }
  memcpy(out, buf, n);
  out[n] = 0;
}

int paragraph(const GfxRenderer& r, const Face& f, const int x, int base, const int maxW, const int step,
              const char* s, const int maxLines, const uint8_t level) {
  if (!s || !*s) return 0;
  const auto lines = r.wrappedText(f.id, s, maxW, maxLines, f.style);
  // Against the right edge when the paragraph itself reads right to left; an English paragraph on a right-to-left
  // screen (the horoscope service's text) keeps its left edge.
  const bool right = rtl() && BidiUtils::containsRtl(s);
  for (const auto& line : lines) {
    put(r, f, right ? x + maxW - advance(r, f, line.c_str()) : x, base, line.c_str(), level);
    base += step;
  }
  return static_cast<int>(lines.size());
}

namespace {
// A line's bytes are copied here to be measured and drawn: on the render task's stack, no heap. A line of the
// content width holds well under this many bytes at the smallest face.
constexpr int kLineCap = 256;

int utf8Back(const char* s, int at) {
  while (at > 0 && (static_cast<unsigned char>(s[at]) & 0xC0) == 0x80) --at;
  return at;
}

int copyLine(char* buf, const char* from, const int len) {
  const int n = std::min(len, kLineCap - 4);  // room for "…" and the end
  memcpy(buf, from, n);
  buf[n] = '\0';
  return n;
}

// The longest start of `from` (at most len bytes) that fits maxW with "…" after it, into buf.
void shortenInto(const GfxRenderer& r, const Face& f, char* buf, const char* from, const int len, const int maxW) {
  static constexpr char kEllipsis[] = "\xE2\x80\xA6";
  const auto take = [&](const int at) {
    int n = at;
    while (n > 0 && from[n - 1] == ' ') --n;
    memcpy(buf, from, n);
    memcpy(buf + n, kEllipsis, sizeof(kEllipsis));
  };
  int lo = 0;  // fits ("…" alone, at the least)
  int hi = std::min(len, kLineCap - 4);
  while (lo < hi) {
    int mid = utf8Back(from, lo + (hi - lo + 1) / 2);
    if (mid <= lo) {
      mid = lo + 1;
      while (mid < len && (static_cast<unsigned char>(from[mid]) & 0xC0) == 0x80) ++mid;
    }
    if (mid > hi) break;
    take(mid);
    if (advance(r, f, buf) <= maxW) {
      lo = mid;
    } else {
      hi = mid - 1;
    }
  }
  take(lo);
}

// paragraph()'s wrap without the heap: each line is the most whole words that fit (a word wider than the line is
// split between letters); when the text runs past the last line, that line ends with "…". draw false only counts.
int wrapRun(const GfxRenderer& r, const Face& f, const int x, int base, const int maxW, const int step, const char* s,
            const int maxLines, const uint8_t level, const bool draw, const bool startEdge = false) {
  if (!s || !*s || maxW <= 0 || maxLines <= 0) return 0;
  const bool right = draw && rtl() && (startEdge || BidiUtils::containsRtl(s));
  // Most texts fit one line: one measure (rows are measured for paging as well as drawn).
  if (!strchr(s, '\n') && strlen(s) < static_cast<size_t>(kLineCap) - 4 && advance(r, f, s) <= maxW) {
    if (draw) put(r, f, right ? x + maxW - advance(r, f, s) : x, base, s, level);
    return 1;
  }
  char buf[kLineCap];
  const char* p = s;
  int lines = 0;
  while (*p && lines < maxLines) {
    while (*p == ' ') ++p;
    if (!*p) break;
    // Whole words while they fit; a newline ends the line.
    const char* fitEnd = nullptr;
    const char* q = p;
    while (true) {
      const char* we = q;
      while (*we && *we != ' ' && *we != '\n') ++we;
      copyLine(buf, p, static_cast<int>(we - p));
      if (advance(r, f, buf) > maxW) break;
      fitEnd = we;
      if (!*we || *we == '\n') break;
      q = we + 1;
      while (*q == ' ') ++q;
      if (!*q || *q == '\n') {
        fitEnd = q;
        break;
      }
    }
    const char* next;
    if (!fitEnd) {
      // One word wider than the line: as many letters as fit (at least one).
      const char* we = p;
      while (*we && *we != ' ' && *we != '\n') ++we;
      int n = utf8Back(p, std::min(static_cast<int>(we - p), kLineCap - 4));
      int fit = 0;
      for (int at = 1; at <= n; ++at) {
        if (at < n && (static_cast<unsigned char>(p[at]) & 0xC0) == 0x80) continue;
        copyLine(buf, p, at);
        if (fit > 0 && advance(r, f, buf) > maxW) break;
        fit = at;
      }
      fitEnd = p + std::max(1, fit);
      next = fitEnd;
    } else {
      next = *fitEnd == '\n' ? fitEnd + 1 : fitEnd;
    }
    const bool more = *next != '\0';
    if (lines == maxLines - 1 && more) {
      // The last line and more to say: as much of the rest as fits, then "…".
      shortenInto(r, f, buf, p, static_cast<int>(strlen(p)), maxW);
    } else {
      int n = static_cast<int>(fitEnd - p);
      while (n > 0 && (p[n - 1] == ' ' || p[n - 1] == '\n')) --n;
      copyLine(buf, p, n);
    }
    if (draw && *buf) put(r, f, right ? x + maxW - advance(r, f, buf) : x, base, buf, level);
    base += step;
    ++lines;
    p = next;
  }
  return lines;
}
}  // namespace

int wrapLines(const GfxRenderer& r, const Face& f, const char* s, const int maxW, const int maxLines) {
  return wrapRun(r, f, 0, 0, maxW, 0, s, maxLines, kInk, false);
}

int wrapText(const GfxRenderer& r, const Face& f, const int x, const int base, const int maxW, const int step,
             const char* s, const int maxLines, const uint8_t level, const bool startEdge) {
  return wrapRun(r, f, x, base, maxW, step, s, maxLines, level, true, startEdge);
}

void veil(const GfxRenderer& r, const int x, const int y, const int w, const int h) {
  if (w <= 0 || h <= 0 || greys.active(r)) return;
  const int x1 = std::min(x + w, r.getScreenWidth());
  const int y1 = std::min(y + h, r.getScreenHeight());
  for (int yy = std::max(0, y); yy < y1; ++yy) {
    for (int xx = std::max(0, x) + ((std::max(0, x) + yy + 1) & 1); xx < x1; xx += 2) r.drawPixel(xx, yy, false);
  }
}

void fill(const GfxRenderer& r, const int x, const int y, const int w, const int h, const uint8_t level) {
  if (w <= 0 || h <= 0) return;
  if (level >= kInk || level == kPaper) {
    r.fillRect(x, y, w, h, level >= kInk);
    // Over grey pixels of this frame: they are plain black or white now.
    if (greys.any() && greys.active(r)) {
      for (int yy = y; yy < y + h; ++yy) {
        for (int xx = x; xx < x + w; ++xx) greys.set(r, xx, yy, level >= kInk ? Band::Ink : Band::Paper);
      }
    }
    return;
  }
  for (int yy = y; yy < y + h; ++yy) {
    for (int xx = x; xx < x + w; ++xx) pixel(r, xx, yy, level);
  }
}

void meter(const GfxRenderer& r, const int x, const int y, const int w, const int percent) {
  if (w <= 0) return;
  const int p = percent < 0 ? 0 : percent > 100 ? 100 : percent;
  fill(r, x, y + 2, w, 1, kInk);
  fill(r, x, y, (w * p + 50) / 100, 5, kInk);
}

void frame(const GfxRenderer& r, const int x, const int y, const int w, const int h, const int t,
           const uint8_t level) {
  fill(r, x, y, w, t, level);
  fill(r, x, y + h - t, w, t, level);
  fill(r, x, y + t, t, h - 2 * t, level);
  fill(r, x + w - t, y + t, t, h - 2 * t, level);
}

void hairline(const GfxRenderer& r, const int x, const int y, const int w) {
  if (greys.active(r)) {
    for (int xx = x; xx < x + w; ++xx) pixel(r, xx, y, kLight);
    return;
  }
  for (int xx = x; xx < x + w; ++xx) r.drawPixel(xx, y, previewCut() > 0 ? previewCut() <= kLight : ((xx + y) & 1) == 0);
}

void stroke(const GfxRenderer& r, const int x0, const int y0, const int x1, const int y1, const int t,
            const bool black) {
  r.drawLine(x0, y0, x1, y1, t, black);
}

namespace {

// A grey stroke for the back chevron: draw it, then thin it with the dither like text.
void polyline(const GfxRenderer& r, const int* pts, const int n, const int t, const uint8_t level) {
  if (level >= kInk) {
    for (int i = 0; i + 1 < n; ++i) r.drawLine(pts[2 * i], pts[2 * i + 1], pts[2 * i + 2], pts[2 * i + 3], t, true);
    return;
  }
  // Collect the stroke's pixels by drawing into a tiny mask: walk each segment with a t x t pen.
  for (int i = 0; i + 1 < n; ++i) {
    const int ax = pts[2 * i], ay = pts[2 * i + 1], bx = pts[2 * i + 2], by = pts[2 * i + 3];
    const int steps = std::max(std::abs(bx - ax), std::abs(by - ay)) * 2 + 1;
    for (int s = 0; s <= steps; ++s) {
      const float u = static_cast<float>(s) / static_cast<float>(steps);
      const int px = static_cast<int>(lroundf(ax + (bx - ax) * u));
      const int py = static_cast<int>(lroundf(ay + (by - ay) * u));
      for (int dy = 0; dy < t; ++dy)
        for (int dx = 0; dx < t; ++dx)
          if (greys.active(r)) {
            pixel(r, px + dx, py + dy, level);
          } else if (inked(px + dx, py + dy, level)) {
            r.drawPixel(px + dx, py + dy, true);
          }
    }
  }
}

// Ring pixels between radius r - t and r whose angle (degrees, 0 = right, 90 = down) passes keep.
template <typename Keep>
void ring(const GfxRenderer& r, const float cx, const float cy, const float rad, const float t, Keep keep,
          const bool black) {
  const int ri = static_cast<int>(ceilf(rad)) + 1;
  for (int dy = -ri; dy <= ri; ++dy) {
    for (int dx = -ri; dx <= ri; ++dx) {
      const float px = floorf(cx) + dx + 0.5f - cx;
      const float py = floorf(cy) + dy + 0.5f - cy;
      const float d = sqrtf(px * px + py * py);
      if (d > rad || d < rad - t) continue;
      float a = atan2f(py, px) * 57.29578f;
      if (a < 0) a += 360.0f;
      if (keep(a)) r.drawPixel(static_cast<int>(floorf(cx)) + dx, static_cast<int>(floorf(cy)) + dy, black);
    }
  }
}

// Icon coordinates are the mock-ups' 24-unit viewBox drawn at 26 px.
struct Box {
  int x, y;
  float s;
  int X(const float v) const { return x + static_cast<int>(lroundf(v * s)); }
  int Y(const float v) const { return y + static_cast<int>(lroundf(v * s)); }
};

}  // namespace

void chevronRight(const GfxRenderer& r, const int x, const int y, const uint8_t level) {
  const int pts[] = {x + 2, y + 1, x + 8, y + 8, x + 2, y + 15};
  polyline(r, pts, 3, 2, level);
}

void chevronLeft(const GfxRenderer& r, const int x, const int y, const uint8_t level) {
  const int pts[] = {x + 8, y + 1, x + 2, y + 8, x + 8, y + 15};
  polyline(r, pts, 3, 2, level);
}

void pauseIcon(const GfxRenderer& r, const int x, const int y, const bool black) {
  r.fillRect(x + 4, y + 3, 5, 16, black);
  r.fillRect(x + 13, y + 3, 5, 16, black);
}

void playIcon(const GfxRenderer& r, const int x, const int y, const bool black) {
  const int xs[] = {x + 5, x + 5, x + 19};
  const int ys[] = {y + 3, y + 19, y + 11};
  r.fillPolygon(xs, ys, 3, black);
}

void refreshIcon(const GfxRenderer& r, const int x, const int y, const bool black, const int size) {
  const Box b{x, y, static_cast<float>(size) / 24.0f};
  const float c = 12.0f * b.s;
  // Two arcs of r = 8 (stroke 2.2), top half and bottom half, each ending in an arrow corner.
  ring(r, x + c, y + c, 9.2f * b.s, 2.4f, [](const float a) { return a >= 180.0f && a <= 320.0f; }, black);
  ring(r, x + c, y + c, 9.2f * b.s, 2.4f, [](const float a) { return a <= 140.0f; }, black);
  stroke(r, b.X(20), b.Y(4), b.X(20), b.Y(9), 2, black);
  stroke(r, b.X(20), b.Y(9), b.X(15), b.Y(9), 2, black);
  stroke(r, b.X(4), b.Y(20), b.X(4), b.Y(15), 2, black);
  stroke(r, b.X(4), b.Y(15), b.X(9), b.Y(15), 2, black);
}

void moonIcon(const GfxRenderer& r, const int x, const int y, const bool black, const int size) {
  const float s = static_cast<float>(size) / 24.0f;
  const float c1x = 12.64f * s, c1y = 11.36f * s, c2x = 16.86f * s, c2y = 7.14f * s, rad = 8.0f * s, t = 2.4f;
  for (int py = 0; py < size; ++py) {
    for (int px = 0; px < size; ++px) {
      const float fx = px + 0.5f, fy = py + 0.5f;
      const float d1 = sqrtf((fx - c1x) * (fx - c1x) + (fy - c1y) * (fy - c1y));
      const float d2 = sqrtf((fx - c2x) * (fx - c2x) + (fy - c2y) * (fy - c2y));
      if (d1 > rad + t / 2 || d2 < rad - t / 2) continue;
      const bool edge = d1 >= rad - t / 2 || d2 <= rad + t / 2;
      if (edge) r.drawPixel(x + px, y + py, black);
    }
  }
}

void sunIcon(const GfxRenderer& r, const int x, const int y, const bool black, const int size) {
  const Box b{x, y, static_cast<float>(size) / 24.0f};
  ring(r, x + 12.0f * b.s, y + 12.0f * b.s, 5.1f * b.s, 2.4f, [](float) { return true; }, black);
  stroke(r, b.X(12), b.Y(2), b.X(12), b.Y(5), 2, black);
  stroke(r, b.X(12), b.Y(19), b.X(12), b.Y(22), 2, black);
  stroke(r, b.X(2), b.Y(12), b.X(5), b.Y(12), 2, black);
  stroke(r, b.X(19), b.Y(12), b.X(22), b.Y(12), 2, black);
  stroke(r, b.X(4.9f), b.Y(4.9f), b.X(7), b.Y(7), 2, black);
  stroke(r, b.X(17), b.Y(17), b.X(19.1f), b.Y(19.1f), 2, black);
  stroke(r, b.X(4.9f), b.Y(19.1f), b.X(7), b.Y(17), 2, black);
  stroke(r, b.X(17), b.Y(7), b.X(19.1f), b.Y(4.9f), 2, black);
}

void slidersIcon(const GfxRenderer& r, const int x, const int y, const bool black, const int size) {
  const Box b{x, y, static_cast<float>(size) / 24.0f};
  stroke(r, b.X(4), b.Y(7), b.X(13), b.Y(7), 2, black);
  stroke(r, b.X(19), b.Y(7), b.X(20), b.Y(7), 2, black);
  stroke(r, b.X(4), b.Y(17), b.X(5), b.Y(17), 2, black);
  stroke(r, b.X(11), b.Y(17), b.X(20), b.Y(17), 2, black);
  ring(r, x + 16.0f * b.s, y + 7.0f * b.s, 3.7f * b.s, 2.4f, [](float) { return true; }, black);
  ring(r, x + 8.0f * b.s, y + 17.0f * b.s, 3.7f * b.s, 2.4f, [](float) { return true; }, black);
}

void noteIcon(const GfxRenderer& r, const int x, const int y, const int size, const bool black) {
  // The mock-up's note: "M9 4v11.2A3.2 3.2 0 1 0 11 18V8h7v5.2A3.2 3.2 0 1 0 20 16V4z" (24 units).
  const float s = static_cast<float>(size) / 24.0f;
  const auto X = [&](const float v) { return x + static_cast<int>(lroundf(v * s)); };
  const auto Y = [&](const float v) { return y + static_cast<int>(lroundf(v * s)); };
  r.fillRect(X(9), Y(4), std::max(1, X(20) - X(9)), std::max(1, Y(8) - Y(4)), black);   // beam
  r.fillRect(X(9), Y(4), std::max(1, X(11) - X(9)), std::max(1, Y(18) - Y(4)), black);  // left stem
  r.fillRect(X(18), Y(4), std::max(1, X(20) - X(18)), std::max(1, Y(16) - Y(4)), black);
  disc(r, X(7.8f), Y(18), static_cast<int>(lroundf(3.2f * s)), black);
  disc(r, X(16.8f), Y(16), static_cast<int>(lroundf(3.2f * s)), black);
}

void disc(const GfxRenderer& r, const int cx, const int cy, const int radius, const bool black) {
  for (int dy = -radius; dy <= radius; ++dy) {
    for (int dx = -radius; dx <= radius; ++dx) {
      if (dx * dx + dy * dy <= radius * radius + radius) r.drawPixel(cx + dx, cy + dy, black);
    }
  }
}

}  // namespace cf

#endif  // CROSSFADE_AUDIO
