#pragma once

// Calendar arithmetic for lib/Calendar. Days are counted from 1970-01-01 (day 0, a Thursday); "wall" times are
// seconds since 1970-01-01 00:00 on some clock's face (a zone's, or the device's), not UTC unless said so.

#include <cstdint>

namespace cal {

constexpr int64_t kDay = 86400;

int32_t daysFromCivil(int year, int month, int day);
void civilFromDays(int32_t days, int& year, int& month, int& day);
int daysInMonth(int year, int month);
// 0 Monday ... 6 Sunday.
int weekdayOf(int32_t days);

inline int64_t floorDiv(const int64_t a, const int64_t b) { return a / b - ((a % b != 0 && (a < 0) != (b < 0)) ? 1 : 0); }
inline int32_t dayOf(const int64_t wall) { return static_cast<int32_t>(floorDiv(wall, kDay)); }
inline int32_t secondOfDay(const int64_t wall) { return static_cast<int32_t>(wall - static_cast<int64_t>(dayOf(wall)) * kDay); }

// The day of the ordinal-th `weekday` of a month (1 = first, -1 = last), or INT32_MIN when the month has none.
int32_t nthWeekdayOfMonth(int year, int month, int ordinal, int weekday);

// A date or date-time as an .ics value writes it: "20261203", "20261203T090000", "20261203T140000Z".
struct DateValue {
  int64_t wall = 0;     // the value read as a wall time (a date: its midnight)
  bool isDate = false;  // no time part
  bool isUtc = false;   // ended in Z
};
// False when the text is not a valid date or date-time (ranges are checked: no month 13, no 30 February).
bool parseDateValue(const char* text, DateValue& out);

// "PT45M", "P1D", "P1DT2H", "P2W", "-PT15M": seconds. False when malformed.
bool parseDuration(const char* text, int64_t& seconds);

// "+0100", "-0500", "+053000": seconds east of UTC. False when malformed.
bool parseUtcOffset(const char* text, int32_t& seconds);

// The device's "now" as local wall time. The clock chip, when it has a time, is taken as it reads: that is the time
// on the screen, and no offset is added to it. Only without one is the network's UTC used, moved by the place's
// offset. False when neither is known.
inline bool deviceNowWall(const bool clockValid, const int64_t clockWall, const int64_t networkUtc,
                          const int32_t offset, int64_t& wall) {
  if (clockValid) {
    wall = clockWall;
    return true;
  }
  if (networkUtc <= 0) return false;
  wall = networkUtc + offset;
  return true;
}

}  // namespace cal
