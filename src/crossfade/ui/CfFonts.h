#pragma once

// The CrossFade theme's type faces: Inter (lib/EpdFont/scripts/convert-crossfade-fonts.sh), built in, 1-bit. The
// sizes below are the mock-ups' CSS sizes, which name each role. Every role that follows the text size is drawn
// larger: since 6m one, two or three Inter sizes (about 2 px each) over its 6l Medium size for Small, Medium and
// Large (the script's table). A face's cssPx is the em of the font it was given, not the mock-up's size.
// Characters Inter lacks come from the Ubuntu UI fonts.

#include <EpdFontFamily.h>

#include <cstdint>

#include "CfFontIds.h"

class GfxRenderer;

namespace cf {

struct Face {
  int id;
  EpdFontFamily::Style style;
  int8_t tracking;  // whole pixels between letters (CSS letter-spacing at this size, rounded)
  uint8_t cssPx;    // the font's em in px: the line box and baseline are placed for it
};

namespace face {
// 13 px 700, uppercase, +0.06 em: section labels ("DEVICE", "BRIGHTNESS").
Face label();
// 13 px 600: quick panel tile captions, the segmented "A" at its smallest.
Face caption();
// 15 px 400 / 600, and 600 uppercase +0.06 em: the smallest lines of the Home tiles and pages (a chance of rain,
// "17:16 · 1/2", "WEATHER · NEW YORK", the Index's row numbers). One size under the labels above.
Face small();
Face smallStrong();
Face smallLabel();
// 15 px 600, +0.1 em: the Index's kind tags ("MUSIC").
Face tag();
// 19 px 700 / 400, +0.1 em: the Index masthead's weekday and month.
Face spacedStrong();
Face spaced();
// 84 px 800, digits only: the Index masthead's day number. Does not change with the text size.
Face dayNumber();
// 12 px 500: the author line on a cover placeholder.
Face tiny();
// 14 px 600 (top bar: time, battery percentage), 14 px 400 (subtitles, notes).
Face status();
Face note();
// 15 px 400 / 500 / 600: now-playing line, back link, buttons and segments.
Face body();
Face bodyMedium();
Face bodyStrong();
// 17 px 500 row label, 17 px 400 row value.
Face rowLabel();
Face rowValue();
// 19 px 600: list row titles (More, Settings).
Face rowTitle();
// 19 px 700: the title on a cover placeholder.
Face coverTitle();
// 20 px 700: card titles ("Zen Air Plus", "CrossFade Reader").
Face cardTitle();
// 22 px 700, -0.015 em: the Home title under the carousel.
Face homeTitle();
// 34 px 800, -0.02 em: page titles.
Face pageTitle();
// 38 px 800: the Home word menu. The mock-up asks for -0.03 em, but the dithered grey words run together at
// that spacing on the panel, so the letters sit 1 px apart instead.
Face menuWord();
// The face `steps` sizes under `f`, same weight and spacing (the smallest stays the smallest). The faces that do
// not follow the text size (page titles, the Home words, the day number) come back as they are.
Face smaller(const Face& f, int steps);

// The three Inter cuts: medium (8 to 13 pt), semibold (8 to 14 pt) and bold (13 to 16 pt; under 13 pt the semibold).
enum class Cut : uint8_t { Medium, Semi, Bold };
// A face at a fixed point size that does not follow the text size (the tiles sleep screen sets its own sizes, at
// 150 dpi: 8 pt is 17 px, each point about 2 px more). A size off its cut's ladder is the ladder's end.
Face fixed(int pt, Cut cut, int8_t tracking = 0);

// While one lives, every face that follows the text size comes back `steps` sizes larger, up to the largest there
// is (Home and its quick panel on a larger screen: ui::Scale::fontStep). Render task only; the faces are as before
// once it ends. The faces with no larger size (page titles, the Home words, the day number) do not change.
class SizeUp {
 public:
  explicit SizeUp(int steps);
  ~SizeUp();
  SizeUp(const SizeUp&) = delete;
  SizeUp& operator=(const SizeUp&) = delete;

 private:
  int saved_;
};
}  // namespace face

// Registers the Inter families with the renderer (main.cpp, after the built-in UI fonts). The Ubuntu families are
// the per-glyph fallback for scripts Inter does not cover.
void registerFonts(GfxRenderer& renderer, const EpdFontFamily* small, const EpdFontFamily* ui10,
                   const EpdFontFamily* ui12);

}  // namespace cf
