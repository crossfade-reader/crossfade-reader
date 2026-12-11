#include "CfFonts.h"

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include <GfxRenderer.h>

#include <algorithm>
#include <builtinFonts/inter_10_medium.h>
#include <builtinFonts/inter_10_semibold.h>
#include <builtinFonts/inter_11_medium.h>
#include <builtinFonts/inter_11_semibold.h>
#include <builtinFonts/inter_12_medium.h>
#include <builtinFonts/inter_12_semibold.h>
#include <builtinFonts/inter_13_bold.h>
#include <builtinFonts/inter_13_medium.h>
#include <builtinFonts/inter_13_semibold.h>
#include <builtinFonts/inter_14_bold.h>
#include <builtinFonts/inter_14_semibold.h>
#include <builtinFonts/inter_15_bold.h>
#include <builtinFonts/inter_16_bold.h>
#include <builtinFonts/inter_8_medium.h>
#include <builtinFonts/inter_8_semibold.h>
#include <builtinFonts/inter_9_medium.h>
#include <builtinFonts/inter_9_semibold.h>
#include <builtinFonts/interdisplay_16_extrabold.h>
#include <builtinFonts/interdisplay_18_extrabold.h>
#include <builtinFonts/interdisplay_40_digits.h>

#include "CrossPointSettings.h"

namespace cf {

namespace {

// Font data stays in flash; these wrappers and families are a few bytes each.
EpdFont inter8Regular(&inter_8_medium);
EpdFont inter8Bold(&inter_8_semibold);
EpdFont inter9Regular(&inter_9_medium);
EpdFont inter9Bold(&inter_9_semibold);
EpdFont inter10Regular(&inter_10_medium);
EpdFont inter10Bold(&inter_10_semibold);
EpdFont inter11Regular(&inter_11_medium);
EpdFont inter11Bold(&inter_11_semibold);
EpdFont inter12Regular(&inter_12_medium);
EpdFont inter12Bold(&inter_12_semibold);
EpdFont inter13Regular(&inter_13_medium);
EpdFont inter13Bold(&inter_13_semibold);
EpdFont inter14Bold(&inter_14_semibold);
EpdFont interBold13(&inter_13_bold);
EpdFont interBold14(&inter_14_bold);
EpdFont interBold15(&inter_15_bold);
EpdFont interBold16(&inter_16_bold);
EpdFont interDisplay16(&interdisplay_16_extrabold);
EpdFont interDisplay18(&interdisplay_18_extrabold);
EpdFont interDisplay40Digits(&interdisplay_40_digits);

// One family a point size: as REGULAR the medium cut (Regular is ragged at these sizes, 1-bit), and as BOLD the
// semibold cut (14 pt: semibold only). The card and Home titles' bold cut is a family of its own at each size.
EpdFontFamily interPt8(8, &inter8Regular, &inter8Bold);
EpdFontFamily interPt9(9, &inter9Regular, &inter9Bold);
EpdFontFamily interPt10(10, &inter10Regular, &inter10Bold);
EpdFontFamily interPt11(11, &inter11Regular, &inter11Bold);
EpdFontFamily interPt12(12, &inter12Regular, &inter12Bold);
EpdFontFamily interPt13(13, &inter13Regular, &inter13Bold);
EpdFontFamily interPt14(14, &inter14Bold, &inter14Bold);
EpdFontFamily interBoldPt13(13, &interBold13, &interBold13);
EpdFontFamily interBoldPt14(14, &interBold14, &interBold14);
EpdFontFamily interBoldPt15(15, &interBold15, &interBold15);
EpdFontFamily interBoldPt16(16, &interBold16, &interBold16);
EpdFontFamily inter33(16, &interDisplay16, &interDisplay16);
EpdFontFamily inter38(18, &interDisplay18, &interDisplay18);
EpdFontFamily inter84Digits(40, &interDisplay40Digits, &interDisplay40Digits);

}  // namespace

namespace face {
// A role's face at the chosen text size: its 6l Medium point size plus one for Small, two for Medium, three for
// Large (6m; convert-crossfade-fonts.sh has the table). Three ladders, by weight: the medium cut (REGULAR) and the
// semibold cut (BOLD) share a family per size from 8 pt; the bold cut of the card and Home titles has its own. A
// size off a ladder's end is its end. The size given to the layout is the font's real size in px (it places the
// line box and the baseline).
constexpr int kLowPt = 8;
constexpr int kTextIds[7] = {CF_INTER_PT8_FONT_ID,  CF_INTER_PT9_FONT_ID,  CF_INTER_PT10_FONT_ID, CF_INTER_PT11_FONT_ID,
                             CF_INTER_PT12_FONT_ID, CF_INTER_PT13_FONT_ID, CF_INTER_PT14_FONT_ID};
constexpr int kMediumTopPt = 13;  // 14 pt has the semibold cut only
constexpr int kBoldLowPt = 13;
constexpr int kBoldIds[4] = {CF_INTER_BOLD13_FONT_ID, CF_INTER_BOLD14_FONT_ID, CF_INTER_BOLD15_FONT_ID,
                             CF_INTER_BOLD16_FONT_ID};

// The font's em in px at 150 dpi, rounded: 8 pt is 17 px, each point about 2 px more.
constexpr uint8_t pxOf(const int pt) { return static_cast<uint8_t>((pt * 150 + 36) / 72); }

int g_sizeUp = 0;  // SizeUp: sizes added for a larger screen's Home

Face sized(const int pt, const Cut cut, const int8_t tracking) {
  if (cut == Cut::Bold) {
    const int p = std::max(kBoldLowPt, std::min(kBoldLowPt + 3, pt));
    return {kBoldIds[p - kBoldLowPt], EpdFontFamily::BOLD, tracking, pxOf(p)};
  }
  const int top = cut == Cut::Medium ? kMediumTopPt : kLowPt + 6;
  const int p = std::max(kLowPt, std::min(top, pt));
  return {kTextIds[p - kLowPt], cut == Cut::Medium ? EpdFontFamily::REGULAR : EpdFontFamily::BOLD, tracking, pxOf(p)};
}

// The cut and point size a face was made at (from its font).
bool cutOf(const Face& f, Cut& cut, int& pt) {
  for (int i = 0; i < 7; ++i) {
    if (kTextIds[i] != f.id) continue;
    cut = f.style == EpdFontFamily::REGULAR && i + kLowPt <= kMediumTopPt ? Cut::Medium : Cut::Semi;
    pt = kLowPt + i;
    return true;
  }
  for (int i = 0; i < 4; ++i) {
    if (kBoldIds[i] != f.id) continue;
    cut = Cut::Bold;
    pt = kBoldLowPt + i;
    return true;
  }
  return false;
}

Face at(const int mediumPt, const Cut cut, const int8_t tracking = 0) {
  const int step = SETTINGS.cfTextSize == CrossPointSettings::CF_TEXT_SMALL   ? 1
                   : SETTINGS.cfTextSize == CrossPointSettings::CF_TEXT_LARGE ? 3
                                                                              : 2;
  return sized(mediumPt + step + g_sizeUp, cut, tracking);
}

Face fixed(const int pt, const Cut cut, const int8_t tracking) { return sized(pt, cut, tracking); }

SizeUp::SizeUp(const int steps) : saved_(g_sizeUp) { g_sizeUp = saved_ + std::max(0, steps); }
SizeUp::~SizeUp() { g_sizeUp = saved_; }

Face smaller(const Face& f, const int steps) {
  Cut cut;
  int pt;
  if (!cutOf(f, cut, pt)) return f;
  // The bold ladder steps on down through the semibold cut.
  const int p = std::max(kLowPt, pt - std::max(0, steps));
  if (cut == Cut::Bold && p < kBoldLowPt) return sized(p, Cut::Semi, f.tracking);
  return sized(p, cut, f.tracking);
}

constexpr auto R = Cut::Medium;
constexpr auto B = Cut::Semi;
constexpr auto X = Cut::Bold;

Face small() { return at(7, R); }
Face smallStrong() { return at(7, B); }
Face smallLabel() { return at(7, B, 1); }
Face tag() { return at(7, B, 2); }
Face spacedStrong() { return at(9, B, 2); }
Face spaced() { return at(9, R, 2); }
Face dayNumber() { return {CF_INTER_84_DIGITS_FONT_ID, EpdFontFamily::REGULAR, -2, 84}; }
Face label() { return at(8, B, 1); }
Face caption() { return at(8, B); }
Face tiny() { return at(8, R); }
// The top bar keeps 6l's Medium size at every text size (it is not read as text is).
Face status() { return sized(9 + g_sizeUp, B, 0); }
Face note() { return at(9, R); }
Face body() { return at(9, R); }
Face bodyMedium() { return at(9, R); }
Face bodyStrong() { return at(9, B); }
Face rowLabel() { return at(10, B); }
Face rowValue() { return at(10, R); }
Face rowTitle() { return at(11, B); }
Face coverTitle() { return at(11, B); }
Face cardTitle() { return at(12, X); }
Face homeTitle() { return at(13, X); }
Face pageTitle() { return {CF_INTER_33_FONT_ID, EpdFontFamily::REGULAR, 1, 34}; }  // 1 px looser, as the Home words (5e: too tight)
Face menuWord() { return {CF_INTER_38_FONT_ID, EpdFontFamily::REGULAR, 1, 38}; }
}  // namespace face

void registerFonts(GfxRenderer& renderer, const EpdFontFamily* small, const EpdFontFamily* ui10,
                   const EpdFontFamily* ui12) {
  // Per-glyph fallback, by size, as the last resort: the faces carry Latin, Cyrillic, Vietnamese, Hebrew and
  // Arabic/Persian themselves (convert-crossfade-fonts.sh); only what they lack (Greek, rare letters) draws with the
  // nearest Ubuntu face.
  EpdFontFamily* const fams[11] = {&interPt8,      &interPt9,      &interPt10,     &interPt11,
                                   &interPt12,     &interPt13,     &interPt14,     &interBoldPt13,
                                   &interBoldPt14, &interBoldPt15, &interBoldPt16};
  const int ids[11] = {CF_INTER_PT8_FONT_ID,    CF_INTER_PT9_FONT_ID,    CF_INTER_PT10_FONT_ID,
                       CF_INTER_PT11_FONT_ID,   CF_INTER_PT12_FONT_ID,   CF_INTER_PT13_FONT_ID,
                       CF_INTER_PT14_FONT_ID,   CF_INTER_BOLD13_FONT_ID, CF_INTER_BOLD14_FONT_ID,
                       CF_INTER_BOLD15_FONT_ID, CF_INTER_BOLD16_FONT_ID};
  for (int i = 0; i < 11; ++i) {
    fams[i]->setGlyphFallback(i < 1 ? small : i < 3 ? ui10 : ui12);
    renderer.insertFont(ids[i], *fams[i]);
  }
  inter33.setGlyphFallback(ui12);
  inter38.setGlyphFallback(ui12);
  renderer.insertFont(CF_INTER_33_FONT_ID, inter33);
  renderer.insertFont(CF_INTER_38_FONT_ID, inter38);
  renderer.insertFont(CF_INTER_84_DIGITS_FONT_ID, inter84Digits);
}

}  // namespace cf

#endif  // CROSSFADE_AUDIO
