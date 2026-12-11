#include "crossfade/ui/CfDates.h"
#include "CfWeatherParts.h"

#if CROSSFADE_AUDIO

#include <GfxRenderer.h>
#include <HalClock.h>
#include <I18n.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>

#include "CfWeatherPages.h"
#include "CrossPointSettings.h"
#include "crossfade/ui/CfGfx.h"
#include "crossfade/ui/CfGlyphs.h"

namespace cf::home::wx {

namespace {
constexpr int kSymbol = 28;

// 6p: the 12-hour clock with the UI language's own am / pm marks (STR_CF_WX_AM, STR_CF_WX_PM: "am", "ص", "SA");
// a language that writes no such marks (an empty mark: German, French, Russian ...) keeps the 24-hour style here.
bool twelveHour() { return SETTINGS.clockFormat == 1 && tr(STR_CF_WX_AM)[0] != '\0'; }
const char* mark(const int h) { return h < 12 ? tr(STR_CF_WX_AM) : tr(STR_CF_WX_PM); }
}  // namespace

void clockText(const int minutes, const bool suffix, char* out, const size_t cap) {
  const int h = minutes / 60 % 24;
  const int m = minutes % 60;
  if (twelveHour()) {
    snprintf(out, cap, suffix ? "%d:%02d %s" : "%d:%02d", h % 12 == 0 ? 12 : h % 12, m, mark(h));
  } else {
    snprintf(out, cap, "%d:%02d", h, m);
  }
}

void hourText(const int hour, char* out, const size_t cap) {
  const int h = ((hour % 24) + 24) % 24;
  if (twelveHour()) {
    snprintf(out, cap, "%d %s", h % 12 == 0 ? 12 : h % 12, mark(h));
  } else {
    snprintf(out, cap, "%d:00", h);
  }
}

void timeOfDay(const uint32_t utc, const int32_t utcOffset, char* out, const size_t cap) {
  if (cap) out[0] = 0;
  if (utc == 0) return;
  const int64_t local = static_cast<int64_t>(utc) + utcOffset;
  clockText(static_cast<int>(((local % 86400) + 86400) % 86400 / 60), true, out, cap);
}

bool deviceOffset(int32_t& seconds) {
  seconds = 0;
  struct tm local {};
  if (!halClock.isAvailable() || !halClock.localTime(local)) return false;
  const time_t now = time(nullptr);
  const long localSecs = local.tm_hour * 3600L + local.tm_min * 60L + local.tm_sec;
  long off = localSecs - static_cast<long>(now % 86400);
  // Into -12 h .. +14 h, to the nearest quarter hour (the two clocks are read a moment apart).
  while (off <= -12 * 3600L) off += 86400;
  while (off > 14 * 3600L) off -= 86400;
  off = (off >= 0 ? off + 450 : off - 450) / 900 * 900;
  seconds = static_cast<int32_t>(off);
  return true;
}

const char* weekdayShort(const int weekday) {
  return cf::dates::dayShort(weekday);
}

void dayMonth(const uint32_t utc, char* out, const size_t cap) { cf::dates::utcDate(utc, out, cap, false); }

bool night(const int minuteOfDay, const cosmos::Sun& sun) {
  if (sun.sunrise < 0 || sun.sunset < 0) return false;
  return minuteOfDay < sun.sunrise || minuteOfDay >= sun.sunset;
}

bool nightThen(const cosmos::Weather& w, const cosmos::Sun& sun) {
  if (w.asOf == 0) return false;
  const int64_t local = static_cast<int64_t>(w.asOf) + w.utcOffset;
  return night(static_cast<int>(((local % 86400) + 86400) % 86400 / 60), sun);
}

int hoursHeight() {
  return lineBox(face::caption()) + 1 + kSymbol + 1 + lineBox(face::caption()) + 1 + lineBox(face::small());
}

int hours(const GfxRenderer& r, const int x, const int y, const int w, const cosmos::Weather& weather,
          const cosmos::Sun& sun) {
  const Face hf = face::caption();  // 17 px 600
  const Face pf = face::small();    // 15 px
  const int n = weather.nextCount;
  if (n <= 0) return hoursHeight();
  const int colW = w / cosmos::Weather::kNext;
  for (int i = 0; i < n; ++i) {
    const cosmos::Weather::Hour& h = weather.next[i];
    const int cx = x + i * colW + colW / 2;
    int yy = y;
    char t[16];
    hourText(h.hour, t, sizeof(t));
    textCenter(r, hf, cx, baseline(hf, yy), t, kInk, colW - 2);
    yy += lineBox(hf) + 1;
    glyph::weather(r, h.condition, night(h.hour * 60, sun), cx - kSymbol / 2, yy, kSymbol);
    yy += kSymbol + 1;
    snprintf(t, sizeof(t), "%d\xC2\xB0", h.temperature);
    textCenter(r, hf, cx, baseline(hf, yy), t, kInk, colW - 2);
    yy += lineBox(hf) + 1;
    if (h.rainChance >= 0) {
      snprintf(t, sizeof(t), "%d%%", h.rainChance);
      textCenter(r, pf, cx, baseline(pf, yy), t, kInk, colW - 2);
    }
  }
  return hoursHeight();
}

void spread(const GfxRenderer& r, const int x, const int base, const int w, const char* const* items, const int n,
            const int strong) {
  if (n <= 0) return;
  const int count = n > 6 ? 6 : n;
  if (count == 1) {
    text(r, strong == 0 ? face::caption() : face::tiny(), x, base, items[0], kInk, w);
    return;
  }
  // 6q: items that together were wider than the line were drawn over each other (the last held to the right edge:
  // "UV 1" under "See more ›"). Now they keep at least two spaces apart: a size smaller where that is what it takes,
  // else items leave, from the one before the strong one backwards (wxpages::spreadKeep).
  for (int step = 0; step <= 1; ++step) {
    const Face f = face::smaller(face::tiny(), step);
    const Face sf = face::smaller(face::caption(), step);
    int widths[6] = {};
    for (int i = 0; i < count; ++i) widths[i] = textWidth(r, i == strong ? sf : f, items[i]);
    const int minGap = 2 * textWidth(r, f, " ");
    bool keep[6] = {};
    const int kept = wxpages::spreadKeep(widths, count, strong, w, minGap, keep);
    if (kept < count && step == 0) continue;
    int total = 0;
    int last = -1;
    for (int i = 0; i < count; ++i) {
      if (!keep[i]) continue;
      total += widths[i];
      last = i;
    }
    const int gap = kept > 1 ? std::max(minGap, (w - total) / (kept - 1)) : 0;
    int at = x;
    for (int i = 0; i < count; ++i) {
      if (!keep[i]) continue;
      // The last one ends at the right edge exactly.
      const int px = i == last && kept > 1 ? x + w - widths[i] : at;
      text(r, i == strong ? sf : f, px, base, items[i]);
      at += widths[i] + gap;
    }
    return;
  }
}

}  // namespace cf::home::wx

#endif  // CROSSFADE_AUDIO
