#pragma once

// The CrossFade UI theme (Settings > Display > Theme, the default on the Picco build).
//
// Two parts:
//  * CrossFadeTheme, the BaseTheme the firmware's own screens draw with while it is selected (Library, file
//    browser, reader menus, popups): Lyra's layout with square corners, a 2 px header rule and a solid selection,
//    the look of the mock-ups.
//  * The screens drawn from the mock-ups (Home, More, Settings, Audio settings, the swipe-down panel), which take
//    over from the stock ones while it is selected (cf::active()); see src/crossfade/.
// Night mode applies to both: it inverts the whole frame at the output.

#include "components/themes/lyra/LyraTheme.h"

namespace CrossFadeMetrics {
constexpr ThemeMetrics make() {
  ThemeMetrics m = LyraMetrics::values;
  m.contentSidePadding = 28;
  m.listRowRadius = 0;
  m.listInset = 28;
  m.listSelectionStyle = 0;  // solid fill
  m.headerUnderlineSize = 2;
  // The CrossFade page header (drawHeader below): the top bar, the back link and the 34 px title end at 121 on
  // every screen size, so content laid out under topPadding + headerHeight starts clear of the title.
  m.headerHeight = 111;
  m.popupCornerRadius = 0;
  // A square popup is a white box in a black frame, so its text is black. (Lyra's is white, for its black rounded
  // box: left as it was, "Entering sleep" came out white on white, an empty outlined box. Seen on the Picco, 5d.)
  m.popupTextInverted = true;
  m.controlRadius = 0;
  m.sheetRadius = 0;
  m.capsuleRadius = 0;
  return m;
}
inline constexpr ThemeMetrics values = make();
}  // namespace CrossFadeMetrics

class CrossFadeTheme : public LyraTheme {
 public:
  // The CrossFade page header on the firmware's own screens: the top bar, "‹ <the screen it came from>" and the
  // large title (CfUi.h pageHeader). The subtitle is not shown. Untitled bands keep Lyra's.
  void drawHeader(const GfxRenderer& renderer, Rect rect, const char* title, const char* subtitle = nullptr,
                  bool backButton = true) const override;
  // Brief states ("Indexing…", "Bookmark added"): a small framed box centred over the page; its progress a thin
  // bar along the box's foot.
  Rect drawPopup(const GfxRenderer& renderer, const char* message) const override;
  void fillPopupProgress(const GfxRenderer& renderer, const Rect& layout, int progress) const override;
  // No button hints, on a reader with keys too (8a): the ring shows where the keys are (CfFocus.h). Touch readers
  // drew none before either. Their room goes back to the page (UITheme::getMetrics()).
  void drawButtonHints(GfxRenderer&, const char*, const char*, const char*, const char*) const override {}
  void drawSideButtonHints(const GfxRenderer&, const char*, const char*) const override {}
};

namespace cf {
// The CrossFade theme is the selected one (CROSSFADE_AUDIO builds; false elsewhere).
bool active();
}  // namespace cf
