#include "CfBootArt.h"

#if CROSSFADE_AUDIO

#include <GfxRenderer.h>
#include <Logging.h>

#include <cstdlib>
#include <cstring>

#include "crossfade/ui/CfGfx.h"
#include "fontIds.h"
#include "images/CrossFadeBoot.h"

// 0: dither, 1: the panel's greys in one pass, 2: in two passes (CfBootArt.h). One pass is the owner's choice
// (2026-12-03): true greys, and no moment in which the grey parts are black.
#ifndef CF_BOOT_LOGO_LOOK
#define CF_BOOT_LOGO_LOOK 1
#endif

namespace cf::boot {

namespace {

constexpr int kGap = 56;    // between the mark and the wordmark
constexpr int kRaise = 24;  // the logo's middle above the screen's
constexpr int kLineGap = 24;
constexpr int kFootLine = 30;  // the foot line's top above the bottom edge

// The dither: the Home words' six steps (CfHomeActivity.cpp kMenuSix). The wordmark's four fading letters take the
// last four, which are the brand's wordmark ramp (#333, #555, #747474, #949494) to within 3 percent of ink.
constexpr uint8_t kMarkLevel[7] = {kPaper, kInk, ninths(8), ninths(7), ninths(6), ninths(5), ninths(4)};
constexpr uint8_t kWordLevel[6] = {kPaper, kInk, ninths(7), ninths(6), ninths(5), ninths(4)};

// The panel's greys. Tones: 0 black, 1 dark grey, 2 light grey, 3 white. A step is two tones on a checkerboard
// (the same tone twice for a flat one); the wordmark uses the first five.
struct Mix {
  uint8_t a, b;
};
constexpr Mix kStepMix[7] = {{3, 3}, {0, 0}, {0, 1}, {1, 1}, {1, 2}, {2, 2}, {2, 3}};

// What is being filled: the black-and-white frame, or one of the grey pass's two planes. The planes of the
// one-pass mode are complete pictures (a 1 in the first for white and dark grey, in the second for white and
// light grey); those of the two-pass mode are masks over the frame (first: dark grey; second: both greys).
enum class Plane : uint8_t { Frame, PictureFirst, PictureSecond, MaskFirst, MaskSecond };

constexpr bool isMask(const Plane p) { return p == Plane::MaskFirst || p == Plane::MaskSecond; }

// The plane's bit for a tone: true is a 1 (white in the frame).
constexpr bool planeBit(const uint8_t tone, const Plane p) {
  switch (p) {
    case Plane::Frame:
      return tone == 3;
    case Plane::PictureFirst:
      return tone == 3 || tone == 1;
    case Plane::PictureSecond:
      return tone == 3 || tone == 2;
    case Plane::MaskFirst:
      return tone == 1;
    case Plane::MaskSecond:
      return tone == 1 || tone == 2;
  }
  return false;
}

struct Picture {
  const uint8_t* runs;
  size_t bytes;
  int w, h;
  const uint8_t* levels;  // the dither level of each step
};
constexpr Picture kMark{CfBootMark, sizeof(CfBootMark), CfBootMarkWidth, CfBootMarkHeight, kMarkLevel};
constexpr Picture kWord{CfBootWordmark, sizeof(CfBootWordmark), CfBootWordmarkWidth, CfBootWordmarkHeight, kWordLevel};

// Pixel by pixel through drawPixel, which applies the screen's orientation. Paper pixels are left as cleared.
void draw(const GfxRenderer& r, const Picture& pic, const int x0, const int y0, const bool grey, const bool dark,
          const Plane plane) {
  int pos = 0;
  for (size_t i = 0; i < pic.bytes; ++i) {
    const uint8_t step = pic.runs[i] >> 5;
    int len = (pic.runs[i] & 31) + 1;
    if (len == 32 && i + 1 < pic.bytes) len = 32 + pic.runs[++i];
    if (step != 0) {
      for (int k = 0; k < len; ++k) {
        const int x = x0 + (pos + k) % pic.w;
        const int y = y0 + (pos + k) / pic.w;
        if (!grey) {
          // The frame is drawn black on white and turned over afterwards for a dark screen.
          if (ditherInk(x, y, pic.levels[step])) r.drawPixel(x, y, true);
          continue;
        }
        const Mix mix = kStepMix[step];
        uint8_t tone = ((x + y) & 1) ? mix.b : mix.a;
        if (dark) tone = 3 - tone;
        r.drawPixel(x, y, !planeBit(tone, plane));
      }
    }
    pos += len;
  }
}

void paint(const GfxRenderer& r, const bool grey, const bool dark, const char* line, const bool atFoot,
           const Plane plane) {
  const int pageW = r.getScreenWidth();
  const int pageH = r.getScreenHeight();
  const bool darkGround = grey && dark;
  r.clearScreen(isMask(plane) || darkGround ? 0x00 : 0xFF);
  const int top = (pageH - (kMark.h + kGap + kWord.h)) / 2 - kRaise;
  const int wordY = top + kMark.h + kGap;
  draw(r, kMark, (pageW - kMark.w) / 2, top, grey, dark, plane);
  draw(r, kWord, (pageW - kWord.w) / 2, wordY, grey, dark, plane);
  if (line && *line && !isMask(plane)) {
    r.drawCenteredText(SMALL_FONT_ID, atFoot ? pageH - kFootLine : wordY + kWord.h + kLineGap, line, !darkGround);
  }
  if (!grey && dark) r.invertScreen();
}

#ifdef SIMULATOR
// Simulator only: CF_LOGO_LOOK=grey shows the boot and sleep screens in the panel's greys (the simulator has the
// two-pass mode only, and shows the two greys as #555 and #aaa).
bool simGrey() {
  static const bool on = [] {
    const char* v = getenv("CF_LOGO_LOOK");
    return v && strcmp(v, "grey") == 0;
  }();
  return on;
}
#else
constexpr bool simGrey() { return false; }
#endif

}  // namespace

Look bootLook() {
  if (simGrey()) return Look::GreyTwoPass;
  return CF_BOOT_LOGO_LOOK == 1 ? Look::GreyOnePass : CF_BOOT_LOGO_LOOK == 2 ? Look::GreyTwoPass : Look::Dither;
}

Look sleepLook() {
  if (simGrey()) return Look::GreyTwoPass;
  // The logo's own look, unless the grey test command has chosen two passes.
  return greyMode() == GreyMode::TwoPass ? Look::GreyTwoPass : bootLook();
}

void show(const GfxRenderer& renderer, Look look, const bool dark, const char* line, const bool atFoot,
          const HalDisplay::RefreshMode refresh) {
  const bool onePassOk = renderer.grayscaleCapabilities(HalDisplay::GrayscaleMode::Absolute).supported();
  const bool twoPassOk = renderer.grayscaleCapabilities(HalDisplay::GrayscaleMode::Overlay).supported();
  // Night mode turns the output over, and the greys with it: the dither is right there.
  if (display.isInverted() || (!onePassOk && !twoPassOk)) look = Look::Dither;
  if (look == Look::GreyOnePass && !onePassOk) look = Look::GreyTwoPass;
  if (look == Look::GreyTwoPass && !twoPassOk) look = Look::GreyOnePass;

  const uint32_t t0 = millis();
  if (look != Look::Dither) {
    // The frame first: every step but white is black in it. Two passes show it and lighten it afterwards; one pass
    // only needs it should the panel refuse.
    paint(renderer, true, dark, line, atFoot, Plane::Frame);
    if (look == Look::GreyTwoPass) {
      renderer.displayGrayscaleBase(refresh);
    } else if (!renderer.displayGrayscaleBase(HalDisplay::GrayscaleMode::Absolute, refresh)) {
      look = Look::Dither;
    }
  }
  if (look == Look::Dither) {
    paint(renderer, false, dark, line, atFoot, Plane::Frame);
    renderer.displayBuffer(refresh);
    LOG_INF("LOGO", "dither: shown in %lu ms", static_cast<unsigned long>(millis() - t0));
    return;
  }

  const bool onePass = look == Look::GreyOnePass;
  const uint32_t t1 = millis();
  paint(renderer, true, dark, line, atFoot, onePass ? Plane::PictureFirst : Plane::MaskFirst);
  renderer.copyGrayscaleLsbBuffers();
  paint(renderer, true, dark, line, atFoot, onePass ? Plane::PictureSecond : Plane::MaskSecond);
  renderer.copyGrayscaleMsbBuffers();
  const uint32_t t2 = millis();
  renderer.displayGrayBuffer();
  const uint32_t t3 = millis();
  // The frame again, as what the next screen's refresh starts from.
  paint(renderer, true, dark, line, atFoot, Plane::Frame);
  renderer.cleanupGrayscaleWithFrameBuffer();
  LOG_INF("LOGO", "greys, %s: frame=%lu ms planes=%lu ms gray_display=%lu ms total=%lu ms",
          onePass ? "one pass" : "two passes", static_cast<unsigned long>(t1 - t0),
          static_cast<unsigned long>(t2 - t1), static_cast<unsigned long>(t3 - t2),
          static_cast<unsigned long>(millis() - t0));
}

}  // namespace cf::boot

#endif  // CROSSFADE_AUDIO
