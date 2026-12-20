#pragma once

// The pure geometry of the CrossFade pages, so the host tests check it (test/crossfade_ui): the hit table the pages
// keep of what they drew, and the right-to-left mirror.
//
// Right to left (Hebrew, Arabic, Persian; cf::rtl() in CfGfx.h) a page is laid out as for left to right and each
// box is then mirrored about the screen's middle: a box at x..x+w of a screen screenW wide lands at
// screenW-x-w..screenW-x. A tap target is added where its box was drawn, so taps follow what moved.

#include <cstdint>

namespace cf::ui {

constexpr int kTouchMin = 44;

// The page x of a box that the left-to-right layout puts at x, w wide, mirrored about the span spanX..spanX+spanW
// (the screen, or a box that itself stays where it is, such as a Home tile).
constexpr int mirrorIn(const int x, const int w, const int spanX, const int spanW, const bool rtl) {
  return rtl ? 2 * spanX + spanW - x - w : x;
}
// The same about the whole screen.
constexpr int mirrorX(const int x, const int w, const int screenW, const bool rtl) {
  return mirrorIn(x, w, 0, screenW, rtl);
}

// Where a text textW wide starts when it keeps to the start of the box x..x+w: at x, or right to left so that it
// ends at x + w.
constexpr int startX(const int x, const int w, const int textW, const bool rtl) { return rtl ? x + w - textW : x; }

// The slot (counted from the left) that option i of n takes in a segmented control: right to left the first
// option is at the right end.
constexpr int segmentSlot(const int i, const int n, const bool rtl) { return rtl ? n - 1 - i : i; }
// The left edge of slot `slot` (0..n) of a segmented control at x, w wide, inside its 2 px border.
constexpr int segmentEdge(const int x, const int w, const int n, const int slot) { return x + 2 + (w - 4) * slot / n; }
// A tap at x on a page mirrored whole, as the x it has in the left-to-right layout: a page that draws every box
// through mirrorX() can test its taps against the left-to-right boxes with it (the audio apps' lists). A tap is in a
// mirrored box exactly when its mirror is in the box.
constexpr int mirrorTap(const int x, const int screenW, const bool rtl) { return rtl ? screenW - 1 - x : x; }

// The 44 x 24 switch's 16 px knob, from the switch's left edge. As phones do right to left (Arabic, Hebrew), the
// switch is mirrored: on is the knob at the left end, off at the right end.
constexpr int switchKnobX(const bool on, const bool rtl) { return on != rtl ? 24 : 4; }

// The column (counted from the left) that field i (0..2) of the birth date or time editor takes. Left to right:
// day, month, year; hour, minute, AM/PM. Right to left the date reads day, month, year from the right; a time keeps
// its hour before its minute (a time's digits keep their order), and AM/PM moves to the left of them.
constexpr int pickerColumn(const int i, const bool time, const bool rtl) {
  if (!rtl) return i;
  if (!time) return 2 - i;
  return i == 2 ? 0 : i + 1;
}

struct Hit {
  int16_t x, y, w, h;
  int16_t id;
  int16_t value;
};

class HitTable {
 public:
  void clear() { count_ = 0; }
  void add(const int x, const int y, const int w, const int h, const int id, const int value = 0) {
    if (count_ >= kMax) return;
    hits_[count_++] = Hit{static_cast<int16_t>(x), static_cast<int16_t>(y),  static_cast<int16_t>(w),
                          static_cast<int16_t>(h), static_cast<int16_t>(id), static_cast<int16_t>(value)};
  }
  // The last-added hit containing (x, y) (later draws are on top), or nullptr. Rects narrower or shorter than
  // kTouchMin are padded to it.
  const Hit* find(const int x, const int y) const {
    for (int i = count_ - 1; i >= 0; --i) {
      const Hit& h = hits_[i];
      const int padX = h.w < kTouchMin ? (kTouchMin - h.w) / 2 : 0;
      const int padY = h.h < kTouchMin ? (kTouchMin - h.h) / 2 : 0;
      if (x >= h.x - padX && x < h.x + h.w + padX && y >= h.y - padY && y < h.y + h.h + padY) return &h;
    }
    return nullptr;
  }
  // The targets in the order they were added (the keys move among them: CfFocus.h focusNeighbour).
  int size() const { return count_; }
  const Hit& at(const int i) const { return hits_[i]; }
  // No room for another target (add() would drop it).
  bool full() const { return count_ >= kMax; }

 private:
  static constexpr int kMax = 40;  // the busiest page (a Settings screen) draws about 25
  Hit hits_[kMax] = {};
  int count_ = 0;
};

}  // namespace cf::ui
