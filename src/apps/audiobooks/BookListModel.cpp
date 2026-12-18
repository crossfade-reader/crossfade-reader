#include "BookListModel.h"

#include <LibraryText.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "audio/ListenRules.h"

namespace apps::audiobooks::model {

namespace {

constexpr const char* kDot = " \xC2\xB7 ";  // " · "

struct Keys {
  std::string title;
  std::string author;  // empty: no author (last A to Z)
};

}  // namespace

void sortBooks(const Facts* books, const int n, const Sort sort, const bool reversed, uint16_t* order) {
  if (n <= 0 || !books || !order) return;
  std::vector<Keys> keys(static_cast<size_t>(n));
  for (int i = 0; i < n; i++) {
    keys[i].title = library::fold(books[i].title ? books[i].title : "");
    const char* a = books[i].author ? books[i].author : "";
    keys[i].author = a[0] ? library::surnameKey(a) : std::string();
    order[i] = static_cast<uint16_t>(i);
  }
  const auto byTitleThenPath = [&](const int a, const int b) {
    const int c = keys[a].title.compare(keys[b].title);
    if (c != 0) return c < 0;
    return strcmp(books[a].path ? books[a].path : "", books[b].path ? books[b].path : "") < 0;
  };
  const auto authorLess = [&](const int a, const int b, bool& decided) {
    decided = true;
    const bool ea = keys[a].author.empty();
    const bool eb = keys[b].author.empty();
    if (ea != eb) return eb;  // the one with an author first
    const int c = keys[a].author.compare(keys[b].author);
    if (c != 0) return c < 0;
    decided = false;
    return false;
  };
  std::sort(order, order + n, [&](const uint16_t a, const uint16_t b) {
    switch (sort) {
      case Sort::Recent: {
        const Facts& x = books[a];
        const Facts& y = books[b];
        const bool px = x.lastPlayed > 0;
        const bool py = y.lastPlayed > 0;
        if (px != py) return px;  // listened to before never
        if (px && x.lastPlayed != y.lastPlayed) return x.lastPlayed > y.lastPlayed;
        if (!px && x.arrival != y.arrival) return x.arrival > y.arrival;
        return byTitleThenPath(a, b);
      }
      case Sort::Title: {
        const int c = keys[a].title.compare(keys[b].title);
        if (c != 0) return c < 0;
        bool decided = false;
        const bool less = authorLess(a, b, decided);
        if (decided) return less;
        return strcmp(books[a].path ? books[a].path : "", books[b].path ? books[b].path : "") < 0;
      }
      case Sort::Author: {
        bool decided = false;
        const bool less = authorLess(a, b, decided);
        if (decided) return less;
        return byTitleThenPath(a, b);
      }
    }
    return a < b;
  });
  if (reversed) std::reverse(order, order + n);
}

PrefsBlob packPrefs(const Prefs& p) {
  PrefsBlob b{};
  b.mark[0] = 'A';
  b.mark[1] = 'B';
  b.bits = static_cast<uint8_t>((static_cast<uint8_t>(p.sort) & 0x03u) | ((p.reversed & 0x07u) << 2) |
                                (p.grid ? 0x20u : 0u));
  b.check = static_cast<uint8_t>(b.bits ^ 0x5Au);
  return b;
}

Prefs unpackPrefs(const PrefsBlob& b) {
  Prefs p;
  if (b.mark[0] != 'A' || b.mark[1] != 'B' || b.check != static_cast<uint8_t>(b.bits ^ 0x5Au) || (b.bits & 0xC0u)) {
    return p;
  }
  const uint8_t s = b.bits & 0x03u;
  if (s >= kSortCount) return p;
  p.sort = static_cast<Sort>(s);
  p.reversed = static_cast<uint8_t>((b.bits >> 2) & 0x07u);
  p.grid = (b.bits & 0x20u) != 0;
  return p;
}

void detail(const State state, const uint32_t positionMs, const uint32_t totalMs, const uint16_t speedX100,
            const Words& w, char* out, const size_t cap) {
  if (!out || cap == 0) return;
  out[0] = '\0';
  audio::rules::DurationWords dw;
  dw.minutes = w.minutes;
  dw.hoursMinutes = w.hoursMinutes;
  dw.left = w.left;
  switch (state) {
    case State::Finished:
      snprintf(out, cap, "%s", w.finished);
      return;
    case State::InProgress:
      audio::rules::timeLeftLabel(audio::rules::listeningLeftMs(positionMs, totalMs, speedX100), out, cap, dw);
      return;
    case State::NotStarted:
      audio::rules::lengthLabel(totalMs / 1000, out, cap, dw);
      return;
  }
}

int percentShown(const State state, const uint32_t positionMs, const uint32_t totalMs) {
  if (state != State::InProgress) return -1;
  int pct = 0;
  audio::rules::bookBadge(true, false, positionMs, totalMs, pct);
  return pct;
}

void metaLines(const char* author, const char* detailText, const int titleLines, const int width, Measure measure,
               void* ctx, MetaLines& out) {
  out = MetaLines{};
  const char* a = author ? author : "";
  const char* d = detailText ? detailText : "";
  if (!a[0]) {
    snprintf(out.first, sizeof(out.first), "%s", d);
    return;
  }
  if (!d[0]) {
    snprintf(out.first, sizeof(out.first), "%s", a);
    return;
  }
  snprintf(out.first, sizeof(out.first), "%s%s%s", a, kDot, d);
  if (!measure || measure(ctx, out.first) <= width) return;
  snprintf(out.first, sizeof(out.first), "%s", a);
  if (titleLines <= 1) {
    out.fit = MetaFit::Wrapped;
    snprintf(out.second, sizeof(out.second), "\xC2\xB7 %s", d);  // "· 4 h 51 min left"
    return;
  }
  out.fit = MetaFit::AuthorOnly;
}

Grid gridLayout(const int screenW, const int screenH, const int top, const int belowCover) {
  Grid g;
  const int contentW = screenW - 2 * 28;
  g.cell = (contentW - (g.cols - 1) * g.gap) / g.cols;
  const int band = screenH - kFoot - top;
  const auto rowsAt = [&](const int pitch) { return pitch > 0 && band >= pitch ? band / pitch : 1; };
  g.pitch = g.cell + belowCover + 22;
  g.rows = rowsAt(g.pitch);
  if (rowsAt(g.cell + belowCover + 12) > g.rows) {
    g.pitch = g.cell + belowCover + 12;
    g.rows = rowsAt(g.pitch);
  }
  return g;
}

}  // namespace apps::audiobooks::model
