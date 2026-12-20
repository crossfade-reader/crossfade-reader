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

// The transit keyboard's drawings, centred on (cx, cy): black, or white on a black key.
void shiftArrow(const GfxRenderer& r, const int cx, const int cy, const bool black) {
  cf::stroke(r, cx, cy - 9, cx - 9, cy, 2, black);
  cf::stroke(r, cx, cy - 9, cx + 9, cy, 2, black);
  cf::stroke(r, cx - 9, cy, cx + 9, cy, 2, black);
  r.fillRect(cx - 4, cy, 9, 8, black);
}

void deleteMark(const GfxRenderer& r, const int cx, const int cy, const bool black) {
  cf::stroke(r, cx - 13, cy, cx - 5, cy - 9, 2, black);
  cf::stroke(r, cx - 13, cy, cx - 5, cy + 9, 2, black);
  cf::stroke(r, cx - 5, cy - 9, cx + 13, cy - 9, 2, black);
  cf::stroke(r, cx - 5, cy + 9, cx + 13, cy + 9, 2, black);
  cf::stroke(r, cx + 13, cy - 9, cx + 13, cy + 9, 2, black);
  cf::stroke(r, cx - 1, cy - 4, cx + 7, cy + 4, 2, black);
  cf::stroke(r, cx + 7, cy - 4, cx - 1, cy + 4, 2, black);
}

// A globe: a ring, its equator and a meridian as a narrow ring.
void globe(const GfxRenderer& r, const int cx, const int cy, const bool black) {
  cf::disc(r, cx, cy, 10, black);
  cf::disc(r, cx, cy, 8, !black);
  r.fillRect(cx - 9, cy - 1, 19, 2, black);
  r.fillRect(cx - 1, cy - 9, 2, 19, black);
  cf::stroke(r, cx - 4, cy - 8, cx - 4, cy + 8, 1, black);
  cf::stroke(r, cx + 4, cy - 8, cx + 4, cy + 8, 1, black);
}

// A key's label centred on cx in a key w wide: black, or white on a black key.
void label(const GfxRenderer& r, const cf::Face& f, const int cx, const int w, const int base, const char* s,
           const int maxW, const bool black) {
  if (black) {
    cf::textCenter(r, f, cx, base, s, cf::kInk, maxW);
  } else {
    cf::textWhiteIn(r, f, cx - w / 2, w, base, s, maxW);
  }
}
}  // namespace

bool keyDark(const fui::KeyboardKey& key, const State& st) {
  return (key.kind == fui::KeyKind::Ok) != (key.value == st.pressedValue);
}

void drawKey(const GfxRenderer& r, const int x, const int y, const int w, const int h, const fui::KeyboardKey& key,
             const State& st) {
  const int cx = x + w / 2;
  const int cy = y + h / 2;
  const cf::Face control = cf::face::bodyStrong();
  // Done is a black key; the key just pressed is drawn the other way round: a black key, or Done white in its frame.
  const bool dark = keyDark(key, st);
  const bool ink = !dark;  // its marks: black on a white key, white on a black one
  if (dark) {
    r.fillRect(x, y, w, h, true);
  } else {
    cf::frame(r, x, y, w, h, key.kind == fui::KeyKind::Shift && st.shifted ? 3 : 1);
  }
  switch (key.kind) {
    case fui::KeyKind::Ok: {
      const char* text = st.okLabel ? st.okLabel : key.label;
      if (text) label(r, control, cx, w, baseIn(control, y, h), text, w - 6, ink);
      return;
    }
    case fui::KeyKind::Shift:
      if (key.label) {
        label(r, control, cx, w, baseIn(control, y, h), key.label, w - 6, ink);
      } else {
        shiftArrow(r, cx, cy, ink);
      }
      return;
    case fui::KeyKind::Delete:
      deleteMark(r, cx, cy, ink);
      return;
    case fui::KeyKind::Lang:
      globe(r, cx, cy, ink);
      return;
    case fui::KeyKind::Mode: {
      const char* text = st.modeLabel ? st.modeLabel : key.label;
      if (text) label(r, control, cx, w, baseIn(control, y, h), text, w - 6, ink);
      return;
    }
    case fui::KeyKind::Space:
      return;
    default:
      break;
  }
  if (key.alt && *key.alt) {
    // The long-press symbol, small in the top right corner (mirrored keys keep it there: the keys are not mirrored);
    // at 6l's size, under the letter's.
    const cf::Face af = cf::face::smaller(cf::face::tiny(), 2);
    const int altBase = cf::baseline(af, y + 1);
    if (ink) {
      cf::textRight(r, af, x + w - 3, altBase, key.alt, cf::kInk);
    } else {
      cf::textWhite(r, af, x + w - 3 - cf::textWidth(r, af, key.alt), altBase, key.alt);
    }
  }
  if (!key.label) return;
  const bool letter = singleChar(key.label);
  cf::Face f = letter ? (st.smallLetters ? cf::face::rowLabel() : cf::face::rowTitle()) : control;
  // One letter wider than its key (Arabic ض, ص, ش and س on the 10-key rows) is set a size or two smaller, not cut to a
  // lone "…": the letter is all the key says.
  if (letter) {
    const cf::Face full = f;
    for (int step = 1; step <= 3 && cf::textWidth(r, f, key.label) > w - 4; ++step) f = cf::face::smaller(full, step);
  }
  // With a corner mark the label moves left of the middle, clear of it.
  const int lx = key.alt && *key.alt ? cx - w / 8 : cx;
  label(r, f, lx, w, baseIn(f, y, h), key.label, w - 4, ink);
}

bool keyBox(const fui::KeyboardLayout& layout, const int top, const State& st, const int16_t value, int& x, int& y,
            int& w, int& h) {
  bool found = false;
  forEachKey(layout, top, st, [&](const fui::KeyboardKey& key, const int kx, const int ky, const int kw, bool) {
    if (found || key.value != value) return;
    found = true;
    x = kx;
    y = ky;
    w = kw;
    h = kKeyH;
  });
  return found;
}

bool keyBoxAt(const fui::KeyboardLayout& layout, const int top, const State& st, const int row, const int col, int& x,
              int& y, int& w, int& h) {
  if (row < 0 || row >= layout.rowCount || col < 0 || col >= layout.rows[row].count) return false;
  const fui::KeyboardKey* want = &layout.rows[row].keys[col];
  bool found = false;
  forEachKey(layout, top, st, [&](const fui::KeyboardKey& key, const int kx, const int ky, const int kw, bool) {
    if (found || &key != want) return;
    found = true;
    x = kx;
    y = ky;
    w = kw;
    h = kKeyH;
  });
  return found;
}

bool redrawKey(const GfxRenderer& r, const fui::KeyboardLayout& layout, const int top, const State& st,
               const int16_t value) {
  bool found = false;
  forEachKey(layout, top, st, [&](const fui::KeyboardKey& key, const int kx, const int ky, const int kw, bool) {
    if (found || key.value != value) return;
    found = true;
    // draw() lays each key on the panel's white; a key drawn pressed is filled, so the box goes white first.
    r.fillRect(kx, ky, kw, kKeyH, false);
    drawKey(r, kx, ky, kw, kKeyH, key, st);
  });
  return found;
}

}  // namespace cfkeyboard

#endif
