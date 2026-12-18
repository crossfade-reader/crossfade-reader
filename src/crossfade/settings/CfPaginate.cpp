#include "CfPaginate.h"

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO || defined(CF_HOST_TEST)

namespace cf::settings {

namespace {

// Rows from `first` that fit between top and bottom. Always at least one (a row taller than a screen gets its own).
int fitFrom(const PageRow* rows, const int count, const int first, const int top, const int bottom, const int keep) {
  int y = top;
  int n = 0;
  for (int i = first; i < count; ++i) {
    const bool label = i == first || rows[i].startsSection;
    const int need = (label ? rows[i].labelHeight : 0) + rows[i].height;
    if (y + need > bottom && n > 0) break;
    y += need;
    ++n;
  }
  const int cut = first + n;  // the next screen's first row
  if (keep <= 1 || cut >= count || rows[cut].startsSection) return n;
  // The break falls inside a section: [start, end) on the whole page, `before` of its rows on this screen.
  int start = cut;
  while (start > 0 && !rows[start].startsSection) --start;
  int end = cut + 1;
  while (end < count && !rows[end].startsSection) ++end;
  const int before = cut - (start > first ? start : first);
  const int after = end - cut;
  if (after < keep && before - (keep - after) >= keep) return n - (keep - after);  // carry more of it over
  if ((after < keep || before < keep) && start > first) return start - first;   // move the section over whole
  return n;
}

// How far down a screen that holds rows [first, end) from `top` reaches.
int bottomOf(const PageRow* rows, const int first, const int end, const int top) {
  int y = top;
  for (int i = first; i < end; ++i) y += (i == first || rows[i].startsSection ? rows[i].labelHeight : 0) + rows[i].height;
  return y;
}

// Screens that end no lower than `limit`: each ends at the last place that keeps under it, a place being a section
// break or where the full-screen rule would end that screen. The number of screens (starts filled), or maxScreens + 1
// when the rows do not go in that way.
int plan(const PageRow* rows, const int count, const int firstTop, const int laterTop, const int bottom,
         const int keep, const int limit, int* starts, const int maxScreens) {
  int screens = 0;
  int first = 0;
  while (first < count) {
    if (screens == maxScreens) return maxScreens + 1;
    const int top = screens == 0 ? firstTop : laterTop;
    const int full = first + fitFrom(rows, count, first, top, bottom, keep);
    // A row taller than the screen has one of its own, and counts as reaching the screen's foot.
    const int depth = bottomOf(rows, first, full, top);
    int end = (depth < bottom ? depth : bottom) <= limit ? full : -1;
    for (int j = full - 1; end < 0 && j > first; --j) {
      if (rows[j].startsSection && bottomOf(rows, first, j, top) <= limit) end = j;
    }
    if (end < 0) return maxScreens + 1;
    starts[screens++] = first;
    first = end;
  }
  return screens;
}

}  // namespace

int paginate(const PageRow* rows, const int count, const int firstTop, const int laterTop, const int bottomAlone,
             const int bottomPaged, int* starts, const int maxScreens, const int keep, const bool even) {
  if (maxScreens <= 0) return 0;
  starts[0] = 0;
  if (count <= 0 || fitFrom(rows, count, 0, firstTop, bottomAlone, 1) >= count) return 1;
  // Every screen as full as it goes: how many screens that takes.
  const int most = plan(rows, count, firstTop, laterTop, bottomPaged, keep, bottomPaged, starts, maxScreens);
  if (most > maxScreens) {
    // More rows than the screens allowed hold: as many full screens as allowed (the rest is not shown).
    int first = 0;
    for (int k = 0; k < maxScreens; ++k) {
      starts[k] = first;
      first += fitFrom(rows, count, first, k == 0 ? firstTop : laterTop, bottomPaged, keep);
    }
    return maxScreens;
  }
  if (!even) return most;
  // As many screens or fewer, the deepest of them as shallow as the section breaks allow: the screens come out even
  // rather than full ones and a stub. (A limit no other place meets leaves the full-screen breaks.)
  int lo = laterTop < firstTop ? laterTop : firstTop;
  int hi = bottomPaged;
  while (lo < hi) {
    const int mid = lo + (hi - lo) / 2;
    if (plan(rows, count, firstTop, laterTop, bottomPaged, keep, mid, starts, maxScreens) <= most) {
      hi = mid;
    } else {
      lo = mid + 1;
    }
  }
  return plan(rows, count, firstTop, laterTop, bottomPaged, keep, hi, starts, maxScreens);
}

}  // namespace cf::settings

#endif
