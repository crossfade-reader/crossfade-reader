#pragma once

#include <cstddef>
#include <cstdint>

// Key presses waiting for the on-screen keyboard to apply them (KeyboardEntryActivity). Presses are recognised on
// the main task while the render task may still be drawing or refreshing the last frame: it holds the render lock
// through the panel's refresh. The keyboard applies the waiting presses, oldest first, as soon as it holds the lock,
// so the text never changes under a frame being drawn, every press lands in the order it was made, and the presses
// made during one refresh show together in the next frame. Fixed size, no heap; one task pushes and pops.
template <typename Press, size_t Capacity>
class KeyPressQueue {
  static_assert(Capacity > 0, "KeyPressQueue needs room for one press");

 public:
  // False when full: the press is dropped (Capacity presses within one refresh is more than a hand can make).
  bool push(const Press& press) {
    if (count_ == Capacity) return false;
    items_[(head_ + count_) % Capacity] = press;
    ++count_;
    return true;
  }

  // The oldest waiting press; false when none waits.
  bool pop(Press& out) {
    if (count_ == 0) return false;
    out = items_[head_];
    head_ = (head_ + 1) % Capacity;
    --count_;
    return true;
  }

  bool empty() const { return count_ == 0; }
  size_t size() const { return count_; }
  static constexpr size_t capacity() { return Capacity; }

  void clear() {
    head_ = 0;
    count_ = 0;
  }

 private:
  Press items_[Capacity]{};
  size_t head_ = 0;
  size_t count_ = 0;
};

// The keyboard shows the key a press landed on inverted in the frame that shows what the press typed: feedback in
// the refresh the letter needs anyway. The next frame draws it plain again; when no press follows, the key goes
// back after holdMs, unless a finger or button is down or a press is waiting (that press's frame restores it
// without a refresh of its own). Unsigned arithmetic, so millis() wrapping around is harmless.
inline bool keyFlashRestoreDue(const bool flashOnScreen, const uint32_t shownAtMs, const uint32_t nowMs,
                               const uint32_t holdMs, const bool inputDown, const bool pressWaiting) {
  if (!flashOnScreen || inputDown || pressWaiting) return false;
  return static_cast<uint32_t>(nowMs - shownAtMs) >= holdMs;
}

// A rectangle on the screen, in the renderer's logical pixels.
struct GlassRect {
  int x = 0;
  int y = 0;
  int w = 0;
  int h = 0;
  bool empty() const { return w <= 0 || h <= 0; }
};

// The smallest rectangle holding both (an empty one adds nothing).
inline GlassRect glassUnion(const GlassRect& a, const GlassRect& b) {
  if (a.empty()) return b;
  if (b.empty()) return a;
  const int x0 = a.x < b.x ? a.x : b.x;
  const int y0 = a.y < b.y ? a.y : b.y;
  const int x1 = a.x + a.w > b.x + b.w ? a.x + a.w : b.x + b.w;
  const int y1 = a.y + a.h > b.y + b.h ? a.y + a.h : b.y + b.h;
  return GlassRect{x0, y0, x1 - x0, y1 - y0};
}

// The keyboard's glass on panels that refresh a small area by itself (KeyboardEntryActivity's area feedback): what it
// should show, the key under the finger inverted and the field with every letter typed, against what it shows, and
// what the next small-area refresh does about the difference. One refresh runs at a time; whatever changes meanwhile
// waits here as state, never as a queue of frames, so however fast the typing, the glass is at most one refresh
// behind and the next refresh carries all of it that fits. It takes the most urgent first and merges the rest into the
// same rectangle while that stays small: the key under the finger, then the letters, then keys to go back (which mostly
// ride along with the next key, a row or two away). Typing faster than the panel drops what matters least: a key
// lifted before its refresh is never drawn pressed, and keys to go back wait for a refresh with room or the next pause.
// Pure: keys and rectangles, no drawing.
class KeyGlass {
 public:
  static constexpr int16_t NONE = INT16_MIN;
  // Keys inverted on the glass at one time: the one under the finger and those waiting to go back. With the set full,
  // the oldest goes back ahead of the next key.
  static constexpr size_t MAX_SHOWN = 4;
  // The letters go ahead of the key under the finger once this many refreshes have passed them by, so a run of
  // finger-downs never keeps typed letters off the glass.
  static constexpr uint8_t FIELD_PATIENCE = 2;

  enum class Kind : uint8_t { Press, Field, Restore };
  struct Item {
    Kind kind = Kind::Field;
    int16_t key = NONE;
    GlassRect rect;
  };
  struct Plan {
    Item items[MAX_SHOWN + 2];
    size_t count = 0;
    GlassRect bounds;  // what the refresh covers
    bool has(const Kind kind) const {
      for (size_t i = 0; i < count; ++i)
        if (items[i].kind == kind) return true;
      return false;
    }
  };

  // A full frame reached the glass: it drew `pressed` inverted (NONE: no key) and the field as the text stands.
  void frameShown(const int16_t pressed) {
    shownCount_ = 0;
    if (pressed != NONE) shown_[shownCount_++] = pressed;
    fieldStale_ = false;
    fieldWaits_ = 0;
  }
  void fingerDown(const int16_t key) { held_ = key; }
  void fingerUp() { held_ = NONE; }
  void textChanged() {
    if (!fieldStale_) fieldWaits_ = 0;
    fieldStale_ = true;
  }
  int16_t held() const { return held_; }
  bool fieldStale() const { return fieldStale_; }
  size_t shownCount() const { return shownCount_; }
  bool shownInverted(const int16_t key) const {
    for (size_t i = 0; i < shownCount_; ++i)
      if (shown_[i] == key) return true;
    return false;
  }
  // A key is inverted on the glass that no finger holds.
  bool restoreDue() const {
    for (size_t i = 0; i < shownCount_; ++i)
      if (shown_[i] != held_) return true;
    return false;
  }
  // The glass differs from what it should show.
  bool pending() const { return fieldStale_ || (held_ != NONE && !shownInverted(held_)) || restoreDue(); }

  // The next refresh into `out`; false when nothing is due. keyRect(key, rect) gives a key's box, false when the
  // layer shown has no such key (nothing to draw for it: a layer change brings a full frame anyway). fits(rect) says
  // whether one small-area refresh may cover the rectangle.
  template <typename KeyRect, typename Fits>
  bool plan(KeyRect&& keyRect, const GlassRect& field, Fits&& fits, Plan& out) {
    out = Plan{};
    GlassRect r;
    for (size_t i = 0; i < shownCount_;) {
      if (keyRect(shown_[i], r)) {
        ++i;
      } else {
        forget(i);
      }
    }
    Item due[MAX_SHOWN + 2];
    size_t n = 0;
    Item press;
    bool pressDue = false;
    if (held_ != NONE && !shownInverted(held_)) {
      if (keyRect(held_, r)) {
        press = Item{Kind::Press, held_, r};
        pressDue = true;
      } else {
        held_ = NONE;  // not on the layer shown: nothing to show for this touch
      }
    }
    const bool fieldDue = fieldStale_ && !field.empty();
    const bool lettersFirst = fieldDue && fieldWaits_ >= FIELD_PATIENCE;
    if (lettersFirst) due[n++] = Item{Kind::Field, NONE, field};
    // A full set: the oldest key goes back first (shown_ keeps the order they went black in).
    size_t madeRoom = MAX_SHOWN;
    if (pressDue && shownCount_ == MAX_SHOWN) {
      madeRoom = 0;
      keyRect(shown_[0], r);
      due[n++] = Item{Kind::Restore, shown_[0], r};
    }
    if (pressDue) due[n++] = press;
    if (fieldDue && !lettersFirst) due[n++] = Item{Kind::Field, NONE, field};
    for (size_t i = 0; i < shownCount_; ++i) {
      if (shown_[i] == held_ || i == madeRoom) continue;
      keyRect(shown_[i], r);
      due[n++] = Item{Kind::Restore, shown_[i], r};
    }
    // Room for keys to go black: a key drawn inverted that the set could not hold would never be put back.
    size_t room = MAX_SHOWN - shownCount_;
    for (size_t i = 0; i < n; ++i) {
      if (due[i].kind == Kind::Press && room == 0) continue;
      const GlassRect merged = out.count ? glassUnion(out.bounds, due[i].rect) : due[i].rect;
      if (out.count && !fits(merged)) continue;
      out.items[out.count++] = due[i];
      out.bounds = merged;
      if (due[i].kind == Kind::Restore) ++room;
      if (due[i].kind == Kind::Press) --room;
    }
    return out.count > 0;
  }

  // The planned refresh reached the glass.
  void shown(const Plan& plan) {
    bool field = false;
    for (size_t i = 0; i < plan.count; ++i) {
      const Item& item = plan.items[i];
      if (item.kind == Kind::Field) {
        field = true;
      } else if (item.kind == Kind::Restore) {
        for (size_t s = 0; s < shownCount_; ++s)
          if (shown_[s] == item.key) {
            forget(s);
            break;
          }
      } else if (!shownInverted(item.key) && shownCount_ < MAX_SHOWN) {
        shown_[shownCount_++] = item.key;
      }
    }
    if (field) {
      fieldStale_ = false;
      fieldWaits_ = 0;
    } else if (fieldStale_ && fieldWaits_ < UINT8_MAX) {
      ++fieldWaits_;
    }
  }

 private:
  int16_t held_ = NONE;
  bool fieldStale_ = false;
  uint8_t fieldWaits_ = 0;
  int16_t shown_[MAX_SHOWN] = {};
  size_t shownCount_ = 0;

  void forget(const size_t i) {
    for (size_t s = i + 1; s < shownCount_; ++s) shown_[s - 1] = shown_[s];
    --shownCount_;
  }
};

// Ghost hygiene for the area feedback: once more than `threshold` small-area refreshes have run since the last full
// frame, one ordinary full refresh after typing pauses for `pauseMs`; never while a finger or button is down or
// anything waits to be shown. Unsigned arithmetic, so millis() wrapping around is harmless.
inline bool glassCleanDue(const uint32_t regionsSinceFull, const uint32_t threshold, const uint32_t nowMs,
                          const uint32_t lastInputMs, const uint32_t pauseMs, const bool inputDown,
                          const bool workWaiting) {
  if (regionsSinceFull <= threshold || inputDown || workWaiting) return false;
  return static_cast<uint32_t>(nowMs - lastInputMs) >= pauseMs;
}
