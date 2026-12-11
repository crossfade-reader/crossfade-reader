#pragma once

// How much larger Home is drawn on a screen bigger than the Picco's 480 x 800: CfHomeActivity (all four themes) and
// the quick panel that comes down over it. Pure, so the host tests check the rule (test/crossfade_ui).
//
// The scale is the screen's height over 800, held to its width over 450, in steps of 0.05 and never under 1. The
// width term keeps a tall, narrow screen from growing the carousel into its side stacks (at 540 px wide they keep
// 131 px a side; the Picco's have 124). Every measure of the 480 x 800 layout is multiplied by it (Scale::px); from
// 1.1 up the text is one size larger on the Inter ladder (CfFonts.h, face::SizeUp), and the faces that have no
// larger size (the Home words, page titles, the day number) keep theirs. So 480 x 800 keeps the mock-ups' layout
// exactly, 552 x 768 (wider but shorter) is not scaled, and 540 x 960 is drawn at 1.2 with the text one size up.

namespace cf::ui {

struct Scale {
  int milli = 1000;  // the scale in thousandths
  int fontStep = 0;  // Inter sizes added to the faces that follow the text size
  // A 480 x 800 measure at this scale, rounded to the pixel (the measure itself at 1000).
  constexpr int px(const int v) const {
    return v >= 0 ? (v * milli + 500) / 1000 : -((-v * milli + 500) / 1000);
  }
  constexpr bool scaled() const { return milli != 1000; }
};

constexpr int kScaleBaseH = 800;   // the Picco's height, the mock-ups' own
constexpr int kScaleWidthRef = 450;
constexpr int kScaleStep = 50;     // thousandths
constexpr int kScaleFontStepAt = 1100;

constexpr Scale scaleFor(const int w, const int h) {
  const int byH = h * 1000 / kScaleBaseH;
  const int byW = w * 1000 / kScaleWidthRef;
  int m = (byH < byW ? byH : byW) / kScaleStep * kScaleStep;
  if (m < 1000) m = 1000;
  return Scale{m, m >= kScaleFontStepAt ? 1 : 0};
}

}  // namespace cf::ui
