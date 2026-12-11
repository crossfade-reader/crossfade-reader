#pragma once

// Time zones for lib/Calendar. A Zone is a short list of observances, the shape an .ics VTIMEZONE block has: each
// says "from this moment (and, when yearly, from the same rule every year after) the clock runs at offsetTo".
// Zones come from the feed's own VTIMEZONE blocks, or from the small built-in table below for feeds that name a zone
// without describing it.
//
// The built-in table holds today's rules only (no history): the United States and Canada, the European Union and
// its neighbours, Australia's south-east and New Zealand, and the common zones without daylight saving. Zones whose
// rules it does not hold (Chile, Egypt, Israel, Iran before 2022, ...) are not in it.

#include <cstdint>

#include "CalTime.h"

namespace cal {

struct Observance {
  int32_t offsetFrom = 0;  // seconds east of UTC before the change
  int32_t offsetTo = 0;    // and after it
  int64_t first = 0;       // the first change, on the clock that runs at offsetFrom
  bool yearly = false;     // repeats every year from `first` on
  int8_t month = 0;        // yearly: 1-12
  int8_t ordinal = 0;      // yearly: which `weekday` of the month (2 = second, -1 = last); 0 = the same day number
  int8_t weekday = 0;      // 0 Monday ... 6 Sunday
  int64_t until = INT64_MAX;  // yearly: no change after this moment (same clock as `first`)
};

struct Zone {
  static constexpr int kMaxObservances = 8;
  char id[64] = {};
  Observance observances[kMaxObservances];
  uint8_t count = 0;

  // Adds one; when full, the one that began earliest gives way (old history matters least).
  void add(const Observance& o);
};

// Seconds east of UTC in the zone at a wall time on the zone's own clock / at a UTC time.
int32_t zoneOffsetForWall(const Zone& zone, int64_t wall);
int32_t zoneOffsetForUtc(const Zone& zone, int64_t utc);

// Fills `out` from the built-in table. Accepts IANA names ("America/New_York"), a prefixed IANA name
// ("/citadel.org/20211207_1/America/New_York"), the Windows names Outlook and Exchange write ("Eastern Standard
// Time", "(UTC-05:00) Eastern Time (US & Canada)"), "UTC" / "GMT" / "Z", and plain offsets ("UTC-05:00",
// "GMT+0530", "Etc/GMT+5"); quotes around the name are ignored. False when the zone is not known.
bool builtinZone(const char* tzid, Zone& out);

}  // namespace cal
