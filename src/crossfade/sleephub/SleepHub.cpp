// The tiles sleep screen (SleepHub.h), drawn from SleepHubData.h's plain data. The measures are the approved
// mock-up's at 480 x 800 (crossfade-sleep-hub-mockup-5), scaled for a taller screen (SleepHubPlan.h frameFor) with
// the text one Inter size up there; widths follow the screen. Every box is laid out left to right and mirrored as a
// whole for a right-to-left language (the battery and the logo stay as they are, as the top bar and a logo do
// elsewhere; a bar still fills from its left end).
//
// Text is never shortened with "…" where a smaller face, a second line or leaving a secondary line out makes it fit;
// only a name that fits none of those is shortened, as the last resort.
//
// Everything is black and white: the logo's grey steps are the About card's 2 pixel dither, drawn pixel by pixel,
// never the panel's grey pass (the caller refreshes the screen as it chooses).

#include "SleepHub.h"

#if CROSSFADE_AUDIO

#include <GfxRenderer.h>
#include <I18n.h>
#include <esp_heap_caps.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <new>

#include "SleepHubData.h"
#include "SleepHubPlan.h"
#include "audio/AudioPlayer.h"
#include "crossfade/home/CfCovers.h"
#include "crossfade/ui/CfDates.h"
#include "crossfade/ui/CfFontIds.h"
#include "crossfade/ui/CfGfx.h"
#include "images/CrossFadeSmallWordmark.h"

namespace crossfade::sleephub {

namespace {

using cf::Face;
using cf::kInk;
using Cut = cf::face::Cut;
using plan::Tile;

// --- What the last draw showed -------------------------------------------------------------------------------------

struct Memo {
  bool drawn = false;
  uint32_t hash = 0;
  Layout layout = Layout::Tiles;
  bool playing = false;
  bool clock = true;
  int w = 0;
  int h = 0;
};
Memo g_memo;

// FNV-1a over the data (a zeroed block, so the bytes after each string's end are zeros), without the clock's
// digits, with what else decides the picture.
uint32_t hashOf(Data& d, const Layout layout, const bool playing, const bool clock, const int w, const int h) {
  const uint8_t hour = d.header.hour;
  const uint8_t minute = d.header.minute;
  d.header.hour = 0;
  d.header.minute = 0;
  uint32_t x = 2166136261u;
  const auto mix = [&x](const void* p, const size_t n) {
    const auto* b = static_cast<const uint8_t*>(p);
    for (size_t i = 0; i < n; ++i) {
      x ^= b[i];
      x *= 16777619u;
    }
  };
  mix(&d, sizeof(d));
  const int extra[6] = {
      static_cast<int>(layout), playing ? 1 : 0, clock ? 1 : 0, w, h, static_cast<int>(I18N.getLanguage())};
  mix(extra, sizeof(extra));
  d.header.hour = hour;
  d.header.minute = minute;
  return x;
}

// The data for one draw, in PSRAM (about 3 KB), zeroed.
Data* newData() {
  void* p = heap_caps_calloc(1, sizeof(Data), MALLOC_CAP_SPIRAM);
  return p ? new (p) Data() : nullptr;
}
void freeData(Data* d) {
  if (!d) return;
  d->~Data();
  free(d);
}

// --- Drawing helpers ---------------------------------------------------------------------------------------------

struct Ctx {
  const GfxRenderer& r;
  plan::Frame f;
  bool rtl = false;
  // An Inter face at the design's point size, one size up on a larger screen.
  Face face(const int pt, const Cut cut, const int8_t tracking = 0) const {
    return cf::face::fixed(pt + f.fontStep, cut, tracking);
  }
  int px(const int v) const { return f.px(v); }
  // The screen x of a box the left-to-right layout puts at x, w wide.
  int mx(const int x, const int w) const { return rtl ? f.w - x - w : x; }
};

int tw(const Ctx& c, const Face& f, const char* s) { return s && *s ? cf::textWidth(c.r, f, s) : 0; }
bool fits(const Ctx& c, const Face& f, const char* s, const int w) { return tw(c, f, s) <= w; }

// Text at the start of the box x..x+w (left to right: its left end at x; right to left: its right end at the
// mirrored box's right edge). Not shortened: the caller has made sure it fits.
void startText(const Ctx& c, const Face& f, const int x, const int w, const int base, const char* s) {
  if (!s || !*s) return;
  const int bx = c.mx(x, w);
  if (c.rtl) {
    cf::textRight(c.r, f, bx + w, base, s);
  } else {
    cf::text(c.r, f, bx, base, s);
  }
}
// At the end of the box.
void endText(const Ctx& c, const Face& f, const int x, const int w, const int base, const char* s) {
  if (!s || !*s) return;
  const int bx = c.mx(x, w);
  if (c.rtl) {
    cf::text(c.r, f, bx, base, s);
  } else {
    cf::textRight(c.r, f, bx + w, base, s);
  }
}
// The last resort: shortened with "…" to the box.
void startTextCut(const Ctx& c, const Face& f, const int x, const int w, const int base, const char* s) {
  if (!s || !*s) return;
  const int bx = c.mx(x, w);
  if (c.rtl) {
    cf::textRight(c.r, f, bx + w, base, s, kInk, w);
  } else {
    cf::text(c.r, f, bx, base, s, kInk, w);
  }
}

// The first face of the ladder that s fits w in; -1: none.
int pick(const Ctx& c, const Face* ladder, const int n, const char* s, const int w) {
  for (int i = 0; i < n; ++i) {
    if (fits(c, ladder[i], s, w)) return i;
  }
  return -1;
}

// s on at most n lines of w in face f, whole words, nothing left over.
bool fitsLines(const Ctx& c, const Face& f, const char* s, const int w, const int n) {
  return s && *s && cf::wrapLines(c.r, f, s, w, n + 1) <= n;
}
int lineCount(const Ctx& c, const Face& f, const char* s, const int w, const int n) {
  return s && *s ? cf::wrapLines(c.r, f, s, w, n) : 0;
}
// Drawn on up to n lines from the first baseline, each at the box's start edge.
void para(const Ctx& c, const Face& f, const int x, const int w, const int base, const int step, const char* s,
          const int n) {
  if (!s || !*s) return;
  cf::wrapText(c.r, f, c.mx(x, w), base, w, step, s, n, kInk, true);
}

// A secondary line: in the first face it fits, else not at all. True when drawn.
bool optional(const Ctx& c, const Face* ladder, const int n, const int x, const int w, const int base, const char* s) {
  if (!s || !*s) return false;
  const int i = pick(c, ladder, n, s, w);
  if (i < 0) return false;
  startText(c, ladder[i], x, w, base, s);
  return true;
}

// A tile's small upper-case label ("WEATHER", "TRANSIT · HARBOR ST"): the smallest face there is, so a stop name too
// long for the whole width is the one thing shortened.
void label(const Ctx& c, const int x, const int w, const int base, const char* s) {
  char up[128];
  cf::upper(s, up, sizeof(up));
  const Face lf = c.face(8, Cut::Semi, 1);
  if (fits(c, lf, up, w)) {
    startText(c, lf, x, w, base, up);
  } else {
    startTextCut(c, lf, x, w, base, up);
  }
}

void box(const Ctx& c, const int x, const int y, const int w, const int h) {
  c.r.fillRect(c.mx(x, w), y, w, h, false);
  cf::frame(c.r, c.mx(x, w), y, w, h, 2);
}

// --- The large digits (the clock and the Wide weather's temperature) ----------------------------------------------
// The 84 px face (the Index masthead's day number) has the ten digits only: the colon, the degree sign and the minus
// are drawn here to the face's own shapes (InterDisplay ExtraBold at 84 px: 15 px round dots, a ring 29 px across).

Face digitsFace() { return Face{CF_INTER_84_DIGITS_FONT_ID, EpdFontFamily::REGULAR, -2, 84}; }
constexpr int kColonW = 19;
constexpr int kDegreeW = 37;
constexpr int kMinusW = 56;

int clockWidth(const Ctx& c, const char* hh, const char* mm) {
  return tw(c, digitsFace(), hh) + kColonW + tw(c, digitsFace(), mm);
}

void drawClock(const Ctx& c, const int x, const int base, const char* hh, const char* mm) {
  const Face f = digitsFace();
  const int hw = cf::text(c.r, f, x, base, hh);
  const int cx = x + hw + kColonW / 2;
  cf::disc(c.r, cx, base - 34, 7, true);
  cf::disc(c.r, cx, base - 7, 7, true);
  cf::text(c.r, f, x + hw + kColonW, base, mm);
}

int tempWidth(const Ctx& c, const int value) {
  char digits[8];
  snprintf(digits, sizeof(digits), "%d", value < 0 ? -value : value);
  return (value < 0 ? kMinusW : 0) + tw(c, digitsFace(), digits) + kDegreeW;
}

void drawTemp(const Ctx& c, int x, const int base, const int value) {
  char digits[8];
  snprintf(digits, sizeof(digits), "%d", value < 0 ? -value : value);
  if (value < 0) {
    c.r.fillRect(x + 7, base - 30, 41, 11, true);
    x += kMinusW;
  }
  x += cf::text(c.r, digitsFace(), x, base, digits);
  // The ring: 29 px across, its top level with the digits' tops.
  const int cx = x + 4 + 14;
  const int cy = base - 61 + 14;
  for (int dy = -15; dy <= 15; ++dy) {
    for (int dx = -15; dx <= 15; ++dx) {
      const int d2 = dx * dx + dy * dy;
      if (d2 <= 14 * 14 + 14 && d2 > 7 * 7 + 7) c.r.drawPixel(cx + dx, cy + dy, true);
    }
  }
}

// --- The battery (not mirrored, as the top bar) ------------------------------------------------------------------

void drawBattery(const Ctx& c, const Header& h) {
  if (h.battery < 0) return;
  const int right = c.f.w - c.f.side;
  const int base = c.f.batteryBase;
  const int bw = c.px(25);
  const int bh = c.px(13);
  const int bx = right - c.px(3) - bw;
  const int by = base - bh;
  cf::frame(c.r, bx, by, bw, bh, 2);
  const int inner = bw - 2 * c.px(3) - 1;
  c.r.fillRect(bx + c.px(3), by + c.px(3), std::max(1, inner * h.battery / 100), bh - 2 * c.px(3), true);
  if (h.charging) c.r.fillRect(bx + bw / 2 - 1, by + c.px(3), 2, bh - 2 * c.px(3), h.battery < 50);
  c.r.fillRect(right - c.px(3), by + c.px(4), c.px(3), bh - 2 * c.px(4), true);  // the nub
  if (h.showPercent) {
    char pct[8];
    snprintf(pct, sizeof(pct), "%d%%", h.battery);
    cf::textRight(c.r, c.face(8, Cut::Semi), bx - c.px(6), base, pct);
  }
}

// --- The header: the day and the date at the start, the clock at the end -------------------------------------------

void drawHeader(const Ctx& c, const Header& h, const bool clock) {
  if (!h.haveDate) return;
  const Face df = digitsFace();
  int digitW[10];
  for (int d = 0; d < 10; ++d) {
    const char s[2] = {static_cast<char>('0' + d), 0};
    digitW[d] = tw(c, df, s);
  }
  // Room for the widest the clock can be in this format, so the day's name keeps its size all day (and keeps it
  // when the clock is left out: nothing moves).
  const int clockW = plan::widestClock(digitW, kColonW, h.twelveHour);
  const int room = c.f.innerW() - clockW - c.f.headGap;
  // The day's name: the mock-up's heavy display face, else smaller, else the short name.
  const Face days[8] = {{CF_INTER_38_FONT_ID, EpdFontFamily::REGULAR, 0, 38},
                        {CF_INTER_33_FONT_ID, EpdFontFamily::REGULAR, 0, 34},
                        c.face(16, Cut::Bold),
                        c.face(15, Cut::Bold),
                        c.face(14, Cut::Bold),
                        c.face(13, Cut::Bold),
                        c.face(12, Cut::Semi),
                        c.face(11, Cut::Semi)};
  const char* name = cf::dates::dayFull(h.weekday);
  int i = pick(c, days, 8, name, room);
  if (i < 0) {
    name = cf::dates::dayShort(h.weekday);
    i = pick(c, days, 8, name, room);
  }
  if (i >= 0) {
    startText(c, days[i], c.f.side, room, c.f.dayBase, name);
  } else {
    startTextCut(c, days[7], c.f.side, room, c.f.dayBase, name);
  }
  char date[48];
  cf::dates::dayMonth(h.day, h.month, date, sizeof(date));
  const Face dates[4] = {c.face(11, Cut::Semi), c.face(10, Cut::Semi), c.face(9, Cut::Semi), c.face(8, Cut::Semi)};
  int j = pick(c, dates, 4, date, room);
  if (j < 0) {
    cf::dates::dayMonth(h.day, h.month, date, sizeof(date), true);  // "1 Dec" (a numeric date is short already)
    j = pick(c, dates, 4, date, room);
  }
  if (j >= 0) {
    startText(c, dates[j], c.f.side, room, c.f.clockBase, date);
  } else {
    startTextCut(c, dates[3], c.f.side, room, c.f.clockBase, date);
  }
  if (!clock) return;
  char text[8];
  plan::clockText(h.hour, h.minute, h.twelveHour, text, sizeof(text));
  char* colon = strchr(text, ':');
  if (!colon) return;
  *colon = '\0';
  const int w = clockWidth(c, text, colon + 1);
  // Flush with the margin (its digits' own side bearing is about 2 px).
  const int x = c.f.side + c.f.innerW() - w + 2;
  drawClock(c, c.mx(x, w), c.f.clockBase, text, colon + 1);
}

// --- The lead tile: the book being read, or what plays --------------------------------------------------------------

struct LeadPlan {
  bool art = false;  // a picture beside the text (a book always has its cover or the cover's placeholder)
  int pictureW = 0;
  int pictureH = 0;
  int textX = 0;
  int textW = 0;
  int titleLines = 1;
  int height = 0;
};

LeadPlan planLead(const Ctx& c, const Lead& l, const int x, const int w) {
  LeadPlan p;
  const int pad = c.px(14);
  const bool book = l.kind == Lead::Kind::Book;
  p.art = book || l.picture[0];
  p.pictureW = book ? c.px(86) : c.px(126);
  p.pictureH = c.px(126);
  p.textX = p.art ? x + pad + p.pictureW + c.px(18) : x + pad;
  p.textW = x + w - pad - p.textX;
  const Face tf = c.face(11, Cut::Semi);
  p.titleLines = fitsLines(c, tf, l.title, p.textW, 1) ? 1 : 2;
  const int extra = (p.titleLines - 1) * (cf::lineBox(tf) - c.px(2));
  // The last baseline, as drawLead() steps down.
  int last;
  if (book) {
    // The label, the title, the author, the bar and "66% · Chapter 9".
    last = c.px(64) + extra;
    if (l.line1[0]) last += c.px(26);
    if (l.percent >= 0) {
      last += c.px(14) + c.px(8) + c.px(26);
    } else if (l.chapter[0]) {
      last += c.px(26);
    }
  } else {
    last = c.px(66) + extra;
    if (l.line1[0]) last += c.px(28);
    if (l.line2[0]) last += c.px(26);
  }
  p.height = std::max(p.art ? p.pictureH + 2 * c.px(12) : 0, last + c.px(12));
  return p;
}

void drawPicture(const Ctx& c, const char* path, const int x, const int y, const int w, const int h) {
  cf::home::Thumb t;
  if (path && *path && cf::home::loadThumb(path, t)) cf::home::shrinkThumb(t, w, h);
  cf::home::drawBookFit(c.r, t, c.mx(x, w), y, w, h, true);
  t.release();
}

void drawLead(const Ctx& c, const Lead& l, const int x, const int y, const int w, const int h) {
  const LeadPlan p = planLead(c, l, x, w);
  box(c, x, y, w, h);
  if (p.art) drawPicture(c, l.picture, x + c.px(14), y + (h - p.pictureH) / 2, p.pictureW, p.pictureH);
  const bool book = l.kind == Lead::Kind::Book;
  label(c, p.textX, p.textW, y + c.px(32), book ? tr(STR_CF_SLEEP_READING) : tr(STR_CF_SLEEP_PLAYING));
  const Face tf = c.face(11, Cut::Semi);
  const int titleBase = y + c.px(book ? 64 : 66);
  const int step = cf::lineBox(tf) - c.px(2);
  if (p.titleLines == 1) {
    startText(c, tf, p.textX, p.textW, titleBase, l.title);
  } else {
    para(c, tf, p.textX, p.textW, titleBase, step, l.title, 2);
  }
  int base = titleBase + (p.titleLines - 1) * step;
  const Face body = c.face(9, Cut::Medium);
  const Face smallFace = c.face(8, Cut::Medium);
  const Face lineFaces[2] = {body, smallFace};
  if (book) {
    if (l.line1[0]) {
      base += c.px(26);
      if (!optional(c, lineFaces, 2, p.textX, p.textW, base, l.line1))
        startTextCut(c, smallFace, p.textX, p.textW, base, l.line1);
    }
    if (l.percent >= 0) {
      const int barTop = base + c.px(14);
      const int barH = c.px(8);
      const int bx = c.mx(p.textX, p.textW);
      cf::frame(c.r, bx, barTop, p.textW, barH, 2);
      c.r.fillRect(bx, barTop, std::max(2, p.textW * l.percent / 100), barH, true);
      base = barTop + barH + c.px(26);
    } else if (l.chapter[0]) {
      base += c.px(26);
    }
    // "66% · Chapter 9"; the chapter is what gives way.
    char pct[8] = {};
    if (l.percent >= 0) snprintf(pct, sizeof(pct), "%d%%", l.percent);
    char line[112];
    if (pct[0] && l.chapter[0]) {
      snprintf(line, sizeof(line), "%s \xC2\xB7 %s", pct, l.chapter);
    } else {
      snprintf(line, sizeof(line), "%s", pct[0] ? pct : l.chapter);
    }
    if (!optional(c, lineFaces, 2, p.textX, p.textW, base, line) && pct[0])
      startText(c, body, p.textX, p.textW, base, pct);
  } else {
    if (l.line1[0]) {
      base += c.px(28);
      if (!optional(c, lineFaces, 2, p.textX, p.textW, base, l.line1))
        startTextCut(c, smallFace, p.textX, p.textW, base, l.line1);
    }
    if (l.line2[0]) {
      base += c.px(26);
      optional(c, &smallFace, 1, p.textX, p.textW, base, l.line2);
    }
  }
}

// --- Small tiles: a label, one large value, up to two lines ----------------------------------------------------------

struct SmallFaces {
  Face big[4];
  Face line1[2];  // the first line: 19 px, else 17
  Face line2;     // the second: 17 px
};

SmallFaces smallFaces(const Ctx& c) {
  return SmallFaces{{c.face(16, Cut::Bold), c.face(15, Cut::Bold), c.face(14, Cut::Bold), c.face(13, Cut::Bold)},
                    {c.face(9, Cut::Medium), c.face(8, Cut::Medium)},
                    c.face(8, Cut::Medium)};
}

// The large value in the first face it fits; false when it fits none (nothing drawn).
bool bigValue(const Ctx& c, const SmallFaces& sf, const int x, const int w, const int base, const char* s) {
  const int i = pick(c, sf.big, 4, s, w);
  if (i < 0) return false;
  startText(c, sf.big[i], x, w, base, s);
  return true;
}

// A paragraph over the two line slots: on one line in the first line's face where it fits, else on two in the second
// line's face. False when it needs more than two lines (nothing drawn).
bool twoLines(const Ctx& c, const SmallFaces& sf, const int x, const int w, const int base1, const int base2,
              const char* s) {
  if (!s || !*s) return false;
  if (fits(c, sf.line1[0], s, w)) {
    startText(c, sf.line1[0], x, w, base1, s);
    return true;
  }
  for (const Face& f : {sf.line1[0], sf.line2}) {
    if (fitsLines(c, f, s, w, 2)) {
      para(c, f, x, w, base1, base2 - base1, s, 2);
      return true;
    }
  }
  return false;
}

void joinDot(char* out, const size_t cap, const char* a, const char* b) {
  if (a && *a && b && *b) {
    snprintf(out, cap, "%s \xC2\xB7 %s", a, b);
  } else {
    snprintf(out, cap, "%s", a && *a ? a : b ? b : "");
  }
}

void drawSmall(const Ctx& c, const Data& d, const Tile kind, const int x, const int y, const int w, const int h) {
  box(c, x, y, w, h);
  const int pad = c.px(14);
  const int tx = x + pad;
  const int tw_ = w - 2 * pad;
  const int labelBase = y + c.px(28);
  const int bigBase = y + c.px(70);
  const int base1 = y + c.px(98);
  const int base2 = y + c.px(124);
  const SmallFaces sf = smallFaces(c);
  char buf[160];
  switch (kind) {
    case Tile::Weather: {
      const WeatherTile& t = d.weather;
      label(c, tx, tw_, labelBase, tr(STR_CF_TILE_WEATHER));
      char hl[48];
      snprintf(hl, sizeof(hl), tr(STR_CF_TILE_HIGH_LOW_FORMAT), t.high, t.low);
      snprintf(buf, sizeof(buf), "%d\xC2\xB0 %s", t.temperature, t.words);
      char later[64];
      if (t.soon[0]) {
        snprintf(later, sizeof(later), "%s", t.soon);
      } else {
        joinDot(later, sizeof(later), t.dayCount > 0 ? t.days[0] : "", t.dayCount > 1 ? t.days[1] : "");
      }
      if (bigValue(c, sf, tx, tw_, bigBase, buf)) {
        optional(c, sf.line1, 2, tx, tw_, base1, hl);
        if (!optional(c, &sf.line2, 1, tx, tw_, base2, later) && !t.soon[0] && t.dayCount > 0) {
          optional(c, &sf.line2, 1, tx, tw_, base2, t.days[0]);
        }
      } else {
        // A long condition ("Thunderstorms"): the temperature alone, the words under it.
        snprintf(buf, sizeof(buf), "%d\xC2\xB0", t.temperature);
        bigValue(c, sf, tx, tw_, bigBase, buf);
        if (!optional(c, sf.line1, 2, tx, tw_, base1, t.words)) startTextCut(c, sf.line2, tx, tw_, base1, t.words);
        optional(c, &sf.line2, 1, tx, tw_, base2, hl);
      }
      break;
    }
    case Tile::Calendar: {
      const CalendarTile& t = d.calendar;
      label(c, tx, tw_, labelBase, tr(STR_CF_CALENDAR));
      char then[48] = {};
      if (t.more > 0) snprintf(then, sizeof(then), tr(STR_CF_SLEEP_THEN_MORE_FORMAT), static_cast<int>(t.more));
      // Today: the time. Another day: "Tomorrow 9:00" where it fits, else the day large and the time with the title.
      char title[112];
      snprintf(title, sizeof(title), "%s", t.title);
      if (!t.day[0]) {
        bigValue(c, sf, tx, tw_, bigBase, t.time);
      } else {
        const bool timed = strcmp(t.time, tr(STR_CAL_ALL_DAY)) != 0;
        snprintf(buf, sizeof(buf), "%s %s", t.day, t.time);
        if (!timed || !bigValue(c, sf, tx, tw_, bigBase, buf)) {
          if (!bigValue(c, sf, tx, tw_, bigBase, t.day)) startTextCut(c, sf.big[3], tx, tw_, bigBase, t.day);
          if (timed) joinDot(title, sizeof(title), t.time, t.title);
        }
      }
      // The title on one line with "then 2 more" under it; a long title takes both lines.
      if (optional(c, sf.line1, 2, tx, tw_, base1, title)) {
        optional(c, &sf.line2, 1, tx, tw_, base2, then);
      } else if (!twoLines(c, sf, tx, tw_, base1, base2, title)) {
        para(c, sf.line2, tx, tw_, base1, base2 - base1, title, 2);
      }
      break;
    }
    case Tile::Transit: {
      const TransitTile& t = d.transit;
      label(c, tx, tw_, labelBase, tr(STR_CF_TILE_STOP1));
      bigValue(c, sf, tx, tw_, bigBase, t.departures[0].time);
      joinDot(buf, sizeof(buf), t.towards, t.departures[0].line);
      if (!optional(c, sf.line1, 2, tx, tw_, base1, buf)) {
        if (!optional(c, sf.line1, 2, tx, tw_, base1, t.towards)) startTextCut(c, sf.line2, tx, tw_, base1, t.towards);
      }
      // "then 9:07, 9:31": the later ones that fit.
      for (int n = t.count - 1; n >= 1; --n) {
        char times[48] = {};
        for (int i = 1; i <= n; ++i) {
          const size_t at = strlen(times);
          snprintf(times + at, sizeof(times) - at, i > 1 ? ", %s" : "%s", t.departures[i].time);
        }
        snprintf(buf, sizeof(buf), tr(STR_CF_SLEEP_THEN_FORMAT), times);
        if (optional(c, &sf.line2, 1, tx, tw_, base2, buf)) break;
      }
      break;
    }
    case Tile::Podcasts: {
      const PodcastsTile& t = d.podcasts;
      label(c, tx, tw_, labelBase, tr(STR_CF_PODCASTS));
      snprintf(buf, sizeof(buf), tr(STR_CF_TILE_NEW_FORMAT), static_cast<int>(t.fresh));
      bigValue(c, sf, tx, tw_, bigBase, buf);
      if (!optional(c, sf.line1, 2, tx, tw_, base1, t.show)) startTextCut(c, sf.line2, tx, tw_, base1, t.show);
      if (!optional(c, &sf.line2, 1, tx, tw_, base2, t.otherCount > 0 ? t.others[0] : "")) {
        optional(c, &sf.line2, 1, tx, tw_, base2, t.title);
      }
      break;
    }
    case Tile::Horoscope: {
      const HoroscopeTile& t = d.horoscope;
      label(c, tx, tw_, labelBase, tr(STR_CF_TILE_SIGN));
      if (!bigValue(c, sf, tx, tw_, bigBase, t.sign)) startTextCut(c, sf.big[3], tx, tw_, bigBase, t.sign);
      // The longest of the day's lines that fits the two lines.
      bool drawn = false;
      for (int i = 0; i < t.lineCount && !drawn; ++i) drawn = twoLines(c, sf, tx, tw_, base1, base2, t.lines[i]);
      if (!drawn && t.lineCount > 0) para(c, sf.line2, tx, tw_, base1, base2 - base1, t.lines[t.lineCount - 1], 2);
      break;
    }
  }
}

// --- Wide tiles: across the width, with more in them --------------------------------------------------------------
// Each works out the height it asks for and the least it can make do with (need), or draws in the height it got.

struct Need {
  int natural = 0;
  int least = 0;
};

// Transit: "TRANSIT · HARBOR ST", then a row per departure: the time large, where the trains head, and the line.
void wideTransit(const Ctx& c, const TransitTile& t, const int x, const int y, const int w, const int h, Need* need) {
  const int rowStep = c.px(58);
  const int firstBase = c.px(80);
  const int tail = c.px(26);
  if (need) {
    need->natural = firstBase + (t.count - 1) * rowStep + tail;
    need->least = firstBase + tail;
    return;
  }
  box(c, x, y, w, h);
  const int pad = c.px(14);
  const int tx = x + pad;
  const int innerW = w - 2 * pad;
  char head[96];
  joinDot(head, sizeof(head), tr(STR_CF_TILE_STOP1), t.stop);
  label(c, tx, innerW, y + c.px(30), head);
  const int rows = std::min<int>(t.count, 1 + std::max(0, (h - firstBase - tail) / rowStep));
  const Face timeFirst = c.face(16, Cut::Bold);
  const Face timeOther = c.face(14, Cut::Bold);
  int timeCol = c.px(116);
  for (int i = 0; i < rows; ++i) {
    timeCol = std::max(timeCol, tw(c, i == 0 ? timeFirst : timeOther, t.departures[i].time) + c.px(16));
  }
  const Face lineFace = c.face(9, Cut::Medium);
  for (int i = 0; i < rows; ++i) {
    const TransitTile::Departure& dep = t.departures[i];
    const int base = y + firstBase + i * rowStep;
    startText(c, i == 0 ? timeFirst : timeOther, tx, timeCol, base, dep.time);
    const int lineW = tw(c, lineFace, dep.line);
    const int destX = tx + timeCol;
    int destW = innerW - timeCol - (lineW ? lineW + c.px(12) : 0);
    const Face dests[4] = {i == 0 ? c.face(12, Cut::Semi) : c.face(10, Cut::Medium), c.face(10, Cut::Medium),
                           c.face(9, Cut::Medium), c.face(8, Cut::Medium)};
    int k = pick(c, dests, 4, t.towards, destW);
    bool showLine = lineW > 0;
    if (k < 0 && showLine) {
      // The line is what gives way to a long name.
      showLine = false;
      destW = innerW - timeCol;
      k = pick(c, dests, 4, t.towards, destW);
    }
    if (k >= 0) {
      startText(c, dests[k], destX, destW, base, t.towards);
    } else {
      startTextCut(c, dests[3], destX, destW, base, t.towards);
    }
    if (showLine) endText(c, lineFace, tx, innerW, base, dep.line);
    if (i + 1 < rows) {
      // A dotted rule between rows.
      const int ry = base + c.px(20);
      for (int xx = tx; xx < tx + innerW; xx += 2) c.r.drawPixel(xx, ry, true);
    }
  }
}

// Weather: the temperature large; beside it the condition and today's high and low; under them what comes.
void wideWeather(const Ctx& c, const WeatherTile& t, const int x, const int y, const int w, const int h, Need* need) {
  const int footBase = c.px(136);
  if (need) {
    const bool foot = t.soon[0] || t.dayCount > 0;
    need->natural = foot ? footBase + c.px(16) : c.px(122);
    need->least = c.px(122);
    return;
  }
  box(c, x, y, w, h);
  const int pad = c.px(14);
  const int tx = x + pad;
  const int innerW = w - 2 * pad;
  label(c, tx, innerW, y + c.px(30), tr(STR_CF_TILE_WEATHER));
  const int tempW = tempWidth(c, t.temperature);
  drawTemp(c, c.mx(tx, tempW), y + c.px(106), t.temperature);
  const int sx = tx + tempW + c.px(20);
  const int sw = tx + innerW - sx;
  const Face words[4] = {c.face(13, Cut::Bold), c.face(12, Cut::Semi), c.face(11, Cut::Semi), c.face(10, Cut::Semi)};
  int k = pick(c, words, 4, t.words, sw);
  if (k >= 0) {
    startText(c, words[k], sx, sw, y + c.px(72), t.words);
  } else if (fitsLines(c, words[3], t.words, sw, 2)) {
    para(c, words[3], sx, sw, y + c.px(60), cf::lineBox(words[3]) - 2, t.words, 2);
  } else {
    startTextCut(c, words[3], sx, sw, y + c.px(72), t.words);
  }
  char hl[48];
  snprintf(hl, sizeof(hl), tr(STR_CF_TILE_HIGH_LOW_FORMAT), t.high, t.low);
  const Face lines[2] = {c.face(9, Cut::Medium), c.face(8, Cut::Medium)};
  optional(c, lines, 2, sx, sw, y + c.px(100), hl);
  if (h < footBase + c.px(16)) return;
  // "Rain from 4 pm · Wed 52° · Thu 45°": the parts that fit, the last days giving way first.
  const char* parts[4];
  int n = 0;
  if (t.soon[0]) parts[n++] = t.soon;
  for (int i = 0; i < t.dayCount && n < 4; ++i) parts[n++] = t.days[i];
  for (; n > 0; --n) {
    char line[160] = {};
    for (int i = 0; i < n; ++i) {
      const size_t at = strlen(line);
      snprintf(line + at, sizeof(line) - at, i ? " \xC2\xB7 %s" : "%s", parts[i]);
    }
    if (optional(c, lines, 2, tx, innerW, y + footBase, line)) break;
  }
}

// Calendar: the next event's time large and its title beside it; under them what follows that day.
struct CalPlan {
  char when[48] = {};
  Face timeFace{};
  Face titleFace{};
  int titleX = 0;
  int titleW = 0;
  int titleLines = 1;
  bool titleBelow = false;  // the title on its own line(s) under the time
};

CalPlan planCalendar(const Ctx& c, const CalendarTile& t, const int tx, const int innerW) {
  CalPlan p;
  const bool timed = strcmp(t.time, tr(STR_CAL_ALL_DAY)) != 0;
  if (t.day[0] && timed) {
    snprintf(p.when, sizeof(p.when), "%s %s", t.day, t.time);
  } else {
    snprintf(p.when, sizeof(p.when), "%s", t.day[0] ? t.day : t.time);
  }
  p.timeFace = c.face(15, Cut::Bold);
  const int whenW = tw(c, p.timeFace, p.when);
  p.titleX = tx + whenW + c.px(16);
  p.titleW = tx + innerW - p.titleX;
  const Face titles[3] = {c.face(12, Cut::Semi), c.face(11, Cut::Semi), c.face(10, Cut::Semi)};
  const int k = p.titleW > c.px(60) ? pick(c, titles, 3, t.title, p.titleW) : -1;
  if (k >= 0) {
    p.titleFace = titles[k];
    return p;
  }
  // Too long beside the time: under it, on up to two lines.
  p.titleBelow = true;
  p.titleFace = titles[1];
  p.titleX = tx;
  p.titleW = innerW;
  p.titleLines = fitsLines(c, p.titleFace, t.title, innerW, 1) ? 1 : 2;
  return p;
}

// "then 1:00 Lunch, 4:30 Call", else the first alone, else "then 2 more".
void calendarThen(const Ctx& c, const CalendarTile& t, const Face* faces, const int x, const int w, const int base) {
  char items[160] = {};
  char line[192];
  for (int n = t.nextCount; n >= 1; --n) {
    items[0] = '\0';
    for (int i = 0; i < n; ++i) {
      const size_t at = strlen(items);
      snprintf(items + at, sizeof(items) - at, i ? ", %s %s" : "%s %s", t.next[i].when, t.next[i].title);
    }
    if (n < t.more) {
      const size_t at = strlen(items);
      char more[32];
      snprintf(more, sizeof(more), tr(STR_CF_TILE_MORE_FORMAT), t.more - n);
      snprintf(items + at, sizeof(items) - at, " \xC2\xB7 %s", more);
    }
    snprintf(line, sizeof(line), tr(STR_CF_SLEEP_THEN_FORMAT), items);
    if (optional(c, faces, 2, x, w, base, line)) return;
  }
  snprintf(line, sizeof(line), tr(STR_CF_SLEEP_THEN_MORE_FORMAT), static_cast<int>(t.more));
  optional(c, faces, 2, x, w, base, line);
}

void wideCalendar(const Ctx& c, const CalendarTile& t, const int x, const int y, const int w, const int h, Need* need) {
  const int pad = c.px(14);
  const int tx = x + pad;
  const int innerW = w - 2 * pad;
  const CalPlan p = planCalendar(c, t, tx, innerW);
  const int mainBase = c.px(72);
  const int step = cf::lineBox(p.titleFace) - c.px(2);
  const int titleEnd = p.titleBelow ? mainBase + c.px(30) + (p.titleLines - 1) * step : mainBase;
  if (need) {
    need->least = titleEnd + c.px(14);
    need->natural = t.more > 0 ? titleEnd + c.px(26) + c.px(14) : need->least;
    return;
  }
  box(c, x, y, w, h);
  label(c, tx, innerW, y + c.px(30), tr(STR_CF_CALENDAR));
  startText(c, p.timeFace, tx, innerW, y + mainBase, p.when);
  if (!p.titleBelow) {
    startText(c, p.titleFace, p.titleX, p.titleW, y + mainBase, t.title);
  } else if (p.titleLines == 1) {
    startText(c, p.titleFace, tx, innerW, y + mainBase + c.px(30), t.title);
  } else {
    para(c, p.titleFace, tx, innerW, y + mainBase + c.px(30), step, t.title, 2);
  }
  if (t.more == 0 || h < titleEnd + c.px(40)) return;
  const Face lines[2] = {c.face(9, Cut::Medium), c.face(8, Cut::Medium)};
  calendarThen(c, t, lines, tx, innerW, y + titleEnd + c.px(26));
}

// Podcasts: "PODCASTS · 3 NEW", the newest episode's title, its show and length, the other shows.
void widePodcasts(const Ctx& c, const PodcastsTile& t, const int x, const int y, const int w, const int h, Need* need) {
  const int pad = c.px(14);
  const int tx = x + pad;
  const int innerW = w - 2 * pad;
  const Face tf = c.face(11, Cut::Semi);
  const int titleLines = fitsLines(c, tf, t.title, innerW, 1) ? 1 : 2;
  const int step = cf::lineBox(tf) - c.px(2);
  const int titleBase = c.px(66);
  const int showBase = titleBase + (titleLines - 1) * step + c.px(28);
  const int othersBase = showBase + c.px(26);
  if (need) {
    need->least = showBase + c.px(14);
    need->natural = t.otherCount > 0 ? othersBase + c.px(14) : need->least;
    return;
  }
  box(c, x, y, w, h);
  char count[24];
  snprintf(count, sizeof(count), tr(STR_CF_TILE_NEW_FORMAT), static_cast<int>(t.fresh));
  char head[96];
  joinDot(head, sizeof(head), tr(STR_CF_PODCASTS), count);
  label(c, tx, innerW, y + c.px(30), head);
  para(c, tf, tx, innerW, y + titleBase, step, t.title, titleLines);
  char meta[128];
  joinDot(meta, sizeof(meta), t.show, t.length);
  const Face lines[2] = {c.face(9, Cut::Medium), c.face(8, Cut::Medium)};
  if (!optional(c, lines, 2, tx, innerW, y + showBase, meta) &&
      !optional(c, lines, 2, tx, innerW, y + showBase, t.show)) {
    startTextCut(c, lines[1], tx, innerW, y + showBase, t.show);
  }
  if (t.otherCount == 0 || h < othersBase + c.px(14)) return;
  char others[160];
  joinDot(others, sizeof(others), t.others[0], t.otherCount > 1 ? t.others[1] : "");
  if (!optional(c, &lines[1], 1, tx, innerW, y + othersBase, others)) {
    optional(c, &lines[1], 1, tx, innerW, y + othersBase, t.others[0]);
  }
}

// Horoscope: the sign, and the longest of the day's lines that fits three lines.
void wideHoroscope(const Ctx& c, const HoroscopeTile& t, const int x, const int y, const int w, const int h,
                   Need* need) {
  const int pad = c.px(14);
  const int tx = x + pad;
  const int innerW = w - 2 * pad;
  const Face lf = c.face(9, Cut::Medium);
  const int step = c.px(25);
  const int signBase = c.px(68);
  const int firstLine = c.px(96);
  int pickLine = -1;
  for (int i = 0; i < t.lineCount && pickLine < 0; ++i) {
    if (fitsLines(c, lf, t.lines[i], innerW, 3)) pickLine = i;
  }
  const int lines = pickLine >= 0 ? lineCount(c, lf, t.lines[pickLine], innerW, 3) : t.lineCount > 0 ? 3 : 0;
  if (need) {
    need->least = (lines > 0 ? firstLine : signBase) + c.px(16);
    need->natural = (lines > 0 ? firstLine + (lines - 1) * step : signBase) + c.px(16);
    return;
  }
  box(c, x, y, w, h);
  label(c, tx, innerW, y + c.px(30), tr(STR_CF_TILE_SIGN));
  const Face signs[3] = {c.face(13, Cut::Bold), c.face(12, Cut::Semi), c.face(11, Cut::Semi)};
  const int k = pick(c, signs, 3, t.sign, innerW);
  if (k >= 0) {
    startText(c, signs[k], tx, innerW, y + signBase, t.sign);
  } else {
    startTextCut(c, signs[2], tx, innerW, y + signBase, t.sign);
  }
  if (lines == 0) return;
  const int room = std::max(1, std::min(lines, 1 + (h - firstLine - c.px(16)) / step));
  const char* s = pickLine >= 0 ? t.lines[pickLine] : t.lines[t.lineCount - 1];
  // With less room than the line needs, the shortest line that fits it.
  if (room < lines) {
    for (int i = t.lineCount - 1; i >= 0; --i) {
      if (fitsLines(c, lf, t.lines[i], innerW, room)) {
        s = t.lines[i];
        break;
      }
    }
  }
  para(c, lf, tx, innerW, y + firstLine, step, s, room);
}

void wideTile(const Ctx& c, const Data& d, const Tile kind, const int x, const int y, const int w, const int h,
              Need* need) {
  switch (kind) {
    case Tile::Weather:
      return wideWeather(c, d.weather, x, y, w, h, need);
    case Tile::Calendar:
      return wideCalendar(c, d.calendar, x, y, w, h, need);
    case Tile::Horoscope:
      return wideHoroscope(c, d.horoscope, x, y, w, h, need);
    case Tile::Transit:
      return wideTransit(c, d.transit, x, y, w, h, need);
    case Tile::Podcasts:
      return widePodcasts(c, d.podcasts, x, y, w, h, need);
  }
}

// --- The foot: the CrossFade logo (not mirrored) --------------------------------------------------------------------
// The 23 px mark left of the 19.5 px wordmark (both images/CrossFadeSmallWordmark.h; 6p: three quarters of the 31 px
// card mark and 26 px wordmark it had, drawn again at this size, the room under the tiles a little larger for it),
// both stored as grey steps and drawn in the About card's 2 pixel dither (75, 75, 50, 50 and 25 % of ink; "Cross" and
// the mark's rising stroke solid), counted from the logo's own corner so the pattern is the same wherever it lands.
// Never solid black: the fade is the brand.

constexpr uint8_t kMarkLevel[7] = {cf::kPaper, kInk, 12, 12, 8, 8, 4};
constexpr uint8_t kWordLevel[6] = {cf::kPaper, kInk, 12, 12, 8, 8};

void drawSteps(const GfxRenderer& r, const uint8_t* runs, const size_t bytes, const int w, const int x0, const int y0,
               const uint8_t* levels, const int levelCount, const int ax, const int ay) {
  int pos = 0;
  for (size_t i = 0; i < bytes; ++i) {
    const uint8_t step = runs[i] >> 5;
    int len = (runs[i] & 31) + 1;
    if (len == 32 && i + 1 < bytes) len = 32 + runs[++i];
    if (step != 0 && step < levelCount) {
      for (int k = 0; k < len; ++k) {
        const int x = x0 + (pos + k) % w;
        const int y = y0 + (pos + k) / w;
        if (cf::ditherInk(x - ax, y - ay, levels[step])) r.drawPixel(x, y, true);
      }
    }
    pos += len;
  }
}

constexpr int kLogoH = CfSleepMarkHeight;

void drawLogo(const Ctx& c) {
  const int gap = 7;  // 3/4 of the 10 it was
  const int w = CfSleepMarkWidth + gap + CfSmallWordmarkWidth;
  const int x = (c.f.w - w) / 2;
  const int top = c.f.footBottom - kLogoH;
  drawSteps(c.r, CfSleepMark, sizeof(CfSleepMark), CfSleepMarkWidth, x, top, kMarkLevel, 7, x, top);
  const int wordY = top + (kLogoH - CfSmallWordmarkHeight) / 2;
  drawSteps(c.r, CfSmallWordmark, sizeof(CfSmallWordmark), CfSmallWordmarkWidth, x + CfSleepMarkWidth + gap, wordY,
            kWordLevel, 6, x, top);
}

// --- The column of tiles ------------------------------------------------------------------------------------------

// The Wide layout: the tiles that have data, each across the width at the height its measure (Need) asks, as many as
// fit between the header and the logo at that height (plan::wideColumn(): whole tiles are left out, Horoscope first).
void drawWideColumn(const Ctx& c, const Data& d, const bool have[plan::kTileCount]) {
  const int x = c.f.side;
  const int w = c.f.innerW();
  plan::Block blocks[plan::kTileCount];
  for (int i = 0; i < plan::kTileCount; ++i) {
    if (!have[i]) continue;
    Need need;
    wideTile(c, d, static_cast<Tile>(i), x, 0, w, 0, &need);
    blocks[i] = {need.natural, need.least};
  }
  Tile shown[plan::kTileCount];
  int heights[plan::kTileCount];
  const int n = plan::wideColumn(have, blocks, c.f.gap, c.f.room(kLogoH), shown, heights);
  int y = c.f.contentTop;
  for (int i = 0; i < n; ++i) {
    wideTile(c, d, shown[i], x, y, w, heights[i], nullptr);
    y += heights[i] + c.f.gap;
  }
}

void drawTiles(const Ctx& c, const Data& d, const Layout layout) {
  bool have[plan::kTileCount];
  for (int i = 0; i < plan::kTileCount; ++i) have[i] = d.has(static_cast<Tile>(i));
  if (layout != Layout::Tiles) {
    drawWideColumn(c, d, have);
    return;
  }
  Tile chosen[plan::kMaxTiles];
  const int n = plan::choose(have, plan::kMaxTiles, chosen);
  plan::Shape shapes[plan::kMaxTiles];
  plan::shapes(n, shapes);
  const int x = c.f.side;
  const int w = c.f.innerW();
  const int smallH = c.px(140);
  // The blocks: the lead tile, then the rows (two Small tiles, or one Wide tile each).
  constexpr int kMaxBlocks = 1 + plan::kMaxTiles;
  plan::Block blocks[kMaxBlocks];
  int first[kMaxBlocks];  // the block's first tile; -1: the lead tile
  int nb = 0;
  const bool lead = d.lead.kind != Lead::Kind::None;
  if (lead) {
    const int h = planLead(c, d.lead, x, w).height;
    blocks[nb] = {h, h};
    first[nb++] = -1;
  }
  for (int i = 0; i < n;) {
    if (shapes[i] == plan::Shape::Small) {
      blocks[nb] = {smallH, smallH};
      first[nb++] = i;
      i += 2;
    } else {
      Need need;
      wideTile(c, d, chosen[i], x, 0, w, 0, &need);
      blocks[nb] = {need.natural, need.least};
      first[nb++] = i;
      i += 1;
    }
  }
  int heights[kMaxBlocks];
  const int shown = plan::stack(blocks, nb, c.f.gap, c.f.room(kLogoH), heights);
  int y = c.f.contentTop;
  for (int b = 0; b < shown; ++b) {
    const int h = heights[b];
    const int i = first[b];
    if (i < 0) {
      drawLead(c, d.lead, x, y, w, h);
    } else if (shapes[i] == plan::Shape::Small) {
      const int colW = (w - c.f.gap) / 2;
      drawSmall(c, d, chosen[i], x, y, colW, h);
      if (i + 1 < n) drawSmall(c, d, chosen[i + 1], x + colW + c.f.gap, y, w - colW - c.f.gap, h);
    } else {
      wideTile(c, d, chosen[i], x, y, w, h, nullptr);
    }
    y += h + c.f.gap;
  }
}

ReadOptions optionsFor(const plan::Frame& f, const Layout layout, const bool playing, const bool mayMake) {
  ReadOptions o;
  o.lead = layout == Layout::Tiles;
  o.playing = playing;
  o.coverH = f.px(126);
  o.artSide = f.px(126);
  // A book's thumbnail is made at most here, and never while sound plays (card writes would starve the audio).
  o.mayMake = mayMake && !playing && !audio::Player::get().active();
  return o;
}

}  // namespace

void draw(GfxRenderer& renderer, const Layout layout, const bool playing, const bool clock) {
  const plan::Frame f = plan::frameFor(renderer.getScreenWidth(), renderer.getScreenHeight());
  Data* d = newData();
  renderer.clearScreen();
  Ctx c{renderer, f, cf::rtl()};
  if (d) read(*d, optionsFor(f, layout, playing, true));
  if (d) {
    drawBattery(c, d->header);
    drawHeader(c, d->header, clock);
    drawTiles(c, *d, layout);
  }
  drawLogo(c);
  g_memo.drawn = d != nullptr;
  g_memo.layout = layout;
  g_memo.playing = playing;
  g_memo.clock = clock;
  g_memo.w = f.w;
  g_memo.h = f.h;
  g_memo.hash = d ? hashOf(*d, layout, playing, clock, f.w, f.h) : 0;
  freeData(d);
}

bool contentChangedSinceLastDraw() {
  if (!g_memo.drawn) return true;
  const plan::Frame f = plan::frameFor(g_memo.w, g_memo.h);
  Data* d = newData();
  if (!d) return true;
  read(*d, optionsFor(f, g_memo.layout, g_memo.playing, false));
  const bool changed = hashOf(*d, g_memo.layout, g_memo.playing, g_memo.clock, f.w, f.h) != g_memo.hash;
  freeData(d);
  return changed;
}

}  // namespace crossfade::sleephub

#endif  // CROSSFADE_AUDIO
