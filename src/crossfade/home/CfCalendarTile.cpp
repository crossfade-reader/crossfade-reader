#include "CfCalendarTile.h"

#if CROSSFADE_AUDIO || defined(CF_HOST_TEST)

#include <cstdio>

namespace cf::home::tiles {

namespace {

constexpr const char* kDot = " \xC2\xB7 ";
constexpr const char* kDash = " \xE2\x80\x93 ";

// Days from 1970-01-01 to a civil date (proleptic Gregorian).
int64_t daysFromCivil(int y, const int m, const int d) {
  y -= m <= 2;
  const int64_t era = (y >= 0 ? y : y - 399) / 400;
  const int yoe = static_cast<int>(y - era * 400);
  const int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  const int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + doe - 719468;
}

// Appends a part to a "a · b · c" line.
void addPart(char* out, const size_t cap, size_t& at, const char* part) {
  if (!part || !*part || at + 1 >= cap) return;
  const int n = snprintf(out + at, cap - at, "%s%s", at ? kDot : "", part);
  if (n < 0) return;
  at = at + static_cast<size_t>(n) < cap ? at + static_cast<size_t>(n) : cap - 1;
}

}  // namespace

CalState calState(const bool configured, const bool updating, const bool fetched, const bool failed,
                  const bool haveEvents) {
  if (!configured) return CalState::NotSetUp;
  if (updating) return CalState::Updating;
  if (failed && !haveEvents) return CalState::Failed;
  if (!fetched) return CalState::NeverFetched;
  return haveEvents ? CalState::Events : CalState::Nothing;
}

int64_t calMinutes(const int year, const int month, const int day, const int hour, const int minute) {
  return daysFromCivil(year, month, day) * 1440 + hour * 60 + minute;
}

CalPhase calPhase(const bool wholeDay, const int64_t start, const int64_t end, const int64_t now) {
  if (wholeDay) return CalPhase::AllDay;
  if (now >= end && now >= start) return CalPhase::Ended;
  return now >= start ? CalPhase::Now : CalPhase::Ahead;
}

int calSmallPick(const CalSlot* slots, const int count) {
  int allDay = -1;
  int later = -1;
  for (int i = 0; i < count; ++i) {
    const CalSlot& s = slots[i];
    if (s.phase == CalPhase::Ended) continue;
    if (s.day != 0) {
      if (later < 0) later = i;
      continue;
    }
    if (s.phase != CalPhase::AllDay) return i;
    if (allDay < 0) allDay = i;
  }
  return allDay >= 0 ? allDay : later;
}

int calWidePages(const CalSlot* slots, const int count, uint8_t out[kCalWidePages]) {
  int n = 0;
  int others = 0;
  for (int i = 0; i < count && i < 256 && n < kCalWidePages; ++i) {
    const CalSlot& s = slots[i];
    if (s.phase == CalPhase::Ended) continue;
    const bool todayAllDay = s.day == 0 && s.phase == CalPhase::AllDay;
    if (!todayAllDay) {
      if (others >= kCalWideTimed) break;
      ++others;
    }
    out[n++] = static_cast<uint8_t>(i);
  }
  return n;
}

void calSmallWhen(const CalSlot& slot, const char* start, const char* weekday, const CalWords& words, char* out,
                  const size_t cap) {
  if (cap == 0) return;
  out[0] = '\0';
  if (slot.day == 0) {
    snprintf(out, cap, "%s",
             slot.phase == CalPhase::Now ? words.now : slot.phase == CalPhase::AllDay ? words.allDay : start);
  } else if (slot.day == 1) {
    snprintf(out, cap, "%s", words.tomorrow);
  } else if (slot.phase == CalPhase::AllDay || !start || !*start) {
    snprintf(out, cap, "%s", weekday);
  } else {
    snprintf(out, cap, "%s %s", weekday, start);
  }
}

void calWideWhen(const CalSlot& slot, const char* start, const char* end, const char* date, const char* calendar,
                 const CalWords& words, char* out, const size_t cap) {
  if (cap == 0) return;
  out[0] = '\0';
  size_t at = 0;
  if (slot.day == 1) {
    addPart(out, cap, at, words.tomorrow);
  } else if (slot.day > 1) {
    addPart(out, cap, at, date);
  } else if (slot.phase == CalPhase::Now) {
    addPart(out, cap, at, words.now);
  }
  if (slot.phase == CalPhase::AllDay) {
    addPart(out, cap, at, words.allDay);
  } else {
    char range[48];
    if (end && *end) {
      snprintf(range, sizeof(range), "%s%s%s", start, kDash, end);
    } else {
      snprintf(range, sizeof(range), "%s", start);
    }
    addPart(out, cap, at, range);
  }
  addPart(out, cap, at, calendar);
}

CalAgenda calAgenda(const int room, const int rowHeight, const int headingHeight, const int dayCount,
                    const int nextCount) {
  CalAgenda a;
  if (rowHeight <= 0 || room < rowHeight) return a;
  const int fit = room / rowHeight;
  const int want = dayCount > 0 ? dayCount : 1;  // "Nothing today" takes a row
  int rows = want < fit ? want : fit;
  if (rows > 255) rows = 255;
  a.rows = static_cast<uint8_t>(rows);
  int used = rows * rowHeight;
  // The next day: only when the whole of this one is shown, and its heading has a row under it.
  if (rows == want && nextCount > 0 && used + headingHeight + rowHeight <= room) {
    a.heading = true;
    used += headingHeight;
    int more = (room - used) / rowHeight;
    if (more > nextCount) more = nextCount;
    if (more > 255) more = 255;
    a.nextRows = static_cast<uint8_t>(more);
    used += more * rowHeight;
  }
  a.height = static_cast<int16_t>(used);
  return a;
}

}  // namespace cf::home::tiles

#endif  // CROSSFADE_AUDIO || CF_HOST_TEST
