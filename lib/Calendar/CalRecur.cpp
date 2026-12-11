#include "CalRecur.h"

#include <algorithm>
#include <cctype>
#include <climits>
#include <cstdlib>
#include <cstring>

namespace cal {

namespace {

int weekdayFromCode(const char a, const char b) {
  static const char kCodes[7][3] = {"MO", "TU", "WE", "TH", "FR", "SA", "SU"};
  const char u0 = static_cast<char>(toupper(static_cast<unsigned char>(a)));
  const char u1 = static_cast<char>(toupper(static_cast<unsigned char>(b)));
  for (int i = 0; i < 7; ++i) {
    if (kCodes[i][0] == u0 && kCodes[i][1] == u1) return i;
  }
  return -1;
}

bool keyIs(const char* key, const size_t len, const char* name) {
  if (strlen(name) != len) return false;
  for (size_t i = 0; i < len; ++i) {
    if (toupper(static_cast<unsigned char>(key[i])) != name[i]) return false;
  }
  return true;
}

// A signed integer filling [s, s + len); false when it is not one.
bool integer(const char* s, const size_t len, long& out) {
  if (len == 0 || len > 10) return false;
  size_t i = 0;
  int sign = 1;
  if (s[0] == '+' || s[0] == '-') {
    if (s[0] == '-') sign = -1;
    i = 1;
  }
  if (i >= len) return false;
  long v = 0;
  for (; i < len; ++i) {
    if (s[i] < '0' || s[i] > '9') return false;
    v = v * 10 + (s[i] - '0');
  }
  out = sign * v;
  return true;
}

// Calls item(start, len) for each comma-separated piece; false when any call says so.
template <typename F>
bool eachItem(const char* s, const size_t len, F item) {
  size_t a = 0;
  for (size_t i = 0; i <= len; ++i) {
    if (i == len || s[i] == ',') {
      if (i > a && !item(s + a, i - a)) return false;
      a = i + 1;
    }
  }
  return true;
}

struct Candidates {
  int32_t* days;
  int count = 0;
  void add(const int32_t day) {
    if (day != INT32_MIN && count < kRecurScratch) days[count++] = day;
  }
};

bool weekdayListed(const RRule& r, const int weekday) {
  for (int i = 0; i < r.byDayCount; ++i) {
    if (r.byDay[i].weekday == weekday) return true;
  }
  return false;
}

// The rule's days within one month. defaultDay: the day of the month used when the rule names none.
void monthCandidates(const RRule& r, const int year, const int month, const int defaultDay, Candidates& c) {
  const int dim = daysInMonth(year, month);
  const int32_t first = daysFromCivil(year, month, 1);
  if (r.byMonthDayCount) {
    for (int i = 0; i < r.byMonthDayCount; ++i) {
      const int md = r.byMonthDay[i];
      const int d = md > 0 ? md : dim + 1 + md;
      if (d < 1 || d > dim) continue;
      const int32_t day = first + d - 1;
      if (r.byDayCount && !weekdayListed(r, weekdayOf(day))) continue;
      c.add(day);
    }
    return;
  }
  if (r.byDayCount) {
    for (int i = 0; i < r.byDayCount; ++i) {
      const RRule::ByDay& b = r.byDay[i];
      if (b.ordinal != 0) {
        c.add(nthWeekdayOfMonth(year, month, b.ordinal, b.weekday));
      } else {
        for (int n = 1; n <= 5; ++n) c.add(nthWeekdayOfMonth(year, month, n, b.weekday));
      }
    }
    return;
  }
  if (defaultDay >= 1 && defaultDay <= dim) c.add(first + defaultDay - 1);
}

void yearCandidates(const RRule& r, const int year, const int startMonth, const int startDom, Candidates& c) {
  if (r.byMonth) {
    for (int m = 1; m <= 12; ++m) {
      if (r.byMonth & (1 << m)) monthCandidates(r, year, m, startDom, c);
    }
    return;
  }
  if (r.byDayCount && !r.byMonthDayCount) {
    // Weekdays counted within the year ("20MO" is the 20th Monday).
    const int32_t first = daysFromCivil(year, 1, 1);
    const int32_t last = daysFromCivil(year, 12, 31);
    for (int i = 0; i < r.byDayCount; ++i) {
      const RRule::ByDay& b = r.byDay[i];
      const int32_t firstHit = first + (b.weekday - weekdayOf(first) + 7) % 7;
      const int32_t lastHit = last - (weekdayOf(last) - b.weekday + 7) % 7;
      if (b.ordinal > 0) {
        const int32_t day = firstHit + (b.ordinal - 1) * 7;
        if (day <= last) c.add(day);
      } else if (b.ordinal < 0) {
        const int32_t day = lastHit + (b.ordinal + 1) * 7;
        if (day >= first) c.add(day);
      } else {
        for (int32_t day = firstHit; day <= last; day += 7) c.add(day);
      }
    }
    return;
  }
  if (r.byMonthDayCount) {
    for (int m = 1; m <= 12; ++m) monthCandidates(r, year, m, startDom, c);
    return;
  }
  if (startDom <= daysInMonth(year, startMonth)) c.add(daysFromCivil(year, startMonth, startDom));
}

bool monthAllowed(const RRule& r, const int32_t day) {
  if (!r.byMonth) return true;
  int y, m, d;
  civilFromDays(day, y, m, d);
  return (r.byMonth & (1 << m)) != 0;
}

bool monthDayAllowed(const RRule& r, const int32_t day) {
  if (!r.byMonthDayCount) return true;
  int y, m, d;
  civilFromDays(day, y, m, d);
  const int dim = daysInMonth(y, m);
  for (int i = 0; i < r.byMonthDayCount; ++i) {
    const int md = r.byMonthDay[i];
    if ((md > 0 ? md : dim + 1 + md) == d) return true;
  }
  return false;
}

}  // namespace

bool parseRRule(const char* value, RRule& out) {
  out = RRule{};
  if (!value) return false;
  const char* p = value;
  while (*p) {
    const char* partEnd = strchr(p, ';');
    const size_t partLen = partEnd ? static_cast<size_t>(partEnd - p) : strlen(p);
    const char* eq = static_cast<const char*>(memchr(p, '=', partLen));
    if (eq) {
      const size_t keyLen = static_cast<size_t>(eq - p);
      const char* v = eq + 1;
      size_t vLen = partLen - keyLen - 1;
      while (vLen && (v[vLen - 1] == ' ' || v[vLen - 1] == '\r')) --vLen;
      long n = 0;
      if (keyIs(p, keyLen, "FREQ")) {
        if (keyIs(v, vLen, "DAILY")) {
          out.freq = Freq::Daily;
        } else if (keyIs(v, vLen, "WEEKLY")) {
          out.freq = Freq::Weekly;
        } else if (keyIs(v, vLen, "MONTHLY")) {
          out.freq = Freq::Monthly;
        } else if (keyIs(v, vLen, "YEARLY")) {
          out.freq = Freq::Yearly;
        } else if (keyIs(v, vLen, "HOURLY") || keyIs(v, vLen, "MINUTELY") || keyIs(v, vLen, "SECONDLY")) {
          out.freq = Freq::Daily;
          out.unsupported = true;
        } else {
          return false;
        }
      } else if (keyIs(p, keyLen, "INTERVAL")) {
        if (!integer(v, vLen, n) || n < 1 || n > 100000) return false;
        out.interval = static_cast<int32_t>(n);
      } else if (keyIs(p, keyLen, "COUNT")) {
        if (!integer(v, vLen, n) || n < 1 || n > 1000000) return false;
        out.count = static_cast<int32_t>(n);
      } else if (keyIs(p, keyLen, "UNTIL")) {
        char text[20];
        if (vLen >= sizeof(text)) return false;
        memcpy(text, v, vLen);
        text[vLen] = '\0';
        if (!parseDateValue(text, out.until)) return false;
        out.hasUntil = true;
      } else if (keyIs(p, keyLen, "WKST")) {
        const int wd = vLen == 2 ? weekdayFromCode(v[0], v[1]) : -1;
        if (wd < 0) return false;
        out.wkst = static_cast<int8_t>(wd);
      } else if (keyIs(p, keyLen, "BYDAY")) {
        const bool ok = eachItem(v, vLen, [&](const char* s, const size_t len) {
          if (len < 2) return false;
          const int wd = weekdayFromCode(s[len - 2], s[len - 1]);
          long ordinal = 0;
          if (wd < 0 || (len > 2 && !integer(s, len - 2, ordinal)) || ordinal < -53 || ordinal > 53) return false;
          if (out.byDayCount < RRule::kMaxByDay) {
            out.byDay[out.byDayCount++] = {static_cast<int8_t>(ordinal), static_cast<int8_t>(wd)};
          }
          return true;
        });
        if (!ok) return false;
      } else if (keyIs(p, keyLen, "BYMONTHDAY")) {
        const bool ok = eachItem(v, vLen, [&](const char* s, const size_t len) {
          long md = 0;
          if (!integer(s, len, md) || md == 0 || md < -31 || md > 31) return false;
          if (out.byMonthDayCount < RRule::kMaxByMonthDay) out.byMonthDay[out.byMonthDayCount++] = static_cast<int8_t>(md);
          return true;
        });
        if (!ok) return false;
      } else if (keyIs(p, keyLen, "BYMONTH")) {
        const bool ok = eachItem(v, vLen, [&](const char* s, const size_t len) {
          long m = 0;
          if (!integer(s, len, m) || m < 1 || m > 12) return false;
          out.byMonth = static_cast<uint16_t>(out.byMonth | (1 << m));
          return true;
        });
        if (!ok) return false;
      } else if (keyIs(p, keyLen, "BYSETPOS")) {
        const bool ok = eachItem(v, vLen, [&](const char* s, const size_t len) {
          long pos = 0;
          if (!integer(s, len, pos) || pos == 0 || pos < -366 || pos > 366) return false;
          if (out.bySetPosCount < RRule::kMaxBySetPos) out.bySetPos[out.bySetPosCount++] = static_cast<int16_t>(pos);
          return true;
        });
        if (!ok) return false;
      } else if (keyIs(p, keyLen, "BYWEEKNO") || keyIs(p, keyLen, "BYYEARDAY") || keyIs(p, keyLen, "BYHOUR") ||
                 keyIs(p, keyLen, "BYMINUTE") || keyIs(p, keyLen, "BYSECOND")) {
        out.unsupported = true;
      }
      // Anything else (X- parts) is ignored.
    }
    if (!partEnd) break;
    p = partEnd + 1;
  }
  if (out.freq == Freq::None) return false;
  // Ordinals mean something only by month or year; on a weekly or daily rule they are dropped.
  if (out.freq == Freq::Daily || out.freq == Freq::Weekly) {
    for (int i = 0; i < out.byDayCount; ++i) out.byDay[i].ordinal = 0;
  }
  return true;
}

int expandRRule(const RRule& rule, const int32_t startDay, const int32_t startSecond, const int64_t untilWall,
                const int32_t fromDay, const int32_t toDay, const RecurVisit visit, void* context,
                int32_t* scratch) {
  if (rule.freq == Freq::None || rule.unsupported || !scratch || !visit) return 0;
  const int32_t interval = rule.interval < 1 ? 1 : rule.interval;
  int startYear, startMonth, startDom;
  civilFromDays(startDay, startYear, startMonth, startDom);
  const int32_t weekStart0 = startDay - (weekdayOf(startDay) - rule.wkst + 7) % 7;
  const int64_t month0 = static_cast<int64_t>(startYear) * 12 + (startMonth - 1);

  // Without COUNT nothing before the range matters: start at the period that holds fromDay.
  int64_t k = 0;
  if (rule.count == 0 && fromDay > startDay) {
    int fy, fm, fd;
    civilFromDays(fromDay, fy, fm, fd);
    switch (rule.freq) {
      case Freq::Daily:
        k = (static_cast<int64_t>(fromDay) - startDay) / interval;
        break;
      case Freq::Weekly:
        k = (static_cast<int64_t>(fromDay) - weekStart0) / (7LL * interval);
        break;
      case Freq::Monthly:
        k = (static_cast<int64_t>(fy) * 12 + (fm - 1) - month0) / interval;
        break;
      case Freq::Yearly:
        k = (fy - startYear) / interval;
        break;
      case Freq::None:
        break;
    }
    if (k < 0) k = 0;
  }

  int visited = 0;
  int32_t counted = 0;
  // A rule that can never match (BYMONTHDAY=31 in February only) must still end.
  constexpr int kMaxPeriods = 60000;
  for (int periods = 0; periods < kMaxPeriods; ++periods, ++k) {
    Candidates c{scratch};
    int32_t periodStart = 0;
    switch (rule.freq) {
      case Freq::Daily: {
        const int64_t day = static_cast<int64_t>(startDay) + k * interval;
        if (day > INT32_MAX / 2) return visited;
        periodStart = static_cast<int32_t>(day);
        if (monthAllowed(rule, periodStart) && monthDayAllowed(rule, periodStart) &&
            (!rule.byDayCount || weekdayListed(rule, weekdayOf(periodStart)))) {
          c.add(periodStart);
        }
        break;
      }
      case Freq::Weekly: {
        const int64_t day = static_cast<int64_t>(weekStart0) + k * 7LL * interval;
        if (day > INT32_MAX / 2) return visited;
        periodStart = static_cast<int32_t>(day);
        if (rule.byDayCount) {
          for (int i = 0; i < rule.byDayCount; ++i) {
            const int32_t d = periodStart + (rule.byDay[i].weekday - rule.wkst + 7) % 7;
            if (monthAllowed(rule, d)) c.add(d);
          }
        } else {
          const int32_t d = periodStart + (weekdayOf(startDay) - rule.wkst + 7) % 7;
          if (monthAllowed(rule, d)) c.add(d);
        }
        break;
      }
      case Freq::Monthly: {
        const int64_t mi = month0 + k * interval;
        const int year = static_cast<int>(mi / 12);
        const int month = static_cast<int>(mi % 12) + 1;
        if (year > 2200) return visited;
        periodStart = daysFromCivil(year, month, 1);
        if (!rule.byMonth || (rule.byMonth & (1 << month))) monthCandidates(rule, year, month, startDom, c);
        break;
      }
      case Freq::Yearly: {
        const int64_t year = startYear + k * interval;
        if (year > 2200) return visited;
        periodStart = daysFromCivil(static_cast<int>(year), 1, 1);
        yearCandidates(rule, static_cast<int>(year), startMonth, startDom, c);
        break;
      }
      case Freq::None:
        return visited;
    }
    if (periodStart > toDay) return visited;
    if (untilWall != INT64_MAX && static_cast<int64_t>(periodStart) * kDay > untilWall) return visited;

    std::sort(c.days, c.days + c.count);
    c.count = static_cast<int>(std::unique(c.days, c.days + c.count) - c.days);
    if (rule.bySetPosCount && c.count) {
      // Keep only the named positions of the period's set (1 = first, -1 = last).
      int32_t picked[RRule::kMaxBySetPos];
      int n = 0;
      for (int i = 0; i < rule.bySetPosCount; ++i) {
        const int pos = rule.bySetPos[i];
        const int index = pos > 0 ? pos - 1 : c.count + pos;
        if (index >= 0 && index < c.count) picked[n++] = c.days[index];
      }
      std::sort(picked, picked + n);
      n = static_cast<int>(std::unique(picked, picked + n) - picked);
      for (int i = 0; i < n; ++i) c.days[i] = picked[i];
      c.count = n;
    }
    // The event's own first day is always an occurrence, whether or not the rule names it.
    bool startPending = k == 0;
    for (int i = 0; i <= c.count; ++i) {
      int32_t day;
      if (startPending && (i == c.count || c.days[i] >= startDay)) {
        day = startDay;
        startPending = false;
        if (i < c.count && c.days[i] == startDay) {
          // the rule names it too: once
        } else {
          --i;  // visit c.days[i] again after the start day
        }
      } else if (i < c.count) {
        day = c.days[i];
      } else {
        break;
      }
      if (day < startDay) continue;
      if (untilWall != INT64_MAX && static_cast<int64_t>(day) * kDay + startSecond > untilWall) return visited;
      if (rule.count && counted >= rule.count) return visited;
      ++counted;
      if (day > toDay) return visited;
      if (day >= fromDay) {
        ++visited;
        if (!visit(context, day)) return visited;
      }
    }
    if (rule.count && counted >= rule.count) return visited;
  }
  return visited;
}

}  // namespace cal
