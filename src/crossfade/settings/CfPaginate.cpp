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

}  // namespace

int paginate(const PageRow* rows, const int count, const int firstTop, const int laterTop, const int bottomAlone,
             const int bottomPaged, int* starts, const int maxScreens, const int keep) {
  if (maxScreens <= 0) return 0;
  starts[0] = 0;
  if (count <= 0 || fitFrom(rows, count, 0, firstTop, bottomAlone, 1) >= count) return 1;
  int screens = 0;
  int first = 0;
  while (first < count && screens < maxScreens) {
    starts[screens] = first;
    first += fitFrom(rows, count, first, screens == 0 ? firstTop : laterTop, bottomPaged, keep);
    ++screens;
  }
  return screens;
}

}  // namespace cf::settings

#endif
