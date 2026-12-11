#include "CfKeyboard.h"

#if CROSSFADE_AUDIO

#include <cstring>

namespace fui = freeink::ui;

namespace cfkeyboard {

namespace {
int baseIn(const cf::Face& f, const int y, const int h) { return cf::baseline(f, y + (h - cf::lineBox(f)) / 2); }

// One code point (a letter, a digit, a symbol) or more (a URL snippet, "#+=").
bool singleChar(const char* s) {
  if (!s || !*s) return false;
  const unsigned char c = static_cast<unsigned char>(*s);
  const int len = c < 0x80 ? 1 : (c >> 5) == 0x6 ? 2 : (c >> 4) == 0xE ? 3 : 4;
  return std::strlen(s) == static_cast<size_t>(len);
}

// The transit keyboard's drawings, centred on (cx, cy).
void shiftArrow(const GfxRenderer& r, const int cx, const int cy) {
  cf::stroke(r, cx, cy - 9, cx - 9, cy, 2);
  cf::stroke(r, cx, cy - 9, cx + 9, cy, 2);
  cf::stroke(r, cx - 9, cy, cx + 9, cy, 2);
  r.fillRect(cx - 4, cy, 9, 8, true);
}

void deleteMark(const GfxRenderer& r, const int cx, const int cy) {
  cf::stroke(r, cx - 13, cy, cx - 5, cy - 9, 2);
  cf::stroke(r, cx - 13, cy, cx - 5, cy + 9, 2);
  cf::stroke(r, cx - 5, cy - 9, cx + 13, cy - 9, 2);
  cf::stroke(r, cx - 5, cy + 9, cx + 13, cy + 9, 2);
  cf::stroke(r, cx + 13, cy - 9, cx + 13, cy + 9, 2);
  cf::stroke(r, cx - 1, cy - 4, cx + 7, cy + 4, 2);
  cf::stroke(r, cx + 7, cy - 4, cx - 1, cy + 4, 2);
}

// A globe: a ring, its equator and a meridian as a narrow ring.
void globe(const GfxRenderer& r, const int cx, const int cy) {
  cf::disc(r, cx, cy, 10, true);
  cf::disc(r, cx, cy, 8, false);
  r.fillRect(cx - 9, cy - 1, 19, 2, true);
  r.fillRect(cx - 1, cy - 9, 2, 19, true);
  cf::stroke(r, cx - 4, cy - 8, cx - 4, cy + 8, 1);
  cf::stroke(r, cx + 4, cy - 8, cx + 4, cy + 8, 1);
}
}  // namespace

void drawKey(const GfxRenderer& r, const int x, const int y, const int w, const int h, const fui::KeyboardKey& key,
             const State& st) {
  const int cx = x + w / 2;
  const int cy = y + h / 2;
  const cf::Face control = cf::face::bodyStrong();
  switch (key.kind) {
    case fui::KeyKind::Ok: {
      r.fillRect(x, y, w, h, true);
      const char* label = st.okLabel ? st.okLabel : key.label;
      if (label) cf::textWhiteIn(r, control, x, w, baseIn(control, y, h), label, w - 6);
      return;
    }
    case fui::KeyKind::Shift: {
      cf::frame(r, x, y, w, h, st.shifted ? 3 : 1);
      if (key.label) {
        cf::textCenter(r, control, cx, baseIn(control, y, h), key.label, cf::kInk, w - 6);
      } else {
        shiftArrow(r, cx, cy);
      }
      return;
    }
    case fui::KeyKind::Delete:
      cf::frame(r, x, y, w, h, 1);
      deleteMark(r, cx, cy);
      return;
    case fui::KeyKind::Lang:
      cf::frame(r, x, y, w, h, 1);
      globe(r, cx, cy);
      return;
    case fui::KeyKind::Mode: {
      cf::frame(r, x, y, w, h, 1);
      const char* label = st.modeLabel ? st.modeLabel : key.label;
      if (label) cf::textCenter(r, control, cx, baseIn(control, y, h), label, cf::kInk, w - 6);
      return;
    }
    case fui::KeyKind::Space:
      cf::frame(r, x, y, w, h, 1);
      return;
    default:
      break;
  }
  cf::frame(r, x, y, w, h, 1);
  if (key.alt && *key.alt) {
    // The long-press symbol, small in the top right corner (mirrored keys keep it there: the keys are not mirrored);
    // at 6l's size, under the letter's.
    const cf::Face af = cf::face::smaller(cf::face::tiny(), 2);
    cf::textRight(r, af, x + w - 3, cf::baseline(af, y + 1), key.alt, cf::kInk);
  }
  if (!key.label) return;
  const cf::Face f = singleChar(key.label) ? (st.smallLetters ? cf::face::rowLabel() : cf::face::rowTitle()) : control;
  // With a corner mark the label moves left of the middle, clear of it.
  const int lx = key.alt && *key.alt ? cx - w / 8 : cx;
  cf::textCenter(r, f, lx, baseIn(f, y, h), key.label, cf::kInk, w - 4);
}

}  // namespace cfkeyboard

#endif
