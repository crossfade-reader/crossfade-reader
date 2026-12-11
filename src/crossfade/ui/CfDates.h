#pragma once

#include <cstddef>
#include <cstdint>

// 6d: the names of days and months in the UI language (strftime gives English whatever the language). The short
// names and the month names are the Calendar's strings; the full day names have their own seven strings (Monday first).
// wday: 0 = Sunday .. 6 = Saturday (struct tm, the weather's weekday); mon: 0 = January .. 11 (struct tm).
namespace cf::dates {

const char* dayShort(int wday);
const char* dayFull(int wday);
const char* monthShort(int mon);
const char* monthFull(int mon);
// 6p: a date as the UI language writes it. English keeps the month's name ("1 December"; "Dec 1, 2026" with the year);
// every other language writes it in numbers, in its own order and marks ("1.12.", "01/12", "12. 01.", "2026-12-01").
// The patterns are STR_CF_DATE_FORMAT (no year) and STR_CF_DATE_YEAR_FORMAT (with the year); see fill() in the .cpp.
// mday: 1..31, mon: 0..11, year: e.g. 2026. shortNames: the short month name where room is tight ("1 Dec"; numbers
// stay as they are).
void dayMonth(int mday, int mon, char* out, size_t cap, bool shortNames = false);
void dayMonthYear(int mday, int mon, int year, char* out, size_t cap);
// The UTC day of `utc` (seconds since 1970), short form: without the year (dayMonth(), short names) or with it.
// "" for 0 or less.
void utcDate(int64_t utc, char* out, size_t cap, bool withYear);

}  // namespace cf::dates
