#include "CalZones.h"

#include <cctype>
#include <cstdio>
#include <cstring>
#include <strings.h>

namespace cal {

void Zone::add(const Observance& o) {
  if (count < kMaxObservances) {
    observances[count++] = o;
    return;
  }
  int oldest = 0;
  for (int i = 1; i < count; ++i) {
    if (observances[i].first < observances[oldest].first) oldest = i;
  }
  if (o.first > observances[oldest].first) observances[oldest] = o;
}

namespace {

// The observance's change in `year`, on its offsetFrom clock; false when it has none that year.
bool onsetInYear(const Observance& o, const int year, int64_t& onset) {
  int fy, fm, fd;
  const int32_t firstDay = dayOf(o.first);
  civilFromDays(firstDay, fy, fm, fd);
  const int month = o.month ? o.month : fm;
  int32_t day;
  if (o.ordinal != 0) {
    day = nthWeekdayOfMonth(year, month, o.ordinal, o.weekday);
    if (day == INT32_MIN) return false;
  } else {
    if (fd > daysInMonth(year, month)) return false;
    day = daysFromCivil(year, month, fd);
  }
  onset = static_cast<int64_t>(day) * kDay + secondOfDay(o.first);
  return onset >= o.first && onset <= o.until;
}

// The observance's latest change at or before t (t on its offsetFrom clock); false when none.
bool latestOnset(const Observance& o, const int64_t t, int64_t& onset) {
  if (t < o.first) return false;
  if (!o.yearly) {
    onset = o.first;
    return true;
  }
  int y, m, d;
  civilFromDays(dayOf(t), y, m, d);
  for (int year = y; year >= y - 1; --year) {
    int64_t candidate;
    if (onsetInYear(o, year, candidate) && candidate <= t) {
      onset = candidate;
      return true;
    }
  }
  // A rule that ended (UNTIL) long ago: its last change still stands until another observance takes over.
  if (o.until != INT64_MAX && t > o.until) {
    civilFromDays(dayOf(o.until), y, m, d);
    for (int year = y; year >= y - 1; --year) {
      int64_t candidate;
      if (onsetInYear(o, year, candidate)) {
        onset = candidate;
        return true;
      }
    }
  }
  return false;
}

int32_t offsetAt(const Zone& zone, const int64_t t, const bool isUtc) {
  if (zone.count == 0) return 0;
  // Before every observance: what the earliest one changed from.
  int earliest = 0;
  for (int i = 1; i < zone.count; ++i) {
    if (zone.observances[i].first - zone.observances[i].offsetFrom <
        zone.observances[earliest].first - zone.observances[earliest].offsetFrom) {
      earliest = i;
    }
  }
  int32_t offset = zone.observances[earliest].offsetFrom;
  int64_t bestUtc = INT64_MIN;
  for (int i = 0; i < zone.count; ++i) {
    const Observance& o = zone.observances[i];
    int64_t onset;
    if (!latestOnset(o, isUtc ? t + o.offsetFrom : t, onset)) continue;
    const int64_t onsetUtc = onset - o.offsetFrom;
    if (onsetUtc > bestUtc) {
      bestUtc = onsetUtc;
      offset = o.offsetTo;
    }
  }
  return offset;
}

enum class Rule : uint8_t { Fixed, NorthAmerica, Europe, Australia, NewZealand };

struct Builtin {
  const char* name;
  int16_t standardMinutes;
  Rule rule;
};

// IANA names first, then the Windows names Outlook and Exchange write. Standard-time offsets in minutes.
const Builtin kBuiltins[] = {
    {"UTC", 0, Rule::Fixed},
    {"Etc/UTC", 0, Rule::Fixed},
    {"Etc/GMT", 0, Rule::Fixed},
    {"GMT", 0, Rule::Fixed},
    {"Z", 0, Rule::Fixed},
    // North America
    {"America/New_York", -300, Rule::NorthAmerica},
    {"America/Detroit", -300, Rule::NorthAmerica},
    {"America/Toronto", -300, Rule::NorthAmerica},
    {"America/Montreal", -300, Rule::NorthAmerica},
    {"America/Indiana/Indianapolis", -300, Rule::NorthAmerica},
    {"America/Chicago", -360, Rule::NorthAmerica},
    {"America/Winnipeg", -360, Rule::NorthAmerica},
    {"America/Denver", -420, Rule::NorthAmerica},
    {"America/Edmonton", -420, Rule::NorthAmerica},
    {"America/Boise", -420, Rule::NorthAmerica},
    {"America/Phoenix", -420, Rule::Fixed},
    {"America/Los_Angeles", -480, Rule::NorthAmerica},
    {"America/Vancouver", -480, Rule::NorthAmerica},
    {"America/Anchorage", -540, Rule::NorthAmerica},
    {"America/Halifax", -240, Rule::NorthAmerica},
    {"America/St_Johns", -210, Rule::NorthAmerica},
    {"America/Regina", -360, Rule::Fixed},
    {"America/Puerto_Rico", -240, Rule::Fixed},
    {"Pacific/Honolulu", -600, Rule::Fixed},
    {"US/Eastern", -300, Rule::NorthAmerica},
    {"US/Central", -360, Rule::NorthAmerica},
    {"US/Mountain", -420, Rule::NorthAmerica},
    {"US/Pacific", -480, Rule::NorthAmerica},
    {"US/Alaska", -540, Rule::NorthAmerica},
    {"US/Hawaii", -600, Rule::Fixed},
    {"US/Arizona", -420, Rule::Fixed},
    {"America/Kentucky/Louisville", -300, Rule::NorthAmerica},
    {"America/Louisville", -300, Rule::NorthAmerica},
    {"America/Indianapolis", -300, Rule::NorthAmerica},
    {"America/Nassau", -300, Rule::NorthAmerica},
    {"America/Menominee", -360, Rule::NorthAmerica},
    {"America/Juneau", -540, Rule::NorthAmerica},
    {"America/Moncton", -240, Rule::NorthAmerica},
    {"Atlantic/Bermuda", -240, Rule::NorthAmerica},
    {"Canada/Eastern", -300, Rule::NorthAmerica},
    {"Canada/Central", -360, Rule::NorthAmerica},
    {"Canada/Mountain", -420, Rule::NorthAmerica},
    {"Canada/Pacific", -480, Rule::NorthAmerica},
    {"EST5EDT", -300, Rule::NorthAmerica},
    {"CST6CDT", -360, Rule::NorthAmerica},
    {"MST7MDT", -420, Rule::NorthAmerica},
    {"PST8PDT", -480, Rule::NorthAmerica},
    {"America/Panama", -300, Rule::Fixed},
    {"America/Jamaica", -300, Rule::Fixed},
    {"America/Costa_Rica", -360, Rule::Fixed},
    {"America/Guatemala", -360, Rule::Fixed},
    // Latin America (no daylight saving now)
    {"America/Mexico_City", -360, Rule::Fixed},
    {"America/Bogota", -300, Rule::Fixed},
    {"America/Lima", -300, Rule::Fixed},
    {"America/Caracas", -240, Rule::Fixed},
    {"America/Sao_Paulo", -180, Rule::Fixed},
    {"America/Argentina/Buenos_Aires", -180, Rule::Fixed},
    {"America/Buenos_Aires", -180, Rule::Fixed},
    // Europe
    {"Europe/London", 0, Rule::Europe},
    {"Europe/Dublin", 0, Rule::Europe},
    {"Europe/Lisbon", 0, Rule::Europe},
    {"Atlantic/Reykjavik", 0, Rule::Fixed},
    {"Europe/Paris", 60, Rule::Europe},
    {"Europe/Berlin", 60, Rule::Europe},
    {"Europe/Madrid", 60, Rule::Europe},
    {"Europe/Rome", 60, Rule::Europe},
    {"Europe/Amsterdam", 60, Rule::Europe},
    {"Europe/Brussels", 60, Rule::Europe},
    {"Europe/Luxembourg", 60, Rule::Europe},
    {"Europe/Vienna", 60, Rule::Europe},
    {"Europe/Zurich", 60, Rule::Europe},
    {"Europe/Stockholm", 60, Rule::Europe},
    {"Europe/Oslo", 60, Rule::Europe},
    {"Europe/Copenhagen", 60, Rule::Europe},
    {"Europe/Warsaw", 60, Rule::Europe},
    {"Europe/Prague", 60, Rule::Europe},
    {"Europe/Budapest", 60, Rule::Europe},
    {"Europe/Belgrade", 60, Rule::Europe},
    {"Europe/Zagreb", 60, Rule::Europe},
    {"Europe/Helsinki", 120, Rule::Europe},
    {"Europe/Athens", 120, Rule::Europe},
    {"Europe/Bucharest", 120, Rule::Europe},
    {"Europe/Sofia", 120, Rule::Europe},
    {"Europe/Riga", 120, Rule::Europe},
    {"Europe/Vilnius", 120, Rule::Europe},
    {"Europe/Tallinn", 120, Rule::Europe},
    {"Europe/Kyiv", 120, Rule::Europe},
    {"Europe/Kiev", 120, Rule::Europe},
    {"Europe/Istanbul", 180, Rule::Fixed},
    {"Europe/Moscow", 180, Rule::Fixed},
    // Africa and Asia (no daylight saving)
    {"Africa/Lagos", 60, Rule::Fixed},
    {"Africa/Johannesburg", 120, Rule::Fixed},
    {"Africa/Nairobi", 180, Rule::Fixed},
    {"Asia/Riyadh", 180, Rule::Fixed},
    {"Asia/Tehran", 210, Rule::Fixed},
    {"Asia/Dubai", 240, Rule::Fixed},
    {"Asia/Karachi", 300, Rule::Fixed},
    {"Asia/Kolkata", 330, Rule::Fixed},
    {"Asia/Calcutta", 330, Rule::Fixed},
    {"Asia/Kathmandu", 345, Rule::Fixed},
    {"Asia/Dhaka", 360, Rule::Fixed},
    {"Asia/Bangkok", 420, Rule::Fixed},
    {"Asia/Jakarta", 420, Rule::Fixed},
    {"Asia/Ho_Chi_Minh", 420, Rule::Fixed},
    {"Asia/Singapore", 480, Rule::Fixed},
    {"Asia/Kuala_Lumpur", 480, Rule::Fixed},
    {"Asia/Hong_Kong", 480, Rule::Fixed},
    {"Asia/Shanghai", 480, Rule::Fixed},
    {"Asia/Taipei", 480, Rule::Fixed},
    {"Asia/Manila", 480, Rule::Fixed},
    {"Asia/Seoul", 540, Rule::Fixed},
    {"Asia/Tokyo", 540, Rule::Fixed},
    // Australia and the Pacific
    {"Australia/Perth", 480, Rule::Fixed},
    {"Australia/Darwin", 570, Rule::Fixed},
    {"Australia/Brisbane", 600, Rule::Fixed},
    {"Australia/Adelaide", 570, Rule::Australia},
    {"Australia/Sydney", 600, Rule::Australia},
    {"Australia/Melbourne", 600, Rule::Australia},
    {"Australia/Canberra", 600, Rule::Australia},
    {"Australia/Hobart", 600, Rule::Australia},
    {"Pacific/Auckland", 720, Rule::NewZealand},
    // Windows names
    {"Eastern Standard Time", -300, Rule::NorthAmerica},
    {"Central Standard Time", -360, Rule::NorthAmerica},
    {"Mountain Standard Time", -420, Rule::NorthAmerica},
    {"US Mountain Standard Time", -420, Rule::Fixed},
    {"Pacific Standard Time", -480, Rule::NorthAmerica},
    {"Alaskan Standard Time", -540, Rule::NorthAmerica},
    {"Hawaiian Standard Time", -600, Rule::Fixed},
    {"Atlantic Standard Time", -240, Rule::NorthAmerica},
    {"GMT Standard Time", 0, Rule::Europe},
    {"Greenwich Standard Time", 0, Rule::Fixed},
    {"W. Europe Standard Time", 60, Rule::Europe},
    {"Romance Standard Time", 60, Rule::Europe},
    {"Central Europe Standard Time", 60, Rule::Europe},
    {"Central European Standard Time", 60, Rule::Europe},
    {"E. Europe Standard Time", 120, Rule::Europe},
    {"FLE Standard Time", 120, Rule::Europe},
    {"GTB Standard Time", 120, Rule::Europe},
    {"India Standard Time", 330, Rule::Fixed},
    {"China Standard Time", 480, Rule::Fixed},
    {"Singapore Standard Time", 480, Rule::Fixed},
    {"Tokyo Standard Time", 540, Rule::Fixed},
    {"AUS Eastern Standard Time", 600, Rule::Australia},
    {"New Zealand Standard Time", 720, Rule::NewZealand},
    {"Eastern Time", -300, Rule::NorthAmerica},
    {"Central Time", -360, Rule::NorthAmerica},
    {"Mountain Time", -420, Rule::NorthAmerica},
    {"Pacific Time", -480, Rule::NorthAmerica},
    {"US Eastern Standard Time", -300, Rule::NorthAmerica},
    {"Canada Central Standard Time", -360, Rule::Fixed},
    {"Central America Standard Time", -360, Rule::Fixed},
    {"SA Pacific Standard Time", -300, Rule::Fixed},
    {"Newfoundland Standard Time", -210, Rule::NorthAmerica},
    {"E. South America Standard Time", -180, Rule::Fixed},
    {"Argentina Standard Time", -180, Rule::Fixed},
    {"UTC-08", -480, Rule::Fixed},
    {"Central European Time", 60, Rule::Europe},
    {"South Africa Standard Time", 120, Rule::Fixed},
    {"Russian Standard Time", 180, Rule::Fixed},
    {"Turkey Standard Time", 180, Rule::Fixed},
    {"Arab Standard Time", 180, Rule::Fixed},
    {"Arabian Standard Time", 240, Rule::Fixed},
    {"Pakistan Standard Time", 300, Rule::Fixed},
    {"SE Asia Standard Time", 420, Rule::Fixed},
    {"Taipei Standard Time", 480, Rule::Fixed},
    {"W. Australia Standard Time", 480, Rule::Fixed},
    {"Korea Standard Time", 540, Rule::Fixed},
    {"E. Australia Standard Time", 600, Rule::Fixed},
    {"Cen. Australia Standard Time", 570, Rule::Australia},
    {"Tasmania Standard Time", 600, Rule::Australia},
    // The names Outlook shows ("(UTC-05:00) Eastern Time (US & Canada)"), looked up without the offset in front.
    {"Eastern Time (US & Canada)", -300, Rule::NorthAmerica},
    {"Central Time (US & Canada)", -360, Rule::NorthAmerica},
    {"Mountain Time (US & Canada)", -420, Rule::NorthAmerica},
    {"Pacific Time (US & Canada)", -480, Rule::NorthAmerica},
    {"Atlantic Time (Canada)", -240, Rule::NorthAmerica},
    {"Alaska", -540, Rule::NorthAmerica},
    {"Hawaii", -600, Rule::Fixed},
    {"Arizona", -420, Rule::Fixed},
    {"Indiana (East)", -300, Rule::NorthAmerica},
    {"Newfoundland", -210, Rule::NorthAmerica},
    {"Saskatchewan", -360, Rule::Fixed},
    {"Coordinated Universal Time", 0, Rule::Fixed},
    {"Dublin, Edinburgh, Lisbon, London", 0, Rule::Europe},
    {"Greenwich Mean Time : Dublin, Edinburgh, Lisbon, London", 0, Rule::Europe},
    {"Amsterdam, Berlin, Bern, Rome, Stockholm, Vienna", 60, Rule::Europe},
    {"Brussels, Copenhagen, Madrid, Paris", 60, Rule::Europe},
    {"Belgrade, Bratislava, Budapest, Ljubljana, Prague", 60, Rule::Europe},
    {"Sarajevo, Skopje, Warsaw, Zagreb", 60, Rule::Europe},
    {"Helsinki, Kyiv, Riga, Sofia, Tallinn, Vilnius", 120, Rule::Europe},
    {"Athens, Bucharest", 120, Rule::Europe},
    {"Chennai, Kolkata, Mumbai, New Delhi", 330, Rule::Fixed},
    {"Beijing, Chongqing, Hong Kong, Urumqi", 480, Rule::Fixed},
    {"Kuala Lumpur, Singapore", 480, Rule::Fixed},
    {"Osaka, Sapporo, Tokyo", 540, Rule::Fixed},
    {"Canberra, Melbourne, Sydney", 600, Rule::Australia},
    {"Auckland, Wellington", 720, Rule::NewZealand},
};

// A zone that is an offset and nothing else: "UTC-05:00", "GMT+0530", "UTC+2", "Etc/GMT+5" (which means UTC-5),
// "-0500", "+05:30". False for anything else.
bool fixedOffsetName(const char* tzid, int32_t& seconds) {
  const char* p = tzid;
  bool inverted = false;
  if (strncasecmp(p, "Etc/GMT", 7) == 0) {
    p += 7;
    inverted = true;
  } else if (strncasecmp(p, "UTC", 3) == 0 || strncasecmp(p, "GMT", 3) == 0) {
    p += 3;
  }
  if (*p != '+' && *p != '-') return false;
  const bool minus = *p++ == '-';
  int digits = 0;
  int value = 0;
  int minutes = -1;
  for (; *p; ++p) {
    if (*p == ':' && minutes < 0 && digits >= 1 && digits <= 2) {
      minutes = 0;
      const char* m = p + 1;
      if (!isdigit(static_cast<unsigned char>(m[0])) || !isdigit(static_cast<unsigned char>(m[1])) || m[2]) return false;
      minutes = (m[0] - '0') * 10 + (m[1] - '0');
      break;
    }
    if (!isdigit(static_cast<unsigned char>(*p)) || digits >= 4) return false;
    value = value * 10 + (*p - '0');
    ++digits;
  }
  if (digits == 0 || digits == 3) return false;
  int hours = value;
  if (digits == 4) {
    if (minutes >= 0) return false;
    hours = value / 100;
    minutes = value % 100;
  }
  if (minutes < 0) minutes = 0;
  if (hours > 14 || minutes > 59) return false;
  seconds = (hours * 3600 + minutes * 60) * (minus != inverted ? -1 : 1);
  return true;
}

bool sameName(const char* a, const char* b) {
  while (*a && *b) {
    if (tolower(static_cast<unsigned char>(*a)) != tolower(static_cast<unsigned char>(*b))) return false;
    ++a;
    ++b;
  }
  return *a == *b;
}

const Builtin* findBuiltin(const char* tzid) {
  for (const Builtin& b : kBuiltins) {
    if (sameName(tzid, b.name)) return &b;
  }
  return nullptr;
}

Observance yearlyChange(const int32_t from, const int32_t to, const int firstYear, const int month, const int ordinal,
                        const int weekday, const int32_t secondOfDayFrom) {
  Observance o;
  o.offsetFrom = from;
  o.offsetTo = to;
  o.first = static_cast<int64_t>(daysFromCivil(firstYear, 1, 1)) * kDay + secondOfDayFrom;
  o.yearly = true;
  o.month = static_cast<int8_t>(month);
  o.ordinal = static_cast<int8_t>(ordinal);
  o.weekday = static_cast<int8_t>(weekday);
  return o;
}

}  // namespace

int32_t zoneOffsetForWall(const Zone& zone, const int64_t wall) { return offsetAt(zone, wall, false); }
int32_t zoneOffsetForUtc(const Zone& zone, const int64_t utc) { return offsetAt(zone, utc, true); }

bool builtinZone(const char* tzid, Zone& out) {
  if (!tzid) return false;
  // As written in a feed it may be quoted or padded.
  char name[80];
  {
    const char* from = tzid;
    while (*from == ' ' || *from == '"') ++from;
    size_t n = strlen(from);
    while (n > 0 && (from[n - 1] == ' ' || from[n - 1] == '"')) --n;
    if (n == 0 || n >= sizeof(name)) return false;
    memcpy(name, from, n);
    name[n] = '\0';
  }
  const Builtin* b = findBuiltin(name);
  // "/vendor/version/Area/City": try the name from each '/' on.
  for (const char* p = strchr(name, '/'); !b && p; p = strchr(p + 1, '/')) b = findBuiltin(p + 1);
  // "(UTC-05:00) Eastern Time (US & Canada)": the name after the offset. The offset alone does not say when the
  // clocks change, so a name that is not known stays unknown.
  if (!b && name[0] == '(') {
    const char* close = strchr(name, ')');
    if (close && close[1] == ' ') b = findBuiltin(close + 2);
  }
  int32_t fixed = 0;
  const bool isFixed = !b && fixedOffsetName(name, fixed);
  if (!b && !isFixed) return false;
  out = Zone{};
  snprintf(out.id, sizeof(out.id), "%s", tzid);
  if (isFixed) {
    Observance only;
    only.offsetFrom = only.offsetTo = fixed;
    only.first = static_cast<int64_t>(daysFromCivil(1970, 1, 1)) * kDay;
    out.add(only);
    return true;
  }
  const int32_t standard = b->standardMinutes * 60;
  const int32_t daylight = standard + 3600;
  constexpr int kSunday = 6;
  // One fixed observance sets the offset for all time (first = long ago).
  Observance base;
  base.offsetFrom = standard;
  base.offsetTo = standard;
  base.first = static_cast<int64_t>(daysFromCivil(1970, 1, 1)) * kDay;
  out.add(base);
  switch (b->rule) {
    case Rule::Fixed:
      break;
    case Rule::NorthAmerica:  // second Sunday of March 02:00 to first Sunday of November 02:00
      out.add(yearlyChange(standard, daylight, 2007, 3, 2, kSunday, 2 * 3600));
      out.add(yearlyChange(daylight, standard, 2007, 11, 1, kSunday, 2 * 3600));
      break;
    case Rule::Europe:  // last Sunday of March to last Sunday of October, both at 01:00 UTC
      out.add(yearlyChange(standard, daylight, 1996, 3, -1, kSunday, 3600 + standard));
      out.add(yearlyChange(daylight, standard, 1996, 10, -1, kSunday, 3600 + daylight));
      break;
    case Rule::Australia:  // first Sunday of October 02:00 to first Sunday of April 03:00
      out.add(yearlyChange(standard, daylight, 2008, 10, 1, kSunday, 2 * 3600));
      out.add(yearlyChange(daylight, standard, 2008, 4, 1, kSunday, 3 * 3600));
      break;
    case Rule::NewZealand:  // last Sunday of September 02:00 to first Sunday of April 03:00
      out.add(yearlyChange(standard, daylight, 2008, 9, -1, kSunday, 2 * 3600));
      out.add(yearlyChange(daylight, standard, 2008, 4, 1, kSunday, 3 * 3600));
      break;
  }
  return true;
}

}  // namespace cal
