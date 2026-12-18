#pragma once

// The weather page's pages and the rules behind them, without drawing: which pages there are, the list of hours
// the Hourly page shows, the UV index's bands. The host tests build this file (test/crossfade_ui).
//
// The pages show only what the Cosmos cache holds (CosmosData.h): the next six hours one by one and then every
// third hour up to eighteen hours ahead, tomorrow and the four days after, the air now, today's UV peak, sunrise
// and sunset, and the Moon computed on the device.

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO || defined(CF_HOST_TEST)

#include <cstdint>

#include "crossfade/cosmos/CosmosData.h"

namespace cf::home::wxpages {

enum class Page : uint8_t { Now, Hourly, Week, AirSun, Count };
constexpr int kPages = static_cast<int>(Page::Count);

// The pages to offer: all of them with weather data, only the first without (it says what is missing).
int pageCount(bool haveWeather);
// The page a sideways swipe leads to (delta +1: the next one, -1: the one before). The ends do not wrap.
int turn(int page, int pages, int delta);
// The page a tap on the page dots leads to: the next one, and from the last the first.
int next(int page, int pages);

// One line of the Hourly page.
struct HourRow {
  int8_t hour = -1;  // local hour of day at the weather place
  bool nextDay = false;  // after midnight, seen from the fetch
  int16_t temperature = 0;
  cosmos::Condition condition = cosmos::Condition::Unknown;
  int8_t rainChance = -1;  // percent; -1 when absent
};
constexpr int kHourRows = cosmos::Weather::kNext + cosmos::Weather::kHours;
// The hours ahead, soonest first: the next six one by one, then the three-hour steps beyond them (the steps that
// repeat one of the six are left out). Returns the count (at most kHourRows; `max` caps it).
int hourRows(const cosmos::Weather& w, HourRow* out, int max);

// The UV index's band for an index x10: 0 Low (under 3), 1 Moderate (3-5), 2 High (6-7), 3 Very high (8-10),
// 4 Extreme (11 and over). The index is rounded to a whole number first, as it is shown.
int uvBand(int uvTenths);

// The Large Weather tile's row of days (6q). Each day's column is the same width (the row's width over the days
// shown) and holds the day's high and low: beside each other with `space` between, else closer (`minGap`), else the
// high over the low (when `stackFits`: the tile has the height for the extra line), and only when none of those fits
// the widest pair, fewer days. hiW and loW: the widths of each day's "52°" and "36°" as drawn; margin: what a column
// keeps clear at its two sides together.
struct DaysFit {
  int days = 0;          // the first `days` of the forecast
  int gap = 0;           // between the high and the low beside it
  bool stacked = false;  // the high over the low
};
DaysFit fitDays(const int* hiW, const int* loW, int count, int rowW, int space, int minGap, int margin, bool stackFits);

// A line of items spread across a width (the tile's foot: "Sunrise 7:01  Sunset 4:29  UV 3  See more ›"), at least
// minGap apart. When they do not fit, items leave from the one before `strong` backwards (strong, the way on, stays;
// with no strong item, from the last); keep[i] says which are drawn. Returns how many are kept.
int spreadKeep(const int* widths, int n, int strong, int w, int minGap, bool* keep);

// 7b3 (owner): the 10-day page shows ten rows (Today and the nine days after), or seven where ten whole rows do not fit
// on the screen at the text size, and its title says the number shown. minH[i]: row i's height at the least (its
// words on one line, or on two where they need them); available: the rows the data has (fewer before the next update
// of an older saved forecast). Returns the rows to show: 10, 7, or, where not even seven fit, as many whole rows as
// fit; never more than available and never a cut row.
int dayRowsShown(const int* minH, int available, int space);

// 7b3: the words of a row ("Cloudy · 43% rain", "Thu · Cloudy") in the width it really has. Whole when it fits,
// else the part that stays (`fallback`: the rain chance on the 10-day page, the day on the hourly one; the symbol
// beside it shows the condition) when that fits, else the whole cut short (the caller's ellipsis).
// Returns 0: `whole`, 1: `fallback`, 2: `whole` cut.
int wordsChoice(int wholeW, int fallbackW, int room);

}  // namespace cf::home::wxpages

#endif  // CROSSFADE_AUDIO || CF_HOST_TEST
