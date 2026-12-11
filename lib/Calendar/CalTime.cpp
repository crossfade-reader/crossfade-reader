#include "CalTime.h"

#include <cctype>
#include <climits>
#include <cstring>

namespace cal {

int32_t daysFromCivil(const int year, const int month, const int day) {
  const int y = year - (month <= 2 ? 1 : 0);
  const int era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = static_cast<unsigned>(y - era * 400);
  const unsigned doy = static_cast<unsigned>((153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1);
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + static_cast<int32_t>(doe) - 719468;
}

void civilFromDays(const int32_t days, int& year, int& month, int& day) {
  const int32_t z = days + 719468;
  const int32_t era = (z >= 0 ? z : z - 146096) / 146097;
  const unsigned doe = static_cast<unsigned>(z - era * 146097);
  const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  const int y = static_cast<int>(yoe) + era * 400;
  const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const unsigned mp = (5 * doy + 2) / 153;
  day = static_cast<int>(doy - (153 * mp + 2) / 5 + 1);
  month = static_cast<int>(mp < 10 ? mp + 3 : mp - 9);
  year = y + (month <= 2 ? 1 : 0);
}

int daysInMonth(const int year, const int month) {
  static const int kDays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  if (month < 1 || month > 12) return 0;
  const bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
  return month == 2 && leap ? 29 : kDays[month - 1];
}

int weekdayOf(const int32_t days) {
  // Day 0 was a Thursday (3 with Monday = 0).
  return static_cast<int>(((static_cast<int64_t>(days) + 3) % 7 + 7) % 7);
}

int32_t nthWeekdayOfMonth(const int year, const int month, const int ordinal, const int weekday) {
  const int dim = daysInMonth(year, month);
  if (dim == 0 || ordinal == 0) return INT32_MIN;
  const int32_t first = daysFromCivil(year, month, 1);
  if (ordinal > 0) {
    const int d = 1 + (weekday - weekdayOf(first) + 7) % 7 + (ordinal - 1) * 7;
    return d <= dim ? first + d - 1 : INT32_MIN;
  }
  const int32_t last = first + dim - 1;
  const int d = dim - (weekdayOf(last) - weekday + 7) % 7 + (ordinal + 1) * 7;
  return d >= 1 ? first + d - 1 : INT32_MIN;
}

namespace {
bool digits(const char* s, const int n, int& out) {
  int v = 0;
  for (int i = 0; i < n; ++i) {
    if (s[i] < '0' || s[i] > '9') return false;
    v = v * 10 + (s[i] - '0');
  }
  out = v;
  return true;
}
}  // namespace

bool parseDateValue(const char* text, DateValue& out) {
  if (!text) return false;
  while (*text == ' ') ++text;
  size_t len = strlen(text);
  while (len && (text[len - 1] == ' ' || text[len - 1] == '\r')) --len;
  if (len != 8 && len != 15 && len != 16) return false;
  int y, m, d;
  if (!digits(text, 4, y) || !digits(text + 4, 2, m) || !digits(text + 6, 2, d)) return false;
  // 1601 is the year Outlook dates its time zone rules from.
  if (y < 1600 || y > 2200 || m < 1 || m > 12 || d < 1 || d > daysInMonth(y, m)) return false;
  out = DateValue{};
  out.wall = static_cast<int64_t>(daysFromCivil(y, m, d)) * kDay;
  if (len == 8) {
    out.isDate = true;
    return true;
  }
  int hh, mi, ss;
  if ((text[8] != 'T' && text[8] != 't') || !digits(text + 9, 2, hh) || !digits(text + 11, 2, mi) ||
      !digits(text + 13, 2, ss)) {
    return false;
  }
  if (hh > 23 || mi > 59 || ss > 60) return false;
  if (len == 16) {
    if (text[15] != 'Z' && text[15] != 'z') return false;
    out.isUtc = true;
  }
  out.wall += hh * 3600 + mi * 60 + (ss > 59 ? 59 : ss);
  return true;
}

bool parseDuration(const char* text, int64_t& seconds) {
  if (!text) return false;
  while (*text == ' ') ++text;
  int sign = 1;
  if (*text == '+' || *text == '-') {
    if (*text == '-') sign = -1;
    ++text;
  }
  if (*text != 'P' && *text != 'p') return false;
  ++text;
  int64_t total = 0;
  bool inTime = false;
  bool any = false;
  while (*text && *text != ' ' && *text != '\r') {
    if (*text == 'T' || *text == 't') {
      inTime = true;
      ++text;
      continue;
    }
    int64_t n = 0;
    int nd = 0;
    while (*text >= '0' && *text <= '9') {
      n = n * 10 + (*text - '0');
      if (++nd > 9) return false;
      ++text;
    }
    if (nd == 0) return false;
    const char unit = static_cast<char>(toupper(static_cast<unsigned char>(*text)));
    if (unit == 'W' && !inTime) {
      total += n * 7 * kDay;
    } else if (unit == 'D' && !inTime) {
      total += n * kDay;
    } else if (unit == 'H' && inTime) {
      total += n * 3600;
    } else if (unit == 'M' && inTime) {
      total += n * 60;
    } else if (unit == 'S' && inTime) {
      total += n;
    } else {
      return false;
    }
    any = true;
    ++text;
  }
  if (!any) return false;
  seconds = sign * total;
  return true;
}

bool parseUtcOffset(const char* text, int32_t& seconds) {
  if (!text) return false;
  while (*text == ' ') ++text;
  int sign = 1;
  if (*text == '-') {
    sign = -1;
  } else if (*text != '+') {
    return false;
  }
  ++text;
  size_t len = strlen(text);
  while (len && (text[len - 1] == ' ' || text[len - 1] == '\r')) --len;
  if (len != 4 && len != 6) return false;
  int hh, mm, ss = 0;
  if (!digits(text, 2, hh) || !digits(text + 2, 2, mm)) return false;
  if (len == 6 && !digits(text + 4, 2, ss)) return false;
  if (hh > 18 || mm > 59 || ss > 59) return false;
  seconds = sign * (hh * 3600 + mm * 60 + ss);
  return true;
}

}  // namespace cal
