#include "CfTiles.h"

// The Tiles Home layout's rules: which kinds there are, the sizes each comes in, how a saved layout is made safe
// and where the tiles land. No drawing, no card, no translations: the host tests build this file
// (test/crossfade_ui).

#if CROSSFADE_AUDIO || defined(CF_HOST_TEST)

#include <cstdio>
#include <initializer_list>

namespace cf::home::tiles {

namespace {

constexpr Kind kAll[] = {Kind::Books,    Kind::Music,    Kind::Audiobooks, Kind::Podcasts,    Kind::More,
                         Kind::Settings, Kind::DateTime, Kind::Calendar,   Kind::Weather,     Kind::Todo,
                         Kind::Focus,    Kind::LeAudio,  Kind::NewEpisodes, Kind::FrontLight, Kind::Moon,
                         Kind::Sign,     Kind::Stop1,    Kind::Stop2};

bool known(const Kind k) {
  for (const Kind each : kAll) {
    if (each == k) return true;
  }
  return false;
}

}  // namespace

void defaults(Layout& l) {
  const Kind six[6] = {Kind::Books, Kind::Music, Kind::Audiobooks, Kind::Podcasts, Kind::More, Kind::Settings};
  l = Layout{};
  l.count = 6;
  for (int i = 0; i < 6; ++i) l.e[i] = Entry{six[i], Size::Small};
}

void repair(Layout& l) {
  Layout out;
  bool more = false;
  bool settings = false;
  for (int i = 0; i < l.count && i < kMaxEntries && out.count < kMaxEntries; ++i) {
    Entry e = l.e[i];
    if (!known(e.kind)) continue;
    if (e.size != Size::Small && e.size != Size::Wide && e.size != Size::Large) e.size = Size::Small;
    if (!(sizesFor(e.kind) & static_cast<uint8_t>(e.size))) e.size = Size::Small;
    more = more || e.kind == Kind::More;
    settings = settings || e.kind == Kind::Settings;
    out.e[out.count++] = e;
  }
  // Room for the two that must be there: the last tiles that are neither give way.
  const int missing = (more ? 0 : 1) + (settings ? 0 : 1);
  while (out.count + missing > kMaxEntries) {
    int drop = out.count - 1;
    while (drop >= 0 && isFixed(out.e[drop].kind)) drop--;
    if (drop < 0) break;
    for (int i = drop; i + 1 < out.count; ++i) out.e[i] = out.e[i + 1];
    out.count--;
  }
  for (const Kind k : {Kind::More, Kind::Settings}) {
    const bool have = k == Kind::More ? more : settings;
    if (have || out.count >= kMaxEntries) continue;
    out.e[out.count++] = Entry{k, Size::Small};
  }
  l = out;
}

int cellsUsed(const Layout& l) {
  int n = 0;
  for (int i = 0; i < l.count; ++i) n += static_cast<int>(l.e[i].size);
  return n;
}

uint8_t sizesFor(const Kind k) {
  constexpr uint8_t S = static_cast<uint8_t>(Size::Small);
  constexpr uint8_t W = static_cast<uint8_t>(Size::Wide);
  constexpr uint8_t L = static_cast<uint8_t>(Size::Large);
  switch (k) {
    case Kind::Weather:
    case Kind::Todo:
    case Kind::Moon:
    case Kind::Sign:
    case Kind::Calendar:
      return S | W | L;
    case Kind::DateTime:
    case Kind::Stop1:
    case Kind::Stop2:
    case Kind::NewEpisodes:
      return S | W;
    default:
      return S;
  }
}

bool needsWifi(const Kind k) {
  return k == Kind::Weather || k == Kind::Stop1 || k == Kind::Stop2 || k == Kind::Calendar || k == Kind::Sign;
}

int allKinds(Kind* out, const int max) {
  int n = 0;
  for (const Kind k : kAll) {
    if (n < max) out[n++] = k;
  }
  return n;
}

int episodePages(const int fresh) { return fresh < 1 ? 1 : fresh > kEpisodePages ? kEpisodePages : fresh; }

void durationText(const uint32_t seconds, const char* minFormat, const char* hoursFormat, char* out, const size_t cap) {
  if (cap == 0) return;
  out[0] = '\0';
  if (seconds == 0) return;
  // To the nearest minute, and never "0 min" for a short one.
  const uint32_t minutes = seconds < 60 ? 1 : (seconds + 30) / 60;
  if (minutes < 60) {
    snprintf(out, cap, minFormat, static_cast<int>(minutes));
  } else {
    snprintf(out, cap, hoursFormat, static_cast<int>(minutes / 60), static_cast<int>(minutes % 60));
  }
}

void joinParts(const char* a, const char* b, const char* c, char* out, const size_t cap) {
  if (cap == 0) return;
  out[0] = '\0';
  size_t at = 0;
  for (const char* part : {a, b, c}) {
    if (!part || !*part || at + 1 >= cap) continue;
    const int n = snprintf(out + at, cap - at, at ? " \xC2\xB7 %s" : "%s", part);
    if (n < 0) break;
    at = at + static_cast<size_t>(n) < cap ? at + static_cast<size_t>(n) : cap - 1;
  }
}

int place(const Layout& l, const int top, Placed* out, const int max, const int gridW, const int tileH,
          const int gap) {
  const int colW = (gridW - gap) / 2;
  int row = 0;
  int col = 0;
  int n = 0;
  for (int i = 0; i < l.count && n < max; ++i) {
    const Size size = l.e[i].size;
    if (size != Size::Small && col == 1) {  // a full-width tile starts a row
      col = 0;
      row++;
    }
    const int rows = size == Size::Large ? 2 : 1;
    if (row + rows > kRows) break;
    Placed& p = out[n++];
    p.index = i;
    p.y = top + row * (tileH + gap);
    p.h = rows * tileH + (rows - 1) * gap;
    p.cellH = tileH;
    if (size == Size::Small) {
      p.x = kGridX + col * (colW + gap);
      p.w = colW;
      if (++col == 2) {
        col = 0;
        row++;
      }
    } else {
      p.x = kGridX;
      p.w = gridW;
      row += rows;
    }
  }
  return n;
}

}  // namespace cf::home::tiles

#endif  // CROSSFADE_AUDIO || CF_HOST_TEST
