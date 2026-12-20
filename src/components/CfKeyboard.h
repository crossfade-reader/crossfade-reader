#pragma once

// The CrossFade look of the shared keyboard (KeyboardEntryActivity; 6l restyle): the transit keyboard's keys drawn
// from the same FreeInkUI layout tables, so every layout stays (number row with long-press symbols, Latin,
// Cyrillic, Hebrew, Arabic, Greek, both symbol pages, the URL letters and the URL snippet panel). A 2 px rule over a
// white panel, 1 px framed keys 46 px high, letters in the row-title face, the long-press symbol as a small mark in
// the key's corner, a held Shift in a 3 px frame, the transit Shift and Delete drawings, a globe for the language
// key and a filled Done. Each key registers its tap with the key's value, as fui::keyboard() does, so the activity's
// routing is unchanged. Keys are placed by fui::keyboard()'s own rules (equal character keys, inset rows centred,
// the outer controls aligned with the top row). The key pressed is drawn the other way round: a black key with its
// letter and marks in white (Done white in its frame), under the finger where the panel can refresh one key by itself,
// otherwise in the frame that shows what it typed (KeyboardEntryActivity).

#include <FreeInkApp.h>

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO
#include <GfxRenderer.h>

#include <cstdint>

#include "crossfade/ui/CfUi.h"

namespace cfkeyboard {

constexpr int kKeyH = 46;
constexpr int kGap = 5;
constexpr int kRowGap = 6;
constexpr int kPadX = 6;
constexpr int kPadTop = 10;
constexpr int kPadBottom = 10;

// The panel's height for a layout of `rows` rows, its 2 px rule included.
constexpr int height(const int rows) { return 2 + kPadTop + rows * kKeyH + (rows - 1) * kRowGap + kPadBottom; }

struct State {
  bool shifted = false;              // the Shift key is held (letters in capitals, or the second symbol page)
  bool uniformKeyWidth = true;       // false for the URL snippet panel (its rows stretch on their own)
  bool smallLetters = false;         // the 12-column Arabic rows: the letters one size down
  const char* okLabel = nullptr;     // "Done"
  const char* modeLabel = nullptr;   // "123" or "abc"
  int16_t pressedValue = INT16_MIN;  // the value of the key drawn pressed (none: INT16_MIN, no key has it)
};

// Whether the key is drawn black (Done; the other way round when it is the pressed key).
bool keyDark(const freeink::ui::KeyboardKey& key, const State& st);

// One key, drawn in its box (r: the renderer the activity draws with).
void drawKey(const GfxRenderer& r, int x, int y, int w, int h, const freeink::ui::KeyboardKey& key, const State& st);

// Where each key sits, the way the panel places them (equal character keys, inset rows centred, the outer controls
// aligned with the top row): fn(key, x, y, w, lastRow) for every key the panel draws, row by row, left to right. The
// one geometry draw() and the single-key redraws share.
template <typename Fn>
void forEachKey(const freeink::ui::KeyboardLayout& layout, const int top, const State& st, Fn&& fn) {
  namespace fui = freeink::ui;
  const int screenW = cf::ui::screenW();
  const int left = kPadX;
  const int width = screenW - 2 * kPadX;
  const int rows = layout.rowCount;
  int uniformUnitW = 0;
  if (st.uniformKeyWidth) {
    for (int row = 0; row < rows; ++row) {
      const fui::KeyboardRow& lr = layout.rows[row];
      if (!lr.keys || lr.count == 0 || lr.independentKeyWidth) continue;
      bool character = false;
      int units = lr.insetUnits * 2;
      for (int col = 0; col < lr.count; ++col) {
        character |= lr.keys[col].kind == fui::KeyKind::Normal;
        units += lr.keys[col].widthUnits ? lr.keys[col].widthUnits : 1;
      }
      if (!character || units == 0) continue;
      const int candidate = (width - kGap * (lr.count - 1)) / units;
      if (uniformUnitW == 0 || candidate < uniformUnitW) uniformUnitW = candidate;
    }
  }
  int topRowX = -1;
  int topRowRight = -1;
  for (int row = 0; row < rows; ++row) {
    const fui::KeyboardRow& lr = layout.rows[row];
    if (!lr.keys || lr.count == 0) continue;
    bool character = false;
    int units = lr.insetUnits * 2;
    for (int col = 0; col < lr.count; ++col) {
      character |= lr.keys[col].kind == fui::KeyKind::Normal;
      units += lr.keys[col].widthUnits ? lr.keys[col].widthUnits : 1;
    }
    const int gaps = kGap * (lr.count - 1);
    const int ownUnitW = units > 0 ? (width - gaps) / units : 0;
    const bool uniform = st.uniformKeyWidth && character && (lr.independentKeyWidth ? ownUnitW > 0 : uniformUnitW > 0);
    const int unitW = uniform && !lr.independentKeyWidth ? uniformUnitW : ownUnitW;
    const int used = unitW * units + gaps;
    const int y = top + 2 + kPadTop + row * (kKeyH + kRowGap);
    int x = left + lr.insetUnits * unitW;
    const int rowRight = left + width - lr.insetUnits * unitW;
    if (uniform) x += (width - used) / 2;
    if (row == 0 && uniform) {
      topRowX = x;
      topRowRight = x + used - 2 * lr.insetUnits * unitW;
    }
    const bool lastRow = row == rows - 1;
    for (int col = 0; col < lr.count; ++col) {
      const fui::KeyboardKey& key = lr.keys[col];
      const int keyUnits = key.widthUnits ? key.widthUnits : 1;
      const int w = !uniform && col + 1 == lr.count ? rowRight - x : unitW * keyUnits;
      int kx = x;
      int kw = w;
      // The outer controls line up with the top row; the keys between them stay where they are.
      if (topRowX >= 0 && lr.insetUnits == 0) {
        if (col == 0 && (key.kind == fui::KeyKind::Shift || key.kind == fui::KeyKind::Mode)) {
          kw = kx + kw - topRowX;
          kx = topRowX;
        }
        if (col + 1 == lr.count && (key.kind == fui::KeyKind::Delete || key.kind == fui::KeyKind::Ok)) {
          kw = topRowRight - kx;
        }
      }
      if (key.kind != fui::KeyKind::Disabled) fn(key, kx, y, kw, lastRow);
      x += w + kGap;
    }
  }
}

// The whole panel with its top at `top`, across the screen; registers each key's tap (the last row's reaches the
// screen's foot).
template <typename Frame>
void draw(Frame& frame, const GfxRenderer& r, const freeink::ui::KeyboardLayout& layout, const int top, const State& st,
          const freeink::ui::ActionId keyAction, const uint16_t inputMask) {
  namespace fui = freeink::ui;
  const int screenW = cf::ui::screenW();
  const int screenH = cf::ui::screenH();
  r.fillRect(0, top, screenW, screenH - top, false);
  r.fillRect(0, top, screenW, 2, true);
  forEachKey(layout, top, st, [&](const fui::KeyboardKey& key, const int kx, const int y, const int kw,
                                  const bool lastRow) {
    drawKey(r, kx, y, kw, kKeyH, key, st);
    if (key.enabled) {
      const int hitH = lastRow ? screenH - y : kKeyH;
      frame.hit(fui::Rect{static_cast<int16_t>(kx), static_cast<int16_t>(y), static_cast<int16_t>(kw),
                          static_cast<int16_t>(hitH)},
                keyAction, key.value, inputMask);
    }
  });
}

// The box of the key at row, col of the layout as draw() places it (kKeyH high); false when that key is not drawn.
// 8a: the keys' selection (KeyboardEntryActivity selRow, selCol), ringed on a reader without a touchscreen.
bool keyBoxAt(const freeink::ui::KeyboardLayout& layout, int top, const State& st, int row, int col, int& x, int& y,
              int& w, int& h);

// The box of the key with this value as draw() places it (kKeyH high); false when the layout has no such key.
bool keyBox(const freeink::ui::KeyboardLayout& layout, int top, const State& st, int16_t value, int& x, int& y, int& w,
            int& h);

// That key drawn again in its box, pressed or not as st.pressedValue says, over a cleared box: exactly what draw()
// leaves there, so a small-area refresh can show it alone. False (nothing drawn) when the layout has no such key.
bool redrawKey(const GfxRenderer& r, const freeink::ui::KeyboardLayout& layout, int top, const State& st, int16_t value);

}  // namespace cfkeyboard
#endif
