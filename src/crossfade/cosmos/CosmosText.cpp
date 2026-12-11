#include "CosmosText.h"

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO || defined(CF_HOST_TEST)

#include <cinttypes>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "CosmosStations.h"

namespace cf::cosmos::text {

namespace {

using ::cosmos::transit::System;

void copyField(char* out, const size_t cap, const char* value, const size_t length) {
  if (cap == 0) return;
  const size_t n = length < cap - 1 ? length : cap - 1;
  memcpy(out, value, n);
  out[n] = '\0';
}

bool parseLong(const char* value, long& out) {
  if (!*value) return false;
  char* end = nullptr;
  out = strtol(value, &end, 10);
  return end && *end == '\0';
}

// What a stop's lines said of its system: its key (5m), or the number an older build wrote.
struct StopSystem {
  bool keyed = false;
  long number = -1;
};

// One key=value into a stop.
bool applyStop(Stop& stop, StopSystem& system, const char* field, const char* value) {
  long n = 0;
  const auto text = [&](char* out, const size_t cap) {
    snprintf(out, cap, "%s", value);
    return true;
  };
  if (strcmp(field, "sys") == 0) {
    const auto* info = ::cosmos::transit::findSystem(value);
    stop.system = info ? info->system : System::None;
    system.keyed = true;
    return true;
  }
  if (strcmp(field, "system") == 0) {
    if (!parseLong(value, n)) return false;
    system.number = n;
    return true;
  }
  if (strcmp(field, "id") == 0) return text(stop.id, sizeof(stop.id));
  if (strcmp(field, "name") == 0) return text(stop.name, sizeof(stop.name));
  if (strcmp(field, "line") == 0) return text(stop.line, sizeof(stop.line));
  if (strcmp(field, "lineName") == 0) return text(stop.lineName, sizeof(stop.lineName));
  if (strcmp(field, "mark") == 0) return text(stop.mark, sizeof(stop.mark));
  if (strcmp(field, "feed") == 0) return text(stop.feed, sizeof(stop.feed));
  if (strcmp(field, "direction") == 0) return text(stop.direction, sizeof(stop.direction));
  if (strcmp(field, "towards") == 0) return text(stop.towards, sizeof(stop.towards));
  if (strcmp(field, "match") == 0) return text(stop.match, sizeof(stop.match));
  if (strcmp(field, "ends") == 0) return text(stop.ends, sizeof(stop.ends));
  if (strcmp(field, "other") == 0) return text(stop.otherDirection, sizeof(stop.otherDirection));
  if (strcmp(field, "otherTowards") == 0) return text(stop.otherTowards, sizeof(stop.otherTowards));
  if (strcmp(field, "otherMatch") == 0) return text(stop.otherMatch, sizeof(stop.otherMatch));
  if (strcmp(field, "otherEnds") == 0) return text(stop.otherEnds, sizeof(stop.otherEnds));
  return false;
}

bool apply(Settings& s, StopSystem systems[kStops], const char* key, const char* value) {
  long n = 0;
  if (strcmp(key, "location") == 0) {
    snprintf(s.location, sizeof(s.location), "%s", value);
    return true;
  }
  if (strcmp(key, "units") == 0) {
    s.units = value[0] == 'C' || value[0] == 'c' ? 'C' : 'F';
    return true;
  }
  if (strncmp(key, "stop.", 5) == 0) return applyStop(s.stops[0], systems[0], key + 5, value);
  if (strncmp(key, "second.", 7) == 0) return applyStop(s.stops[1], systems[1], key + 7, value);
  if (strncmp(key, "birth.", 6) == 0) {
    const char* field = key + 6;
    auto& b = s.birth;
    if (strcmp(field, "city") == 0) {
      snprintf(b.city, sizeof(b.city), "%s", value);
      return true;
    }
    if (!parseLong(value, n)) return false;
    if (strcmp(field, "year") == 0) {
      b.year = n >= 1800 && n <= 2200 ? static_cast<uint16_t>(n) : 0;
    } else if (strcmp(field, "month") == 0) {
      b.month = n >= 1 && n <= 12 ? static_cast<uint8_t>(n) : 0;
    } else if (strcmp(field, "day") == 0) {
      b.day = n >= 1 && n <= 31 ? static_cast<uint8_t>(n) : 0;
    } else if (strcmp(field, "hour") == 0) {
      b.hour = n >= 0 && n <= 23 ? static_cast<int8_t>(n) : -1;
    } else if (strcmp(field, "minute") == 0) {
      b.minute = n >= 0 && n <= 59 ? static_cast<uint8_t>(n) : 0;
    } else {
      return false;
    }
    return true;
  }
  return false;
}

bool isBlank(const char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

// Appends printf output; false once it no longer fits.
bool append(char* out, const size_t cap, size_t& at, const char* format, ...) __attribute__((format(printf, 4, 5)));
bool append(char* out, const size_t cap, size_t& at, const char* format, ...) {
  if (at >= cap) return false;
  va_list args;
  va_start(args, format);
  const int n = vsnprintf(out + at, cap - at, format, args);
  va_end(args);
  if (n < 0 || static_cast<size_t>(n) >= cap - at) {
    at = cap;
    return false;
  }
  at += static_cast<size_t>(n);
  return true;
}

// A value as written: no line breaks (a typed city or name cannot hold one, but a hand-edited file might).
void oneLine(const char* in, char* out, const size_t cap) {
  size_t n = 0;
  for (; *in && n + 1 < cap; ++in) out[n++] = (*in == '\n' || *in == '\r') ? ' ' : *in;
  out[n] = '\0';
}

}  // namespace

int parseSettings(const char* text, const size_t length, Settings& out) {
  int read = 0;
  size_t at = 0;
  char line[256];
  StopSystem systems[kStops];
  while (at < length) {
    size_t end = at;
    while (end < length && text[end] != '\n') ++end;
    copyField(line, sizeof(line), text + at, end - at);
    at = end + 1;
    size_t n = strlen(line);
    while (n > 0 && isBlank(line[n - 1])) line[--n] = '\0';
    char* eq = strchr(line, '=');
    if (!eq || line[0] == '#') continue;
    *eq = '\0';
    char* key = line;
    while (isBlank(*key)) ++key;
    char* keyEnd = eq;
    while (keyEnd > key && isBlank(keyEnd[-1])) *--keyEnd = '\0';
    const char* value = eq + 1;
    if (apply(out, systems, key, value)) ++read;
  }
  for (int i = 0; i < kStops; ++i) {
    Stop& stop = out.stops[i];
    // A file from before 5m names the system by number: 1 the NYC subway, 3 London (2 was WriteInk's NYC bus,
    // which CrossFade leaves out: such a stop reads as none).
    if (!systems[i].keyed && systems[i].number >= 0) {
      stop.system = systems[i].number == 1 ? System::NycSubway : systems[i].number == 3 ? System::London : System::None;
    }
    stations::upgrade(stop);
  }
  return read;
}

size_t formatSettings(const Settings& s, char* out, const size_t cap) {
  size_t at = 0;
  char value[176];
  bool ok = true;
  oneLine(s.location, value, sizeof(value));
  ok = ok && append(out, cap, at, "location=%s\nunits=%c\n", value, s.units == 'C' ? 'C' : 'F');
  const char* prefixes[kStops] = {"stop", "second"};
  for (int i = 0; i < kStops; ++i) {
    const Stop& st = s.stops[i];
    const char* p = prefixes[i];
    const auto* info = ::cosmos::transit::findSystem(st.system);
    ok = ok && append(out, cap, at, "%s.sys=%s\n", p, info ? info->key : "");
    // The number an older build reads: the two systems it knows.
    const unsigned legacy = st.system == System::NycSubway || st.system == System::London ? static_cast<unsigned>(st.system) : 0;
    ok = ok && append(out, cap, at, "%s.system=%u\n", p, legacy);
    const struct {
      const char* key;
      const char* text;
    } fields[] = {{"id", st.id},
                  {"name", st.name},
                  {"line", st.line},
                  {"direction", st.direction},
                  {"towards", st.towards},
                  {"lineName", st.lineName},
                  {"mark", st.mark},
                  {"feed", st.feed},
                  {"match", st.match},
                  {"ends", st.ends},
                  {"other", st.otherDirection},
                  {"otherTowards", st.otherTowards},
                  {"otherMatch", st.otherMatch},
                  {"otherEnds", st.otherEnds}};
    for (const auto& f : fields) {
      oneLine(f.text, value, sizeof(value));
      ok = ok && append(out, cap, at, "%s.%s=%s\n", p, f.key, value);
    }
  }
  const auto& b = s.birth;
  ok = ok && append(out, cap, at, "birth.year=%u\nbirth.month=%u\nbirth.day=%u\nbirth.hour=%d\nbirth.minute=%u\n",
                    b.year, b.month, b.day, b.hour, b.minute);
  oneLine(b.city, value, sizeof(value));
  ok = ok && append(out, cap, at, "birth.city=%s\n", value);
  return ok ? at : 0;
}

bool keyFromFile(const char* text, const size_t length, char* out, const size_t cap) {
  if (cap == 0) return false;
  out[0] = '\0';
  size_t from = 0;
  // A UTF-8 byte order mark from a desktop editor.
  if (length >= 3 && static_cast<unsigned char>(text[0]) == 0xEF && static_cast<unsigned char>(text[1]) == 0xBB &&
      static_cast<unsigned char>(text[2]) == 0xBF) {
    from = 3;
  }
  size_t end = from;
  while (end < length && text[end] != '\n') ++end;
  while (from < end && isBlank(text[from])) ++from;
  while (end > from && isBlank(text[end - 1])) --end;
  if (end == from || end - from >= cap) return false;
  memcpy(out, text + from, end - from);
  out[end - from] = '\0';
  return true;
}

bool cleanKey(const char* typed, char* out, const size_t cap) {
  if (cap == 0) return false;
  size_t n = 0;
  for (const char* p = typed ? typed : ""; *p; ++p) {
    if (isBlank(*p)) continue;
    if (n + 1 >= cap) {
      out[0] = '\0';
      return false;
    }
    out[n++] = *p;
  }
  out[n] = '\0';
  return n > 0;
}

void birthKey(const ::cosmos::horoscope::Birth& b, char* out, const size_t cap) {
  if (b.hour >= 0) {
    snprintf(out, cap, "%04u-%02u-%02u %02d:%02u %s", b.year, b.month, b.day, b.hour, b.minute, b.city);
  } else {
    snprintf(out, cap, "%04u-%02u-%02u --:-- %s", b.year, b.month, b.day, b.city);
  }
}

void stopKey(const Stop& stop, char* out, const size_t cap) {
  char full[160];
  const int n = snprintf(full, sizeof(full), "%u|%s|%s|%s", static_cast<unsigned>(stop.system), stop.id, stop.line,
                         stop.direction);
  if (n >= 0 && static_cast<size_t>(n) < cap) {
    snprintf(out, cap, "%s", full);
    return;
  }
  // Too long for the cache's field: the system and a hash (FNV-1a) of the whole.
  uint32_t hash = 2166136261u;
  for (const char* p = full; *p; ++p) hash = (hash ^ static_cast<unsigned char>(*p)) * 16777619u;
  snprintf(out, cap, "%u|#%08x", static_cast<unsigned>(stop.system), static_cast<unsigned>(hash));
}

int32_t dayNumber(const int64_t localSeconds) {
  return static_cast<int32_t>(localSeconds >= 0 ? localSeconds / 86400 : (localSeconds - 86399) / 86400);
}

void civilFromDays(const int32_t days, int& year, int& month, int& day) {
  // H. Hinnant's civil_from_days.
  const int64_t z = static_cast<int64_t>(days) + 719468;
  const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
  const unsigned doe = static_cast<unsigned>(z - era * 146097);
  const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const unsigned mp = (5 * doy + 2) / 153;
  day = static_cast<int>(doy - (153 * mp + 2) / 5 + 1);
  month = static_cast<int>(mp < 10 ? mp + 3 : mp - 9);
  year = static_cast<int>(yoe + era * 400 + (month <= 2 ? 1 : 0));
}

void isoDate(const int32_t days, char* out, const size_t cap) {
  int y = 0, m = 0, d = 0;
  civilFromDays(days, y, m, d);
  snprintf(out, cap, "%04d-%02d-%02d", y, m, d);
}

int weekday(const int32_t days) { return static_cast<int>(((days % 7) + 11) % 7); }

}  // namespace cf::cosmos::text

#endif  // CROSSFADE_AUDIO || CF_HOST_TEST
