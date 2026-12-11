#include "SleepHubPlan.h"

#include <cstdio>

#include "crossfade/ui/CfScale.h"

namespace crossfade::sleephub::plan {

int choose(const bool have[kTileCount], const int max, Tile out[]) {
  int n = 0;
  for (const Tile t : kOrder) {
    if (n >= max) break;
    if (have[static_cast<int>(t)]) out[n++] = t;
  }
  return n;
}

void shapes(const int n, Shape out[]) {
  for (int i = 0; i < n; ++i) out[i] = n == 4 || (n == 3 && i < 2) ? Shape::Small : Shape::Wide;
}

int rowCount(const int n) { return n == 4 ? 2 : n == 3 ? 2 : n > 0 ? n : 0; }

int stack(const Block* blocks, const int n, const int gap, const int room, int* heights) {
  for (int shown = n; shown > 0; --shown) {
    int total = gap * (shown - 1);
    for (int i = 0; i < shown; ++i) {
      heights[i] = blocks[i].natural;
      total += blocks[i].natural;
    }
    int over = total - room;
    // The last block gives up its spare height first, then the one before it.
    for (int i = shown - 1; i >= 0 && over > 0; --i) {
      const int spare = blocks[i].natural - blocks[i].least;
      const int give = spare < over ? spare : over;
      if (give <= 0) continue;
      heights[i] -= give;
      over -= give;
    }
    if (over <= 0) return shown;
  }
  return 0;
}

int wideColumn(const bool have[kTileCount], const Block blocks[kTileCount], const int gap, const int room, Tile out[],
               int heights[]) {
  bool keep[kTileCount];
  for (int i = 0; i < kTileCount; ++i) keep[i] = have[i];
  for (;;) {
    Tile chosen[kTileCount];
    const int n = choose(keep, kMaxWideTiles, chosen);
    if (n == 0) return 0;
    int total = gap * (n - 1);
    for (int i = 0; i < n; ++i) total += blocks[static_cast<int>(chosen[i])].natural;
    if (total <= room) {
      for (int i = 0; i < n; ++i) {
        out[i] = chosen[i];
        heights[i] = blocks[static_cast<int>(chosen[i])].natural;
      }
      return n;
    }
    if (n == 1) {
      // Taller than the room on its own: its spare lines go, as the last resort.
      const int shown = stack(&blocks[static_cast<int>(chosen[0])], 1, gap, room, heights);
      if (shown == 1) out[0] = chosen[0];
      return shown;
    }
    // Leave one out: Horoscope first, then Podcasts, then the last still shown.
    Tile drop = chosen[n - 1];
    if (keep[static_cast<int>(Tile::Horoscope)]) {
      drop = Tile::Horoscope;
    } else if (keep[static_cast<int>(Tile::Podcasts)]) {
      drop = Tile::Podcasts;
    }
    keep[static_cast<int>(drop)] = false;
  }
}

int departuresLeft(const uint32_t* times, const int count, const uint32_t now, const int max, uint8_t* out) {
  if (now == 0 || !times) return 0;
  int n = 0;
  for (int i = 0; i < count && n < max; ++i) {
    if (times[i] != 0 && times[i] >= now) out[n++] = static_cast<uint8_t>(i);
  }
  return n;
}

int firstWetAfter(const uint32_t* hourStart, const bool* wet, const int n, const uint32_t now, const bool wetNow) {
  if (wetNow) return -1;
  for (int i = 0; i < n; ++i) {
    if (hourStart[i] == 0 || hourStart[i] + 3600 <= now) continue;  // over already
    if (wet[i]) return i;
  }
  return -1;
}

void clockText(const int hour, const int minute, const bool twelveHour, char* out, const size_t cap) {
  const int h = ((hour % 24) + 24) % 24;
  const int m = ((minute % 60) + 60) % 60;
  snprintf(out, cap, "%d:%02d", twelveHour ? (h % 12 == 0 ? 12 : h % 12) : h, m);
}

int widestClock(const int digitW[10], const int colonW, const bool twelveHour) {
  int widest = 0;
  const int firstHour = twelveHour ? 1 : 0;
  const int lastHour = twelveHour ? 12 : 23;
  for (int h = firstHour; h <= lastHour; ++h) {
    const int hourW = h >= 10 ? digitW[h / 10] + digitW[h % 10] : digitW[h];
    int minuteW = 0;
    for (int tens = 0; tens <= 5; ++tens) {
      for (int ones = 0; ones <= 9; ++ones) {
        const int w = digitW[tens] + digitW[ones];
        if (w > minuteW) minuteW = w;
      }
    }
    const int w = hourW + colonW + minuteW;
    if (w > widest) widest = w;
  }
  return widest;
}

int firstFit(const int* widths, const int count, const int room) {
  for (int i = 0; i < count; ++i) {
    if (widths[i] <= room) return i;
  }
  return -1;
}

Frame frameFor(const int w, const int h) {
  const cf::ui::Scale s = cf::ui::scaleFor(w, h);
  Frame f;
  f.w = w;
  f.h = h;
  f.milli = s.milli;
  f.fontStep = s.fontStep;
  f.side = f.px(28);
  f.gap = f.px(12);
  f.batteryBase = f.px(50);
  f.dayBase = f.px(112);
  f.clockBase = f.px(144);
  f.headGap = f.px(12);
  f.contentTop = f.px(168);
  f.footBottom = h - f.px(16);
  f.footGap = f.px(16);
  return f;
}

}  // namespace crossfade::sleephub::plan
