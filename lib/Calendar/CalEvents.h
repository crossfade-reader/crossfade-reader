#pragma once

// The events lib/Calendar keeps: one Occurrence per time an event happens inside the window (a weekly meeting is one
// Occurrence a week), in a fixed-size list the caller owns. Times are wall seconds on the DEVICE's clock since
// 1970-01-01 00:00 (see CalTime.h): what the user reads on the screen.

#include <cstdint>

#include "CalTime.h"

namespace cal {

struct Occurrence {
  enum : uint8_t { kAllDay = 1, kRecurring = 2, kOverride = 4 };

  int64_t start = 0;   // device wall seconds
  int64_t end = 0;     // exclusive; == start for an event with no length
  int64_t slot = 0;    // a repeating event's occurrence as the rule placed it (UTC, or the wall time of a floating
                       // event): what RECURRENCE-ID and EXDATE name
  int32_t slotDay = 0;  // and its day on the event's own clock
  uint32_t uid = 0;    // hash of the event's UID (0: none)
  uint8_t calendar = 0;  // which subscription it came from
  uint8_t flags = 0;
  char title[72] = {};
  char location[56] = {};

  bool allDay() const { return (flags & kAllDay) != 0; }
};

// A fixed-size list of occurrences in caller-provided storage. When it is full, a new occurrence replaces the one
// that starts latest (if it starts earlier itself): the nearest events are the ones worth keeping.
class EventList {
 public:
  EventList(Occurrence* storage, int capacity) : items_(storage), capacity_(capacity) {}

  bool add(const Occurrence& occurrence);
  // Removes the occurrences for which drop(item) is true; returns how many.
  template <typename F>
  int removeIf(F drop) {
    int kept = 0;
    for (int i = 0; i < count_; ++i) {
      if (drop(items_[i])) continue;
      if (kept != i) items_[kept] = items_[i];
      ++kept;
    }
    const int removed = count_ - kept;
    count_ = kept;
    return removed;
  }
  // By start, all-day first on the same moment, then by title.
  void sort();

  int count() const { return count_; }
  int capacity() const { return capacity_; }
  int dropped() const { return dropped_; }  // occurrences that did not fit
  const Occurrence& operator[](int i) const { return items_[i]; }
  Occurrence* data() { return items_; }
  const Occurrence* data() const { return items_; }
  void setCount(int count) { count_ = count < 0 ? 0 : count > capacity_ ? capacity_ : count; }

 private:
  Occurrence* items_;
  int capacity_;
  int count_ = 0;
  int dropped_ = 0;
};

// --- Agenda queries (cheap: one pass over the list) ---------------------------------------------------------------

// How an occurrence sits in the day it is listed under.
enum class DayPart : uint8_t {
  Whole,   // starts and ends that day (or has no length)
  First,   // starts that day, runs on past midnight
  Middle,  // covers the whole day
  Last,    // began on an earlier day, ends that day
};

struct DayEntry {
  const Occurrence* occurrence;
  DayPart part;
  bool allDay;  // listed as all-day that day: an all-day event, or a longer one covering the whole day
};

// The occurrences that touch the day starting at dayStart (device wall seconds, a midnight), all-day first, then by
// start, then by title. An event spanning several days is listed on each. Returns how many were written (<= max).
// calendars: bit (1 << Occurrence::calendar) set for the calendars to list (all by default).
int eventsOnDay(const Occurrence* items, int count, int64_t dayStart, DayEntry* out, int max,
                uint32_t calendars = 0xFFFFFFFFu);

// The event to show as "next": the earliest timed event of today that has not ended; failing that an all-day (or
// longer, already running) event covering today; failing that the earliest event of the following days. Only events
// starting before todayStart + days * 24 h count. nullptr when there is none.
const Occurrence* nextEvent(const Occurrence* items, int count, int64_t now, int days,
                            uint32_t calendars = 0xFFFFFFFFu);

}  // namespace cal
