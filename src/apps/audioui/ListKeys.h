#pragma once

// The audio apps' iPod-style lists worked with keys alone (8a, AudioKeys.h): pure, host-tested
// (test/crossfade_ui).

#include <cstdint>

#include "crossfade/ui/CfFocus.h"

namespace apps::audioui {

// Up/Down on a list of `count` rows: the cursor one row on (delta +1) or back; a press goes round at the ends, a held
// key stops there. -1 for an empty list.
inline int listStep(const int cursor, const int count, const int delta, const bool repeat) {
  return cf::ui::focusStep(cursor, count, delta, !repeat);
}

// Left/Right on such a list of `count` rows, `rows` to a page (dir +1: the next page), as the older button firmware's
// Music list does it: the first row shown (top) moves a page, stopping where the last page is full; the cursor moves a
// page too, kept on the rows shown and in the list (so at the last page it comes to the last row, at the first to the
// first). Returns the new cursor and sets top.
inline int listPage(const int cursor, int& top, const int rows, const int count, const int dir) {
  if (count <= 0 || rows <= 0) return cursor;
  const int maxTop = count > rows ? count - rows : 0;
  int t = top + dir * rows;
  t = t < 0 ? 0 : t > maxTop ? maxTop : t;
  int c = cursor + dir * rows;
  if (c > count - 1) c = count - 1;
  if (c > t + rows - 1) c = t + rows - 1;
  if (c < t) c = t;
  top = t;
  return c;
}

// Up/Down on a page drawn by hand whose rows come in pages (8a: the Find pages, Audiobooks' Downloads): one target a
// press in reading order (a row and its end button are two), the page following the ring. What the key does:
enum class PagedStep : uint8_t {
  Walk,      // to the next target that way on this page (KeyPage::walk(), no going round)
  NextPage,  // the page after (held, or asked for), the ring on its first row
  PrevPage,  // the page before, the ring on its last row
  First,     // round to the first row of all, on its page
  Last,      // round to the last row held, on its page
  Round,     // a page without rows: round among its targets (KeyPage::walk() going round)
  Stay,      // a held key at the end: nothing
};
// down: Down (else Up); repeat: a held key's repeat (it stops at the ends, a press goes round); ahead: a target lies
// that way on this page; firstRowLater: Up from the first row shown (the row, not its end button) of a page after the
// first; pageAfter: a page after this one (rows held past it, or more to ask for); rows: the list has rows.
constexpr PagedStep pagedStep(const bool down, const bool repeat, const bool ahead, const bool firstRowLater,
                              const bool pageAfter, const bool rows) {
  if (!down && firstRowLater) return PagedStep::PrevPage;
  if (ahead) return PagedStep::Walk;
  if (down && pageAfter) return PagedStep::NextPage;
  if (repeat) return PagedStep::Stay;
  if (!rows) return PagedStep::Round;
  return down ? PagedStep::First : PagedStep::Last;
}

// A choice of two side by side (8a, as Settings > Audio's Output: one target, the ring round both): Left or Right as
// the option on that side of the chosen one (step: cf::ui::sideStep(); the first option is at the start edge). -1:
// nothing that way (no going round).
constexpr int pairSide(const int chosen, const int step) {
  const int to = chosen + step;
  return to == 0 || to == 1 ? to : -1;
}

}  // namespace apps::audioui
