#pragma once

// The CrossFade Library's arithmetic, pure so the host tests check it (test/crossfade_library): which index row an
// entry on the Recent tab shows (the recently opened books pinned on top), how many rows or covers a page holds, the
// page an entry is on, the "1–6 / 393" count, and where the keys move the ring among the books.

#include <cstddef>
#include <cstdint>
#include <cstdio>

namespace cf::library {

constexpr uint16_t kNoRow = 0xFFFF;
constexpr int kMaxPins = 16;  // at least RecentBooksStore::MAX_RECENT_BOOKS

// --- The Recent tab's pinned books -----------------------------------------------------------------------------
// The recently opened books (RecentBooksStore, newest first) sit on top of the Recent tab; the index rows below
// skip the ones already pinned, so no book shows twice. A pinned book the index does not hold (opened from Browse
// Files outside /books) still shows: it has no row to skip.
struct Pins {
  uint8_t shown = 0;  // pinned books on top of the page list; 0: no pins (other tabs, a search, oldest first)
  uint8_t skipCount = 0;
  uint16_t skip[kMaxPins] = {};  // the pinned books' rows in the current order, ascending
};

// From each pinned book's row in the index's RecentAsc order (kNoRow: not in the index), for `indexRows` rows.
// descending: the newest-first order (rows counted from the other end). shown: whether the pins are on top now.
inline Pins pinsFor(const uint16_t* ascRows, const int count, const int indexRows, const bool descending,
                    const bool shown) {
  Pins p;
  if (!shown || count <= 0) return p;
  p.shown = static_cast<uint8_t>(count > kMaxPins ? kMaxPins : count);
  for (int i = 0; i < p.shown; ++i) {
    if (ascRows[i] == kNoRow || ascRows[i] >= indexRows) continue;
    const uint16_t row = descending ? static_cast<uint16_t>(indexRows - 1 - ascRows[i]) : ascRows[i];
    int at = p.skipCount++;
    while (at > 0 && p.skip[at - 1] > row) {  // kept ascending
      p.skip[at] = p.skip[at - 1];
      --at;
    }
    p.skip[at] = row;
  }
  return p;
}

// Entries in the list: the pins, then the index rows not pinned.
inline int entryCount(const Pins& p, const int indexRows) { return indexRows + p.shown - p.skipCount; }

// The index row of an entry at or after the pins (entry >= p.shown).
inline int rowFor(const Pins& p, const int entry) {
  int row = entry - p.shown;
  for (int i = 0; i < p.skipCount; ++i) {
    if (p.skip[i] <= row) ++row;
  }
  return row;
}

// --- Pages ------------------------------------------------------------------------------------------------------
// Even rows that fill the band top..bottom: as many whole rows as fit at minRowH, sharing the band equally.
struct ListLayout {
  int rows = 1;
  int rowH = 0;
};
inline ListLayout listLayout(const int top, const int bottom, const int minRowH) {
  ListLayout l;
  const int band = bottom - top;
  l.rows = minRowH > 0 && band >= minRowH ? band / minRowH : 1;
  l.rowH = band > 0 ? band / l.rows : minRowH;
  return l;
}

// Covers three across in contentW, the mock-up's 124 x 176 at 424 px with 26 px between; as many rows as fit in
// top..bottom with `belowCover` px under each cover (its title and progress line), 22 px between rows, or 12 when
// that fits one more row.
struct GridLayout {
  int cols = 3;
  int rows = 1;
  int gap = 26;
  int cellW = 124;
  int coverH = 176;
  int pitch = 0;  // from one row's top to the next
};
inline GridLayout gridLayout(const int contentW, const int top, const int bottom, const int belowCover) {
  GridLayout g;
  g.cellW = (contentW - (g.cols - 1) * g.gap) / g.cols;
  g.coverH = g.cellW * 176 / 124;
  constexpr int kRowGap = 22;
  constexpr int kTightRowGap = 12;  // when it makes room for one more row (the larger text sizes)
  const int band = bottom - top;
  const auto rowsAt = [&](const int pitch) { return pitch > 0 && band >= pitch ? band / pitch : 1; };
  g.pitch = g.coverH + belowCover + kRowGap;
  g.rows = rowsAt(g.pitch);
  if (rowsAt(g.coverH + belowCover + kTightRowGap) > g.rows) {
    g.pitch = g.coverH + belowCover + kTightRowGap;
    g.rows = rowsAt(g.pitch);
  }
  return g;
}

// The first entry of the page that holds `entry`.
inline int pageStart(const int entry, const int perPage) {
  if (perPage <= 0 || entry <= 0) return 0;
  return entry / perPage * perPage;
}
// A page start kept inside a list of `count` (the last page when it is past the end).
inline int clampPage(const int first, const int count, const int perPage) {
  if (count <= 0 || perPage <= 0) return 0;
  return pageStart(first < count ? first : count - 1, perPage);
}
inline int nextPage(const int first, const int count, const int perPage) {
  return first + perPage < count ? first + perPage : first;
}
inline int previousPage(const int first, const int perPage) { return first >= perPage ? first - perPage : 0; }

// "1–6 / 393": the page's first and last entry (counted from 1) out of all. Nothing when the list is empty.
inline void countLabel(char* out, const size_t cap, const int first, const int perPage, const int count) {
  if (!out || cap == 0) return;
  out[0] = 0;
  if (count <= 0 || perPage <= 0) return;
  const int last = first + perPage < count ? first + perPage : count;
  snprintf(out, cap, "%d\xE2\x80\x93%d / %d", first + 1, last, count);
}

// --- Where the Library was left -----------------------------------------------------------------------------------
// The tab, each tab's sort direction and the page's first entry, kept in RTC memory (across restarts and deep sleep;
// anything at all after a power-on), for the in-book sheet's "‹ Library", which opens the Library there again.
struct Place {
  uint32_t mark;
  uint8_t tab;
  uint8_t descendingTabs;  // bit n: tab n newest or Z first
  uint16_t first;
  uint32_t sum;
};
constexpr uint32_t kPlaceMark = 0x4C504643u;  // "CFPL"

inline uint32_t placeSum(const Place& p) {
  const uint32_t fields[4] = {p.mark, p.tab, p.descendingTabs, p.first};
  uint32_t h = 2166136261u;  // FNV-1a
  for (const uint32_t v : fields) {
    h ^= v;
    h *= 16777619u;
  }
  return h;
}

inline void sealPlace(Place& p, const int tab, const uint8_t descendingTabs, const int first) {
  p.mark = kPlaceMark;
  p.tab = static_cast<uint8_t>(tab);
  p.descendingTabs = descendingTabs;
  p.first = static_cast<uint16_t>(first < 0 ? 0 : first > 0xFFFF ? 0xFFFF : first);
  p.sum = placeSum(p);
}

// tabs: how many tabs the Library has.
inline bool placeValid(const Place& p, const int tabs) {
  return p.mark == kPlaceMark && p.sum == placeSum(p) && p.tab < tabs && (p.descendingTabs >> tabs) == 0;
}

// --- The keys (8a, a reader without a touchscreen) ----------------------------------------------------------------
// The entries the keys step through, one a press in the list and in the covers alike (the older button firmware's
// Library: the covers in reading order): the books 0..books-1, then the search's Find row at findEntry (-1: none; in
// the covers it starts a row of its own, so a gap may lie between the last book and it).
constexpr int kStepAbove = -1;  // before the first book: the tabs over the books
constexpr int kStepEnd = -2;    // past the last entry: nothing that way

inline bool entryShown(const int entry, const int books, const int findEntry) {
  return (entry >= 0 && entry < books) || (findEntry >= 0 && entry == findEntry);
}

// The entry before (delta -1) or after (+1) entry, over the gap before the Find row.
inline int entryStep(const int entry, const int books, const int findEntry, const int delta) {
  const int last = findEntry >= 0 ? findEntry : books - 1;
  if (last < 0 || !entryShown(entry, books, findEntry)) return kStepEnd;
  const int t = entry + delta;
  if (t < 0) return kStepAbove;
  if (t > last) return kStepEnd;
  if (entryShown(t, books, findEntry)) return t;
  return delta > 0 ? findEntry : books - 1;
}

// The entry the ring was on when the Library was left for a book, kept in RTC memory beside Place so that Back from
// the book brings it there again (-1: none, or nothing valid).
constexpr uint32_t sealFocus(const int entry) {
  const uint32_t e = static_cast<uint32_t>(entry < 0 ? 0 : entry > 0xFFFF ? 0xFFFF : entry);
  return e | ((~e & 0xFFFFu) << 16);
}
constexpr int focusOf(const uint32_t sealed) {
  return ((sealed >> 16) ^ (sealed & 0xFFFFu)) == 0xFFFFu ? static_cast<int>(sealed & 0xFFFFu) : -1;
}

}  // namespace cf::library
