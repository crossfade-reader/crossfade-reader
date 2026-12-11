#include "CalculatorApp.h"

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include <GfxRenderer.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>

#include "crossfade/ui/CfUi.h"

namespace apps::tools {

namespace {

constexpr int kCols = 4;
constexpr int kRows = 5;
constexpr int kAllKeys = (kRows + 1) * kCols;
// Key codes (Calculator.h), row by row: the maths row of a tall screen (square root, square, 1/x, pi), then the
// five rows every screen has.
constexpr char kKeys[kAllKeys + 1] = "RSIPCDN/789*456-123+0.=%";

int right() { return cf::ui::contentRight(); }
constexpr int kGap = 8;
constexpr int kKeyH = 96;
constexpr int kMargin = 12;  // under the keys, and between the display and the keys

struct KeyGrid {
  int rows;   // 5, or 6 with the maths row
  int keyH;
  int top;    // the first row's top
  int first;  // its first key in kKeys
};

// The keys sit 12 px above the bottom edge (276 on the Picco) and the display takes the room above them. A screen
// that would leave the display much taller than the Picco's gets the maths row on top: when, after giving up a row,
// the display is still at least the Picco's share of the screen's height (138 px of 800: 165 at 960). The display is
// then that share, and the keys share the rest (100 px at 960, never under 96). 480 x 800 and 552 x 768 have the
// five rows as before.
KeyGrid keyGrid(const int dispY) {
  const int h = cf::ui::screenH();
  const int fiveH = kRows * kKeyH + (kRows - 1) * kGap;
  const int displayFive = h - kMargin - fiveH - kMargin - dispY;
  const int piccoDisplay = cf::ui::kScaleBaseH - kMargin - fiveH - kMargin - dispY;
  const int share = piccoDisplay * h / cf::ui::kScaleBaseH;
  if (displayFive - (kKeyH + kGap) >= share) {
    const int keyH = std::max(kKeyH, (h - kMargin - kMargin - dispY - share - kRows * kGap) / (kRows + 1));
    return {kRows + 1, keyH, h - kMargin - ((kRows + 1) * keyH + kRows * kGap), 0};
  }
  return {kRows, kKeyH, h - kMargin - fiveH, kCols};
}

// A line t px wide (offset across it: sideways for a steep line, downwards for a flat one).
void thickLine(const GfxRenderer& g, const int x0, const int y0, const int x1, const int y1, const int t) {
  const bool steep = std::abs(y1 - y0) > std::abs(x1 - x0);
  for (int i = 0; i < t; ++i) {
    const int o = i - t / 2;
    if (steep) {
      g.drawLine(x0 + o, y0, x1 + o, y1, true);
    } else {
      g.drawLine(x0, y0 + o, x1, y1 + o, true);
    }
  }
}

// The fonts have no square-root or pi sign: both are drawn, to the face's measures (Inter: cap height 0.73 em).
// "√x": the radical over an "x" in f, centred on cx, standing on the baseline.
void rootLabel(const GfxRenderer& g, const cf::Face& f, const int cx, const int base) {
  const int em = f.cssPx;
  const int t = std::max(2, (em + 3) / 7);  // the bold face's stem: 4 px at 27
  const int xw = cf::textWidth(g, f, "x");
  const int tickW = em * 20 / 100;
  const int riseW = em * 30 / 100;
  const int gap = std::max(2, em / 12);
  const int w = tickW + riseW + gap + xw + gap;
  const int x0 = cx - w / 2;
  const int barY = base - em * 84 / 100;
  const int tickY = base - em * 34 / 100;
  thickLine(g, x0, tickY, x0 + tickW, base - 1, std::max(2, t - 1));  // the short stroke down
  thickLine(g, x0 + tickW, base - 1, x0 + tickW + riseW, barY + t / 2, t);  // the long stroke up
  g.fillRect(x0 + tickW + riseW - t / 2, barY, w - tickW - riseW + t / 2, t, true);  // the bar over the x
  cf::text(g, f, x0 + tickW + riseW + gap, base, "x");
}

// "π" a little under the digits' height in f, centred on cx, standing on the baseline.
void piLabel(const GfxRenderer& g, const cf::Face& f, const int cx, const int base) {
  const int em = f.cssPx;
  const int t = std::max(2, (em + 3) / 7);  // the extra-bold face's stem: 5 px at 34
  const int h = em * 68 / 100;
  const int w = em * 74 / 100;
  const int x0 = cx - w / 2;
  const int top = base - h;
  g.fillRect(x0, top, w, t, true);                               // the bar
  g.fillRect(x0 + w * 22 / 100, top, t, h, true);                // the left leg
  const int rx = x0 + w * 62 / 100;
  g.fillRect(rx, top, t, h, true);                               // the right leg
  g.fillRect(rx, base - t, std::max(t, x0 + w - rx), t, true);   // its foot
}

const char* keyLabel(const char key, char* single) {
  switch (key) {
    case 'D':
      return tr(STR_PAPP_CALC_DELETE);
    case 'N':
      return "+/-";
    case '*':
      return "\xC3\x97";  // ×
    case '/':
      return "\xC3\xB7";  // ÷
    case 'S':
      return "x\xC2\xB2";  // x² (Inter has the superscript two)
    case 'I':
      return "1/x";
    default:
      single[0] = key;
      single[1] = '\0';
      return single;
  }
}

}  // namespace

void CalculatorApp::init(const int, const int) { calc_.clear(); }

bool CalculatorApp::handleInput(const AppButton button) { return button != AppButton::Back; }

bool CalculatorApp::onHit(const int id, const int value) {
  if (id != HitKey || value < 0 || value >= kAllKeys) return false;
  calc_.press(kKeys[value]);
  return true;
}

void CalculatorApp::draw() {
  beginPage();
  const int top = pageHeader(tr(STR_PAPP_APPS), tr(STR_PAPP_CALCULATOR));
  const GfxRenderer& g = r();

  // The display: the number, right-aligned, with the pending operator at the left.
  const int dispY = top + 4;
  const KeyGrid grid = keyGrid(dispY);
  const int dispH = grid.top - kMargin - dispY;
  cf::frame(g, cf::ui::kSide, dispY, right() - cf::ui::kSide, dispH, 2);
  const cf::Face nf = cf::face::pageTitle();
  const char* shown = calc_.error() ? tr(STR_PAPP_CALC_ERROR) : calc_.display();
  const int base = cf::baseline(nf, dispY + (dispH - cf::lineBox(nf)) / 2);
  const char op = calc_.pendingOp();
  int leftEdge = cf::ui::kSide + 16;
  if (op != '\0') {
    char single[2];
    const cf::Face of = cf::face::homeTitle();
    leftEdge += cf::text(g, of, leftEdge, cf::baseline(of, dispY + (dispH - cf::lineBox(of)) / 2),
                         keyLabel(op, single)) +
                12;
  }
  cf::textRight(g, nf, right() - 16, base, shown, cf::kInk, right() - 16 - leftEdge);

  // The keys.
  const int keyW = (right() - cf::ui::kSide - (kCols - 1) * kGap) / kCols;
  const cf::Face kf = cf::face::pageTitle();  // single characters
  const cf::Face wf = cf::face::homeTitle();  // DEL, +/-
  for (int row = 0; row < grid.rows; ++row) {
    for (int col = 0; col < kCols; ++col) {
      const int index = grid.first + row * kCols + col;
      const char key = kKeys[index];
      const int x = cf::ui::kSide + col * (keyW + kGap);
      const int y = grid.top + row * (grid.keyH + kGap);
      char single[2];
      const char* label = keyLabel(key, single);
      const cf::Face& f = strlen(label) > 1 && label[0] != '\xC3' ? wf : kf;
      const int cy = cf::baseline(f, y + (grid.keyH - cf::lineBox(f)) / 2);
      if (key == '=') {
        g.fillRect(x, y, keyW, grid.keyH, true);
        cf::textWhite(g, f, x + (keyW - cf::textWidth(g, f, label)) / 2, cy, label);
      } else {
        cf::frame(g, x, y, keyW, grid.keyH, 2);
        if (key == 'R') {
          rootLabel(g, wf, x + keyW / 2, cf::baseline(wf, y + (grid.keyH - cf::lineBox(wf)) / 2));
        } else if (key == 'P') {
          piLabel(g, kf, x + keyW / 2, cf::baseline(kf, y + (grid.keyH - cf::lineBox(kf)) / 2));
        } else {
          cf::textCenter(g, f, x + keyW / 2, cy, label);
        }
      }
      hits_.add(x, y, keyW, grid.keyH, HitKey, index);
    }
  }
}

}  // namespace apps::tools

#endif  // CROSSFADE_AUDIO
