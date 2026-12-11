#include "CfDates.h"

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include <I18n.h>

#include <cstdio>
#include <cstring>
#include <ctime>

namespace cf::dates {

namespace {
// The Calendar's strings and the full day names start on Monday.
int mondayFirst(const int wday) { return (wday + 6) % 7; }
bool day(const int wday) { return wday >= 0 && wday <= 6; }
bool month(const int mon) { return mon >= 0 && mon <= 11; }
}  // namespace

const char* dayShort(const int wday) {
  static const StrId kIds[7] = {StrId::STR_CAL_DAY_1, StrId::STR_CAL_DAY_2, StrId::STR_CAL_DAY_3, StrId::STR_CAL_DAY_4,
                                StrId::STR_CAL_DAY_5, StrId::STR_CAL_DAY_6, StrId::STR_CAL_DAY_7};
  return day(wday) ? I18N.get(kIds[mondayFirst(wday)]) : "";
}

const char* dayFull(const int wday) {
  static const StrId kIds[7] = {StrId::STR_CF_WEEKDAY_1, StrId::STR_CF_WEEKDAY_2, StrId::STR_CF_WEEKDAY_3,
                                StrId::STR_CF_WEEKDAY_4, StrId::STR_CF_WEEKDAY_5, StrId::STR_CF_WEEKDAY_6,
                                StrId::STR_CF_WEEKDAY_7};
  return day(wday) ? I18N.get(kIds[mondayFirst(wday)]) : "";
}

const char* monthShort(const int mon) {
  static const StrId kIds[12] = {StrId::STR_CAL_MON_1, StrId::STR_CAL_MON_2,  StrId::STR_CAL_MON_3,
                                 StrId::STR_CAL_MON_4, StrId::STR_CAL_MON_5,  StrId::STR_CAL_MON_6,
                                 StrId::STR_CAL_MON_7, StrId::STR_CAL_MON_8,  StrId::STR_CAL_MON_9,
                                 StrId::STR_CAL_MON_10, StrId::STR_CAL_MON_11, StrId::STR_CAL_MON_12};
  return month(mon) ? I18N.get(kIds[mon]) : "";
}

const char* monthFull(const int mon) {
  static const StrId kIds[12] = {StrId::STR_CAL_MONTH_1,  StrId::STR_CAL_MONTH_2,  StrId::STR_CAL_MONTH_3,
                                 StrId::STR_CAL_MONTH_4,  StrId::STR_CAL_MONTH_5,  StrId::STR_CAL_MONTH_6,
                                 StrId::STR_CAL_MONTH_7,  StrId::STR_CAL_MONTH_8,  StrId::STR_CAL_MONTH_9,
                                 StrId::STR_CAL_MONTH_10, StrId::STR_CAL_MONTH_11, StrId::STR_CAL_MONTH_12};
  return month(mon) ? I18N.get(kIds[mon]) : "";
}

namespace {
// Fills a date pattern: {d} {m} the day and month (1-31, 1-12), {dd} {mm} the same with a leading zero, {yyyy} the
// year, {month} and {mon} the month's full and short names (English). Anything else is copied as it is.
void fill(const char* pattern, const int mday, const int mon, const int year, const bool shortNames, char* out,
          const size_t cap) {
  size_t n = 0;
  const auto put = [&](const char* s) {
    for (; *s && n + 1 < cap; ++s) out[n++] = *s;
  };
  char num[8];
  for (const char* p = pattern; *p && n + 1 < cap;) {
    const char* close = *p == '{' ? strchr(p, '}') : nullptr;
    if (!close) {
      out[n++] = *p++;
      continue;
    }
    const size_t len = static_cast<size_t>(close - p - 1);
    const auto is = [&](const char* name) { return strlen(name) == len && strncmp(p + 1, name, len) == 0; };
    if (is("d")) {
      snprintf(num, sizeof(num), "%d", mday);
      put(num);
    } else if (is("dd")) {
      snprintf(num, sizeof(num), "%02d", mday);
      put(num);
    } else if (is("m")) {
      snprintf(num, sizeof(num), "%d", mon + 1);
      put(num);
    } else if (is("mm")) {
      snprintf(num, sizeof(num), "%02d", mon + 1);
      put(num);
    } else if (is("yyyy")) {
      snprintf(num, sizeof(num), "%d", year);
      put(num);
    } else if (is("month")) {
      put(shortNames ? monthShort(mon) : monthFull(mon));
    } else if (is("mon")) {
      put(monthShort(mon));
    } else {
      out[n++] = *p++;  // not a field: the brace is text
      continue;
    }
    p = close + 1;
  }
  out[n] = '\0';
}
}  // namespace

void dayMonth(const int mday, const int mon, char* out, const size_t cap, const bool shortNames) {
  if (cap == 0) return;
  if (!month(mon)) {
    out[0] = '\0';
    return;
  }
  fill(tr(STR_CF_DATE_FORMAT), mday, mon, 0, shortNames, out, cap);
}

void dayMonthYear(const int mday, const int mon, const int year, char* out, const size_t cap) {
  if (cap == 0) return;
  if (!month(mon)) {
    out[0] = '\0';
    return;
  }
  fill(tr(STR_CF_DATE_YEAR_FORMAT), mday, mon, year, true, out, cap);
}

void utcDate(const int64_t utc, char* out, const size_t cap, const bool withYear) {
  if (cap == 0) return;
  out[0] = '\0';
  if (utc <= 0) return;
  const time_t t = static_cast<time_t>(utc);
  struct tm tmv {};
  if (!gmtime_r(&t, &tmv)) return;
  if (withYear) {
    dayMonthYear(tmv.tm_mday, tmv.tm_mon, tmv.tm_year + 1900, out, cap);
  } else {
    dayMonth(tmv.tm_mday, tmv.tm_mon, out, cap, true);
  }
}

}  // namespace cf::dates

#endif  // CROSSFADE_AUDIO
