#pragma once

// Recurrence rules (RFC 5545 RRULE) for lib/Calendar: the part of the rule language calendars use for ordinary
// repeating events. Supported: FREQ=DAILY / WEEKLY / MONTHLY / YEARLY with INTERVAL, COUNT, UNTIL, BYDAY (with
// ordinals such as 2TU and -1FR for MONTHLY and YEARLY), BYMONTHDAY (negative = from the month's end), BYMONTH,
// BYSETPOS and WKST. Not supported (the rule is marked `unsupported`, and the parser then shows only the event's
// first date): FREQ=HOURLY / MINUTELY / SECONDLY, BYWEEKNO, BYYEARDAY, BYHOUR, BYMINUTE, BYSECOND.
//
// Rules work on whole days of the event's own clock; the time of day is the event's.

#include <cstdint>

#include "CalTime.h"

namespace cal {

enum class Freq : uint8_t { None, Daily, Weekly, Monthly, Yearly };

struct RRule {
  static constexpr int kMaxByDay = 14;
  static constexpr int kMaxByMonthDay = 12;
  static constexpr int kMaxBySetPos = 6;
  struct ByDay {
    int8_t ordinal;  // 0 = every such weekday
    int8_t weekday;  // 0 Monday ... 6 Sunday
  };

  Freq freq = Freq::None;
  bool unsupported = false;  // a part this file does not handle: do not expand
  int32_t interval = 1;
  int32_t count = 0;  // 0 = no COUNT
  bool hasUntil = false;
  DateValue until;
  ByDay byDay[kMaxByDay] = {};
  uint8_t byDayCount = 0;
  int8_t byMonthDay[kMaxByMonthDay] = {};
  uint8_t byMonthDayCount = 0;
  uint16_t byMonth = 0;  // bit (1 << month), months 1-12
  int16_t bySetPos[kMaxBySetPos] = {};
  uint8_t bySetPosCount = 0;
  int8_t wkst = 0;  // week start, 0 Monday
};

// Parses an RRULE value ("FREQ=WEEKLY;INTERVAL=2;BYDAY=MO,WE"). False when it has no usable FREQ or a part is
// malformed; `out.unsupported` is set (and true returned) for a well-formed rule with a part that is not handled.
bool parseRRule(const char* value, RRule& out);

// The days a rule falls on.
//   startDay   the event's first day (DTSTART); it is always the first occurrence
//   startSecond its second of the day (for UNTIL)
//   untilWall  the last moment an occurrence may start, on the event's clock (INT64_MAX: none)
//   fromDay .. toDay  only days in this range are visited (COUNT still counts the earlier ones)
// visit(context, day) is called in ascending order; it returns false to stop. scratch must hold kRecurScratch
// values. Returns the number of days visited.
constexpr int kRecurScratch = 380;
using RecurVisit = bool (*)(void* context, int32_t day);
int expandRRule(const RRule& rule, int32_t startDay, int32_t startSecond, int64_t untilWall, int32_t fromDay,
                int32_t toDay, RecurVisit visit, void* context, int32_t* scratch);

}  // namespace cal
