#include "CfWeatherPages.h"

#include <algorithm>

#if CROSSFADE_AUDIO || defined(CF_HOST_TEST)

namespace cf::home::wxpages {

int pageCount(const bool haveWeather) { return haveWeather ? kPages : 1; }

int turn(const int page, const int pages, const int delta) {
  const int to = page + delta;
  return to < 0 ? 0 : to >= pages ? (pages > 0 ? pages - 1 : 0) : to;
}

int next(const int page, const int pages) { return pages > 0 ? (page + 1) % pages : 0; }

int hourRows(const cosmos::Weather& w, HourRow* out, const int max) {
  int n = 0;
  // The fetch's own hour at the place: an hour of the day at or before it is tomorrow's. Without a fetch time
  // (no clock then) the hours running backwards tell.
  int fetchHour = -1;
  if (w.asOf != 0) {
    const int64_t local = static_cast<int64_t>(w.asOf) + w.utcOffset;
    fetchHour = static_cast<int>(((local % 86400) + 86400) % 86400 / 3600);
  }
  bool rolled = false;
  const auto add = [&](const cosmos::Weather::Hour& h) {
    if (h.hour < 0 || n >= max || n >= kHourRows) return;
    for (int i = 0; i < n; ++i) {
      if (out[i].hour == h.hour) return;  // a three-hour step that one of the next six already shows
    }
    if (fetchHour >= 0) {
      rolled = h.hour <= fetchHour;
    } else if (n > 0 && h.hour < out[n - 1].hour) {
      rolled = true;
    }
    HourRow& row = out[n++];
    row.hour = h.hour;
    row.nextDay = rolled;
    row.temperature = h.temperature;
    row.condition = h.condition;
    row.rainChance = h.rainChance;
  };
  for (int i = 0; i < w.nextCount && i < cosmos::Weather::kNext; ++i) add(w.next[i]);
  for (int i = 0; i < w.hourCount && i < cosmos::Weather::kHours; ++i) add(w.hours[i]);
  return n;
}

int uvBand(const int uvTenths) {
  const int index = (uvTenths + 5) / 10;
  return index < 3 ? 0 : index < 6 ? 1 : index < 8 ? 2 : index < 11 ? 3 : 4;
}

namespace {
// The widest of the first n days: beside each other with gap, or (gap < 0) the high over the low.
int widest(const int* hiW, const int* loW, const int n, const int gap) {
  int most = 0;
  for (int i = 0; i < n; ++i) {
    const int w = gap < 0 ? std::max(hiW[i], loW[i]) : hiW[i] + gap + loW[i];
    most = std::max(most, w);
  }
  return most;
}
}  // namespace

DaysFit fitDays(const int* hiW, const int* loW, const int count, const int rowW, const int space, const int minGap,
                const int margin, const bool stackFits) {
  DaysFit fit;
  if (count <= 0 || rowW <= 0) return fit;
  for (int n = count; n >= 1; --n) {
    const int room = rowW / n - margin;
    fit.days = n;
    if (widest(hiW, loW, n, space) <= room) {
      fit.gap = space;
      return fit;
    }
    if (widest(hiW, loW, n, minGap) <= room) {
      fit.gap = minGap;
      return fit;
    }
    if (stackFits && widest(hiW, loW, n, -1) <= room) {
      fit.stacked = true;
      fit.gap = 0;
      return fit;
    }
  }
  // Not even one day fits its whole row: one, as close as it goes.
  fit.days = 1;
  fit.gap = minGap;
  return fit;
}

int spreadKeep(const int* widths, const int n, const int strong, const int w, const int minGap, bool* keep) {
  if (n <= 0) return 0;
  int total = 0;
  for (int i = 0; i < n; ++i) {
    keep[i] = true;
    total += widths[i];
  }
  int kept = n;
  // From the item before the strong one backwards (then those after it), or from the last.
  int next = strong >= 0 && strong < n ? strong - 1 : n - 1;
  while (kept > 1 && total + minGap * (kept - 1) > w) {
    while (next >= 0 && (next == strong || !keep[next])) --next;
    if (next < 0) {
      next = n - 1;
      while (next >= 0 && (next == strong || !keep[next])) --next;
      if (next < 0) break;
    }
    keep[next] = false;
    total -= widths[next];
    --kept;
  }
  return kept;
}

int dayRowsShown(const int* minH, const int available, const int space) {
  if (!minH || available <= 0) return 0;
  const auto need = [minH](const int n) {
    int t = 0;
    for (int i = 0; i < n; ++i) t += minH[i];
    return t;
  };
  for (const int n : {10, 7}) {
    const int k = std::min(n, available);
    if (need(k) <= space) return k;
  }
  int k = 0;
  int used = 0;
  while (k < available && used + minH[k] <= space) used += minH[k++];
  return k;
}

int wordsChoice(const int wholeW, const int fallbackW, const int room) {
  if (wholeW <= room) return 0;
  if (fallbackW > 0 && fallbackW <= room) return 1;
  return 2;
}

}  // namespace cf::home::wxpages

#endif  // CROSSFADE_AUDIO || CF_HOST_TEST
