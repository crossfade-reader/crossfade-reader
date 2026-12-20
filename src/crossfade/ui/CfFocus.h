#pragma once

// The CrossFade screens worked with keys, on a reader without a touchscreen (the X4 Classic; 8a). One focus model
// for every screen: a highlight on one thing at a time, moved by the keys, and Confirm acts on what it marks as a
// tap on it would. The highlight is a thick black ring; nothing else on the page (no button hints, no words) says
// where the keys are. Touch readers draw no ring and take none of this: focusShown() is false there.
//
// The keys, as agreed: the side pair is Up/Down; the front-left key is Back and Confirm; the front-right key is
// Left/Right. Power is not used. A press moves one step; a held key repeats (KeyRepeat: after 400 ms, then every
// 150 ms). A press wraps at the ends, a repeat stops there. Back does what the page's back link does, so repeated
// presses come back to Home.
//
// The lists (UiListActivity, UiTabListActivity) take it whole: Up/Down move one row and the page follows it;
// Left/Right turn the page, or on a tabbed list switch the tab. A screen drawn by hand keeps the HitTable of what it
// drew (CfGeometry.h) and a PageFocus: the keys move among its targets by direction (focusNeighbour()), the focus stays
// on the same target between redraws (HitFocus), and Confirm acts on the target as a tap there does. A page split
// into screens has them turned at the ends; a control that takes Left/Right (a segmented choice, a level) keeps them.
//
// Right to left the ring goes around the box where the page drew it (mirrored), and Left/Right go the way the keys
// point: sideStep() turns a key into a step through an order laid out from the start edge.
//
// The model and the key logic are pure (host tests: test/crossfade_ui); focusShown(), the ring and poll() are the
// firmware's (CfFocus.cpp).

#include <cstdint>
#include <cstdlib>

#include "CfGeometry.h"
#include "apps/KeyRepeat.h"

class GfxRenderer;
class MappedInputManager;

namespace cf::ui {

// The ring: a kFocusLine px black frame. A list row's ring runs across the row's band and kFocusRowOut px into the
// side padding on each side, clear of the row's text (which starts at the content edge).
constexpr int kFocusLine = 3;
constexpr int kFocusRowOut = 12;

// The ring on a keyboard's key (the keys stand 5 px apart, too close for kFocusOut): kFocusLine px of black from
// kKeyRingIn px outside the key, so a px of paper keeps it off the key and another off the next key. On a dark key
// (Done, a key drawn pressed) a line of paper inside the key's edge as well, so that it shows on black (keyRing()).
constexpr int kKeyRingIn = 1;
struct RingBox {
  int x, y, w, h;
};
// The frame keyRing() draws (kFocusLine thick, inward from this box) around the key x, y, w, h.
constexpr RingBox keyRingBox(const int x, const int y, const int w, const int h) {
  return {x - kKeyRingIn - kFocusLine, y - kKeyRingIn - kFocusLine, w + 2 * (kKeyRingIn + kFocusLine),
          h + 2 * (kKeyRingIn + kFocusLine)};
}

// One step of a focus index among count items (delta +1 or -1). A press (wrap) goes from the last to the first and
// back; a repeat stops at the ends. An index outside the items lands on the first (+1) or the last (-1); no items: -1.
constexpr int focusStep(const int index, const int count, const int delta, const bool wrap) {
  if (count <= 0) return -1;
  if (index < 0 || index >= count) return delta > 0 ? 0 : count - 1;
  const int next = index + delta;
  if (next >= 0 && next < count) return next;
  if (!wrap) return index;
  return next < 0 ? count - 1 : 0;
}

// The row a list's focus rests on (CfListPager): `row` held to the list's count rows and, while it cannot take the
// focus (takes(r) false: a section label, a row that is off), passed on in direction dir (+1 down, -1 up). wrap (a
// press, or a page turned): round past the end. Else (a held key's repeat) no going round: on to the end, then back the
// other way, so that a held key stops at the last row that can take it, as focusStep() stops it. The row as held when
// none can take it.
template <typename Takes>
int focusRest(int row, const int count, const int dir, const bool wrap, Takes takes) {
  row = row < count - 1 ? row : count - 1;
  row = row > 0 ? row : 0;
  if (wrap) {
    for (int tries = 0; tries < count; ++tries) {
      if (takes(row)) return row;
      row = (row + dir + count) % count;
    }
    return row;
  }
  for (int r = row; r >= 0 && r < count; r += dir) {
    if (takes(r)) return r;
  }
  for (int r = row - dir; r >= 0 && r < count; r -= dir) {
    if (takes(r)) return r;
  }
  return row;
}

// Left or Right as a step through an order the page lays out from its start edge (tabs, pages, a row of buttons):
// left to right, Right is +1; right to left, where the first is at the right, Right is -1.
constexpr int sideStep(const bool right, const bool rtl) { return right != rtl ? 1 : -1; }

enum class FocusDir : uint8_t { Up, Down, Left, Right };

// The gap between the spans a..a+aw and b..b+bw (0 when they overlap).
constexpr int spanGap(const int a, const int aw, const int b, const int bw) {
  return b >= a + aw ? b - (a + aw) : (a >= b + bw ? a - (b + bw) : 0);
}

// Targets of a page that the keys pass over (a page's own reasons: Home's carousel stacks, which Left and Right
// work). The back link is never in a page's table (HeaderBackTapTarget), so it needs no skipping.
using FocusSkip = bool (*)(const Hit& hit, const void* ctx);
inline bool focusTakes(const Hit& h, const FocusSkip skip, const void* ctx) { return !skip || !skip(h, ctx); }

// The target of `hits` to move to from target `from` in direction dir: of the targets whose centre lies past from's
// edge that way, the nearest by the gap between the boxes, the gap along dir counted once and the gap across it twice
// (a target straight ahead, overlapping from's span, beats a nearer one off to the side); a tie goes to the centre
// nearer across, then to the target added first. -1 when none lies that way; from outside the table gives the first
// target (-1 for an empty table). Boxes as drawn, so right to left needs nothing more. Targets `skip` names are passed
// over.
inline int focusNeighbour(const HitTable& hits, const int from, const FocusDir dir, const FocusSkip skip = nullptr,
                          const void* ctx = nullptr) {
  const int n = hits.size();
  if (n <= 0) return -1;
  if (from < 0 || from >= n) {
    for (int i = 0; i < n; ++i) {
      if (focusTakes(hits.at(i), skip, ctx)) return i;
    }
    return -1;
  }
  const Hit& f = hits.at(from);
  const bool vertical = dir == FocusDir::Up || dir == FocusDir::Down;
  int best = -1;
  long bestScore = 0;
  long bestOff = 0;
  for (int i = 0; i < n; ++i) {
    if (i == from || !focusTakes(hits.at(i), skip, ctx)) continue;
    const Hit& c = hits.at(i);
    bool ahead = false;
    switch (dir) {
      case FocusDir::Up:
        ahead = c.y + c.h / 2 < f.y;
        break;
      case FocusDir::Down:
        ahead = c.y + c.h / 2 >= f.y + f.h;
        break;
      case FocusDir::Left:
        ahead = c.x + c.w / 2 < f.x;
        break;
      case FocusDir::Right:
        ahead = c.x + c.w / 2 >= f.x + f.w;
        break;
    }
    if (!ahead) continue;
    const long along = vertical ? spanGap(f.y, f.h, c.y, c.h) : spanGap(f.x, f.w, c.x, c.w);
    const long across = vertical ? spanGap(f.x, f.w, c.x, c.w) : spanGap(f.y, f.h, c.y, c.h);
    const long score = along + 2 * across;
    const long off = vertical ? std::labs(static_cast<long>((c.x + c.w / 2) - (f.x + f.w / 2)))
                              : std::labs(static_cast<long>((c.y + c.h / 2) - (f.y + f.h / 2)));
    if (best < 0 || score < bestScore || (score == bestScore && off < bestOff)) {
      best = i;
      bestScore = score;
      bestOff = off;
    }
  }
  return best;
}

// Up or Down pressed at the last target that way: the target at the far end, round again (the top one going down,
// the bottom one going up), the one nearest `from` across on a tie, and then the first in the table going down, the
// last going up (reading order). -1 when there is none other than from.
inline int focusWrap(const HitTable& hits, const int from, const FocusDir dir, const FocusSkip skip = nullptr,
                     const void* ctx = nullptr) {
  if (dir != FocusDir::Up && dir != FocusDir::Down) return -1;
  const bool down = dir == FocusDir::Down;
  const int fromX = from >= 0 && from < hits.size() ? hits.at(from).x + hits.at(from).w / 2 : 0;
  int best = -1;
  int bestY = 0;
  long bestOff = 0;
  for (int i = 0; i < hits.size(); ++i) {
    const Hit& c = hits.at(i);
    if (i == from || !focusTakes(c, skip, ctx)) continue;
    const int y = c.y + c.h / 2;
    const long off = std::labs(static_cast<long>(c.x + c.w / 2 - fromX));
    const bool further = down ? y < bestY : y > bestY;
    const bool nearer = down ? off < bestOff : off <= bestOff;
    if (best < 0 || further || (y == bestY && nearer)) {
      best = i;
      bestY = y;
      bestOff = off;
    }
  }
  return best;
}

// A walk through a page's targets one at a time (Home's Tiles and Index, 8a: the side keys walk the outline block to
// block, as the older button firmware's Cosmos home does): by rank first (the page's own grouping and numbering,
// lower first), then top to bottom by the box's top, then from the start edge (the left; right to left the right),
// then the order the page added them. rank may be null (all 0).
using WalkRank = int (*)(const Hit& hit, const void* ctx);

inline bool walkBefore(const HitTable& hits, const int a, const int b, const bool rtl, const WalkRank rank,
                       const void* ctx) {
  const Hit& ha = hits.at(a);
  const Hit& hb = hits.at(b);
  const int ra = rank ? rank(ha, ctx) : 0;
  const int rb = rank ? rank(hb, ctx) : 0;
  if (ra != rb) return ra < rb;
  if (ha.y != hb.y) return ha.y < hb.y;
  const int sa = rtl ? -(ha.x + ha.w) : ha.x;
  const int sb = rtl ? -(hb.x + hb.w) : hb.x;
  if (sa != sb) return sa < sb;
  return a < b;
}

// The target after (delta +1) or before (-1) `from` in the walk; past the last (or the first) a press (wrap) goes
// round, a held key stops (-1). From outside the table: the first (+1) or the last (-1). -1 when nothing can take it.
inline int walkStep(const HitTable& hits, const int from, const int delta, const bool wrap, const bool rtl,
                    const WalkRank rank = nullptr, const void* rankCtx = nullptr, const FocusSkip skip = nullptr,
                    const void* skipCtx = nullptr) {
  const int n = hits.size();
  const bool inside = from >= 0 && from < n;
  int best = -1;   // the nearest after (or before) from
  int round = -1;  // the first (or the last) of all, for going round
  for (int i = 0; i < n; ++i) {
    if (i == from || !focusTakes(hits.at(i), skip, skipCtx)) continue;
    const bool ahead = !inside || (delta > 0 ? walkBefore(hits, from, i, rtl, rank, rankCtx)
                                             : walkBefore(hits, i, from, rtl, rank, rankCtx));
    if (ahead && (best < 0 || (delta > 0 ? walkBefore(hits, i, best, rtl, rank, rankCtx)
                                         : walkBefore(hits, best, i, rtl, rank, rankCtx)))) {
      best = i;
    }
    if (round < 0 || (delta > 0 ? walkBefore(hits, i, round, rtl, rank, rankCtx)
                                : walkBefore(hits, round, i, rtl, rank, rankCtx))) {
      round = i;
    }
  }
  if (best >= 0) return best;
  return wrap ? round : -1;
}

// The keys' focus on a page drawn by hand: one target of the page's HitTable, kept between redraws by what it is (its
// id and value) rather than its place in the table, so a page drawn again with a row more or less keeps it on the
// same thing; a target that went away hands it to the one nearest where it was. Pure: the page keeps it under its
// render lock, as it does its table.
class HitFocus {
 public:
  // The next settle() goes to this target where the page draws it (a page that opens on a given one).
  void focusOn(const int id, const int value) {
    last_ = Hit{0, 0, 0, 0, static_cast<int16_t>(id), static_cast<int16_t>(value)};
    set_ = false;
    wanted_ = true;
  }
  // The first target, on the next settle().
  void reset() {
    set_ = false;
    wanted_ = false;
    end_ = 0;
  }
  // The top target (last false) or the bottom one, on the next settle(): a screen turned to by a key.
  void toEnd(const bool last) {
    reset();
    end_ = last ? 2 : 1;
  }
  // Render task, once the page has filled its table: the index of the target the focus is on now. The same target
  // as before where it is still drawn, else the one nearest where that was, else the first; -1 when none can take it.
  int settle(const HitTable& hits, const FocusSkip skip = nullptr, const void* ctx = nullptr) {
    int at = -1;
    if (end_ != 0) {
      at = focusWrap(hits, -1, end_ == 2 ? FocusDir::Up : FocusDir::Down, skip, ctx);
      end_ = 0;
    }
    if (at < 0) at = find(hits, skip, ctx);
    if (at < 0 && set_) at = nearest(hits, skip, ctx);
    if (at < 0) at = focusNeighbour(hits, -1, FocusDir::Down, skip, ctx);
    if (at >= 0) {
      last_ = hits.at(at);
      set_ = true;
      wanted_ = false;
    }
    return at;
  }
  // Main task: a direction key. wrap (a press): Up or Down at the last target that way goes round (focusWrap).
  // Returns the index moved to, -1 when the focus stays (nothing lies that way).
  int move(const HitTable& hits, const FocusDir dir, const bool wrap, const FocusSkip skip = nullptr,
           const void* ctx = nullptr) {
    int from = find(hits, skip, ctx);
    if (from < 0) {
      from = settle(hits, skip, ctx);
      return from;  // nothing was focused: the first target is the move
    }
    int to = focusNeighbour(hits, from, dir, skip, ctx);
    if (to < 0 && wrap) to = focusWrap(hits, from, dir, skip, ctx);
    if (to < 0 || to == from) return -1;
    last_ = hits.at(to);
    set_ = true;
    return to;
  }
  // The index of the target the focus is on in `hits`, -1 when it is not there.
  int find(const HitTable& hits, const FocusSkip skip = nullptr, const void* ctx = nullptr) const {
    if (!set_ && !wanted_) return -1;
    for (int i = 0; i < hits.size(); ++i) {
      const Hit& h = hits.at(i);
      if (h.id == last_.id && h.value == last_.value && focusTakes(h, skip, ctx)) return i;
    }
    return -1;
  }
  // What the focus was last on (its box as last drawn); false before the first settle().
  bool current(Hit& out) const {
    if (!set_) return false;
    out = last_;
    return true;
  }

 private:
  // The target whose centre is nearest the centre of the box the focus was on.
  int nearest(const HitTable& hits, const FocusSkip skip, const void* ctx) const {
    const long cx = last_.x + last_.w / 2;
    const long cy = last_.y + last_.h / 2;
    int best = -1;
    long bestD = 0;
    for (int i = 0; i < hits.size(); ++i) {
      const Hit& h = hits.at(i);
      if (!focusTakes(h, skip, ctx)) continue;
      const long dx = h.x + h.w / 2 - cx;
      const long dy = h.y + h.h / 2 - cy;
      const long d = dx * dx + dy * dy;
      if (best < 0 || d < bestD) {
        best = i;
        bestD = d;
      }
    }
    return best;
  }

  Hit last_{};
  bool set_ = false;     // last_ is the target the focus is on
  bool wanted_ = false;  // last_ names a target asked for (focusOn), not yet found
  uint8_t end_ = 0;      // toEnd(): 1 the top target, 2 the bottom one
};

// What the keys did, one event per main-loop pass.
struct FocusKey {
  enum class Kind : uint8_t { None, Up, Down, Left, Right, Confirm, Back };
  Kind kind = Kind::None;
  bool repeat = false;  // an auto-repeat step of a held key (else its press); Confirm: held past the hold time
  bool release = false;  // Left or Right let go (SideRelease; the audio apps' players, 8a)
};

// Left and Right let go (8a, the audio apps' players: a short press acts when its key is let go, a held one steps
// while it is held). Fed every pass with each key's press and whether it is down now; a key that was pressed is
// reported once when it is up again, on a later pass than its press (a press and a release inside one pass too).
// Pure.
class SideRelease {
 public:
  void update(const bool leftPressed, const bool leftDown, const bool rightPressed, const bool rightDown) {
    step(0, leftPressed, leftDown);
    step(1, rightPressed, rightDown);
  }
  // The key let go since the last take (Left before Right), once; None when there is none.
  FocusKey::Kind take() {
    for (int i = 0; i < 2; ++i) {
      if (!let_[i]) continue;
      let_[i] = false;
      return i == 0 ? FocusKey::Kind::Left : FocusKey::Kind::Right;
    }
    return FocusKey::Kind::None;
  }

 private:
  void step(const int i, const bool pressed, const bool down) {
    if (pressed) {
      armed_[i] = true;  // reported on a later pass, even when it is already up again
      return;
    }
    if (armed_[i] && !down) {
      armed_[i] = false;
      let_[i] = true;
    }
  }
  bool armed_[2] = {};
  bool let_[2] = {};
};

// Left or Right on a player (8a): what a press, its repeats and its release add up to. A short press acts when it is
// let go (Tap); held past KeyRepeat's delay it steps once per repeat (Hold, steps counting from 1) and ends when let go
// (End, steps as held). The other key pressed meanwhile starts its own. Pure.
struct SideHoldStep {
  enum class Kind : uint8_t { None, Tap, Hold, End };
  Kind kind = Kind::None;
  bool right = false;  // the key as it points (not mirrored)
  int steps = 0;
};
class SideHold {
 public:
  SideHoldStep update(const FocusKey& key) {
    SideHoldStep out;
    if (key.kind != FocusKey::Kind::Left && key.kind != FocusKey::Kind::Right) return out;
    const bool right = key.kind == FocusKey::Kind::Right;
    if (key.release) {
      if (!active_ || right != right_) return out;
      active_ = false;
      out.kind = steps_ > 0 ? SideHoldStep::Kind::End : SideHoldStep::Kind::Tap;
      out.right = right;
      out.steps = steps_;
      steps_ = 0;
      return out;
    }
    if (!key.repeat) {
      active_ = true;
      right_ = right;
      steps_ = 0;
      return out;
    }
    if (!active_ || right != right_) return out;
    ++steps_;
    out.kind = SideHoldStep::Kind::Hold;
    out.right = right;
    out.steps = steps_;
    return out;
  }
  // A hold under way (its End still to come).
  bool holding() const { return active_ && steps_ > 0; }
  void cancel() {
    active_ = false;
    steps_ = 0;
  }

 private:
  bool active_ = false;
  bool right_ = false;
  int steps_ = 0;
};

// The keys as the focus takes them. Up/Down/Left/Right on the press, then repeated while held; two of them held
// together repeat neither, until one is pressed again. Confirm and Back on the release, as the rest of the firmware
// takes them (a screen that also reads them itself, as the lists do, reads them first). One per screen: it keeps
// the repeat timing of each key.
class FocusKeys {
 public:
  // One pass of the keys: index 0..3 = Up, Down, Left, Right.
  struct Sample {
    bool pressed[4] = {};
    bool held[4] = {};
    bool confirmReleased = false;
    bool backReleased = false;
    bool confirmHeld = false;  // Confirm held past a screen's hold time (pollHeld()): its release is then none
    uint32_t ms = 0;
  };

  FocusKey step(const Sample& s) {
    int down = 0;
    for (int i = 0; i < 4; ++i) down += (s.pressed[i] || s.held[i]) ? 1 : 0;
    FocusKey out;
    if (down > 1) {
      for (KeyRepeat& r : repeat_) r.cancel();
    } else {
      for (int i = 0; i < 4; ++i) {
        const KeyRepeat::Step st = repeat_[i].update(s.pressed[i], s.held[i], s.ms);
        if (st != KeyRepeat::Step::None && out.kind == FocusKey::Kind::None) {
          out.kind = static_cast<FocusKey::Kind>(static_cast<int>(FocusKey::Kind::Up) + i);
          out.repeat = st == KeyRepeat::Step::Repeat;
        }
      }
    }
    if (out.kind == FocusKey::Kind::None) {
      if (s.confirmHeld) {
        out.kind = FocusKey::Kind::Confirm;
        out.repeat = true;
      } else if (s.confirmReleased) {
        out.kind = FocusKey::Kind::Confirm;
      } else if (s.backReleased) {
        out.kind = FocusKey::Kind::Back;
      }
    }
    return out;
  }

  // The same from the firmware's input (CfFocus.cpp).
  FocusKey poll(const MappedInputManager& input, uint32_t ms);
  // The same, with Confirm held for holdMs reported as Confirm with repeat set (a long touch's stand-in; the
  // release that follows is no Confirm). holdMs 0: as poll().
  FocusKey pollHeld(const MappedInputManager& input, uint32_t ms, unsigned long holdMs);

 private:
  KeyRepeat repeat_[4];
};

// Confirm and Back on a firmware screen that takes them on the press (8a): with the keys they act when let go, and
// only when they were pressed on this screen while it was in the same state. Taken on the press, a key that closed
// the screen (or moved it on to another state) left its release to whatever came up next, which took it as its own:
// Back went back two screens, Confirm opened the ringed row again. (WifiSelectionActivity keeps its own copy of
// this.) Pure: arm() every pass, then take().
class ReleaseGate {
 public:
  static constexpr uint8_t kConfirm = 1;
  static constexpr uint8_t kBack = 2;
  // This pass's presses (kConfirm | kBack) in the screen's state now (any number that changes when it does).
  void arm(const uint8_t pressed, const int state) {
    if (state != state_) {
      armed_ = 0;
      state_ = state;
    }
    armed_ |= pressed;
  }
  // The key (kConfirm or kBack) was let go this pass after a press here: true, once.
  bool take(const uint8_t key, const bool released) {
    if ((armed_ & key) == 0 || !released) return false;
    armed_ = static_cast<uint8_t>(armed_ & ~key);
    return true;
  }

 private:
  uint8_t armed_ = 0;
  int state_ = 0;
};

// What one pass of the keys asks of a page drawn by hand (PageFocus).
struct FocusPass {
  enum class Kind : uint8_t {
    None,   // nothing for the page
    Moved,  // the focus moved: draw the page again (one redraw)
    Tap,    // Confirm: do what a tap on `hit` does; x, y is its centre, as a tap there
    Side,   // Left or Right with nothing that way (or a page whose Left/Right are its own): step as sideStep()
    Back,   // Back: what the page's back link does
  };
  Kind kind = Kind::None;
  Hit hit{};
  int x = 0;
  int y = 0;
  int step = 0;
  bool right = false;  // Side: the key was Right (as it points, not mirrored)
  bool repeat = false;
};

// A page drawn by hand worked with the keys: its focus and its keys together. The page calls pass() in loop() and
// handles what it returns (a Tap as it handles a tap on that target), and ring() at the end of render(), after its
// table is filled. On a touch reader (focusShown() false) pass() reads nothing and ring() draws nothing, so the page
// is as it was.
class PageFocus {
 public:
  explicit PageFocus(const FocusSkip skip = nullptr, const void* ctx = nullptr) : skip_(skip), ctx_(ctx) {}
  HitFocus& focus() { return focus_; }
  const HitFocus& focus() const { return focus_; }

  // A key as the page takes it (pure; the page's render lock held). sideMoves: Left and Right move the focus among
  // the targets (else they are the page's own: Side, a control's choice). A page split into screens gives its screen and their count:
  // Up/Down past the last target that way turn to the next or the previous screen (a press goes round, a held key
  // stops at the ends), the focus on its top or bottom target; Left/Right with nothing that way turn it too, the
  // focus on its top target. The page draws the screen *page says (Moved).
  FocusPass apply(const FocusKey& key, const HitTable& hits, const bool sideMoves, const bool rtl, int* page = nullptr,
                  const int pages = 1) {
    FocusPass out;
    out.repeat = key.repeat;
    const bool paged = page && pages > 1;
    const auto turn = [&](const int step, const bool wrap, const bool last) {
      const int next = focusStep(*page, pages, step, wrap);
      if (next < 0 || next == *page) return false;
      *page = next;
      focus_.toEnd(last);
      out.kind = FocusPass::Kind::Moved;
      return true;
    };
    switch (key.kind) {
      case FocusKey::Kind::Up:
      case FocusKey::Kind::Down: {
        const bool down = key.kind == FocusKey::Kind::Down;
        const FocusDir dir = down ? FocusDir::Down : FocusDir::Up;
        if (focus_.move(hits, dir, !key.repeat && !paged, skip_, ctx_) >= 0) {
          out.kind = FocusPass::Kind::Moved;
        } else if (paged) {
          turn(down ? 1 : -1, !key.repeat, !down);
        }
        return out;
      }
      case FocusKey::Kind::Left:
      case FocusKey::Kind::Right: {
        const bool right = key.kind == FocusKey::Kind::Right;
        if (sideMoves) {
          if (focus_.move(hits, right ? FocusDir::Right : FocusDir::Left, false, skip_, ctx_) >= 0) {
            out.kind = FocusPass::Kind::Moved;
            return out;
          }
          if (paged && turn(sideStep(right, rtl), !key.repeat, false)) return out;
        }
        out.kind = FocusPass::Kind::Side;
        out.step = sideStep(right, rtl);
        out.right = right;
        return out;
      }
      case FocusKey::Kind::Confirm: {
        const int at = focus_.find(hits, skip_, ctx_);
        if (at < 0) return out;
        out.kind = FocusPass::Kind::Tap;
        out.hit = hits.at(at);
        out.x = out.hit.x + out.hit.w / 2;
        out.y = out.hit.y + out.hit.h / 2;
        return out;
      }
      case FocusKey::Kind::Back:
        out.kind = FocusPass::Kind::Back;
        return out;
      case FocusKey::Kind::None:
        break;
    }
    return out;
  }

  // The firmware's (CfFocus.cpp). Main task: one pass of the keys (takes the render lock while it reads the table,
  // and the page's screen and their count, as apply()).
  FocusPass pass(const MappedInputManager& input, const HitTable& hits, bool sideMoves = true, int* page = nullptr,
                 const int* pages = nullptr);
  // Render task, once the page has drawn and filled its table: the ring around the focused target (ringOn()), or
  // exactly around its box in `boxes` where the page put one there (same id and value: a word, a cover, a button
  // inside a wider target). Returns its index, -1 for none (and on a touch reader).
  int ring(const GfxRenderer& r, const HitTable& hits, const HitTable* boxes = nullptr);
  // Render task: settle the focus without drawing (a page that draws its own ring). Index, or -1.
  int settle(const HitTable& hits) { return focus_.settle(hits, skip_, ctx_); }

 private:
  FocusKeys keys_;
  HitFocus focus_;
  FocusSkip skip_;
  const void* ctx_;
};

// --- The firmware's half (CfFocus.cpp) --------------------------------------------------------------------------

// Whether the keys move a ring on this reader: it has no touchscreen.
bool focusShown();
// The ring around the box x, y, w, h as drawn on the page (already mirrored right to left), `out` px outside it on
// every side (a box with a frame of its own: the ring keeps clear of it).
void focusRing(const GfxRenderer& r, int x, int y, int w, int h, int out = 0);
// A list row's ring: the row's band from y, h high, across the content width and kFocusRowOut px beyond it.
void focusRow(const GfxRenderer& r, int y, int h);
// The ring a page's target gets by default: a row (as wide as most of the screen) as focusRow() does, kFocusRowOut
// px beyond its ends; anything smaller (a button, a tile) out to kFocusOut px outside its box, so that kFocusOut -
// kFocusLine px of paper keep it clear of the box's own border. Kept on the screen.
constexpr int kFocusOut = 6;
void ringOn(const GfxRenderer& r, const Hit& hit);
// A keyboard key's ring (keyRingBox()); dark: the key is black, and gets a 2 px line of paper inside its edge too.
void keyRing(const GfxRenderer& r, int x, int y, int w, int h, bool dark);

// Back and Confirm for a firmware screen that took them on the press (ReleaseGate), in every build: in the CrossFade
// look on a reader without a touchscreen (focusShown()) through the gate; anywhere else on the press, as before.
class ReleaseKeys {
 public:
  // Every pass, before back() or confirm(): the screen's state now.
  void pass(const MappedInputManager& input, int state);
  bool back(const MappedInputManager& input);
  bool confirm(const MappedInputManager& input);

 private:
  ReleaseGate gate_;
  bool keys_ = false;
};

}  // namespace cf::ui
