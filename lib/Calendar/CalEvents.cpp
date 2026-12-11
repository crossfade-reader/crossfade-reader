#include "CalEvents.h"

#include <algorithm>
#include <cstring>

namespace cal {

namespace {
bool before(const Occurrence& a, const Occurrence& b) {
  if (a.start != b.start) return a.start < b.start;
  if (a.allDay() != b.allDay()) return a.allDay();
  const int t = strcmp(a.title, b.title);
  if (t != 0) return t < 0;
  return a.calendar < b.calendar;
}

bool listed(const Occurrence& o, const uint32_t calendars) {
  return o.calendar < 32 && (calendars & (1u << o.calendar)) != 0;
}

bool touchesDay(const Occurrence& o, const int64_t dayStart) {
  const int64_t dayEnd = dayStart + kDay;
  if (o.start >= dayEnd) return false;
  if (o.end > dayStart) return true;
  return o.end <= o.start && o.start >= dayStart;  // no length: listed where it starts
}
}  // namespace

bool EventList::add(const Occurrence& occurrence) {
  if (capacity_ <= 0) {
    ++dropped_;
    return false;
  }
  if (count_ < capacity_) {
    items_[count_++] = occurrence;
    return true;
  }
  ++dropped_;
  int latest = 0;
  for (int i = 1; i < count_; ++i) {
    if (items_[i].start > items_[latest].start) latest = i;
  }
  if (occurrence.start >= items_[latest].start) return false;
  items_[latest] = occurrence;
  return true;
}

void EventList::sort() { std::sort(items_, items_ + count_, before); }

int eventsOnDay(const Occurrence* items, const int count, const int64_t dayStart, DayEntry* out, const int max,
                const uint32_t calendars) {
  if (!items || !out || max <= 0) return 0;
  const int64_t dayEnd = dayStart + kDay;
  int n = 0;
  const auto entryBefore = [](const DayEntry& a, const DayEntry& b) {
    if (a.allDay != b.allDay) return a.allDay;
    if (a.allDay) {
      // All-day rows: plain all-day events first, each group by title.
      const int t = strcmp(a.occurrence->title, b.occurrence->title);
      if (t != 0) return t < 0;
      return a.occurrence->start < b.occurrence->start;
    }
    return before(*a.occurrence, *b.occurrence);
  };
  for (int i = 0; i < count; ++i) {
    const Occurrence& o = items[i];
    if (!touchesDay(o, dayStart) || !listed(o, calendars)) continue;
    DayEntry e;
    e.occurrence = &o;
    const bool startsBefore = o.start < dayStart;
    const bool endsAfter = o.end > dayEnd;
    e.part = startsBefore ? (o.end >= dayEnd ? DayPart::Middle : DayPart::Last)
                          : (endsAfter ? DayPart::First : DayPart::Whole);
    e.allDay = o.allDay() || e.part == DayPart::Middle;
    // Insertion sort into out; when full, the last (latest) entry gives way.
    int pos = n;
    while (pos > 0 && entryBefore(e, out[pos - 1])) --pos;
    if (pos >= max) continue;
    const int last = n < max ? n : max - 1;
    for (int k = last; k > pos; --k) out[k] = out[k - 1];
    out[pos] = e;
    if (n < max) ++n;
  }
  return n;
}

const Occurrence* nextEvent(const Occurrence* items, const int count, const int64_t now, const int days,
                            const uint32_t calendars) {
  if (!items) return nullptr;
  const int64_t todayStart = static_cast<int64_t>(dayOf(now)) * kDay;
  const int64_t todayEnd = todayStart + kDay;
  const int64_t limit = todayStart + static_cast<int64_t>(days) * kDay;
  const Occurrence* timedToday = nullptr;
  const Occurrence* coveringToday = nullptr;
  const Occurrence* later = nullptr;
  for (int i = 0; i < count; ++i) {
    const Occurrence& o = items[i];
    if (o.start >= limit || !listed(o, calendars)) continue;
    const bool ended = o.end > o.start ? o.end <= now : o.start < now;
    if (ended) continue;
    if (o.start >= todayEnd) {
      if (!later || before(o, *later)) later = &o;
    } else if (!o.allDay() && o.start >= todayStart) {
      if (!timedToday || before(o, *timedToday)) timedToday = &o;
    } else {
      if (!coveringToday || before(o, *coveringToday)) coveringToday = &o;
    }
  }
  return timedToday ? timedToday : coveringToday ? coveringToday : later;
}

}  // namespace cal
