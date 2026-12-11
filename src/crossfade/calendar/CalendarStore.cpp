#include "CalendarStore.h"

#if CROSSFADE_AUDIO

#include <Arduino.h>
#include <CalTime.h>
#include <HalClock.h>
#include <HalStorage.h>
#include <I18n.h>
#include <Logging.h>
#include <TrustedTime.h>
#include <esp_heap_caps.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <mutex>
#include <new>
#include <string>

#include <CalZones.h>

#include "CrossPointSettings.h"
#include "crossfade/cosmos/CosmosStore.h"
#include "crossfade/ui/CfDates.h"
#include "util/Timezones.h"

namespace cf::calendar {

namespace {

// The subscriptions file, and where else it is taken from when it is not there (a FAT card does not tell upper
// from lower case; the spellings are for a card that does).
constexpr const char* kSubscriptionsPath = "/data/calendars.txt";
constexpr const char* kSubscriptionsPaths[] = {"/data/calendars.txt", "/data/Calendars.txt", "/Data/calendars.txt",
                                               "/calendars.txt", "/Calendars.txt"};
// Files that were probably meant to be it: reported, not read.
constexpr const char* kNearMisses[] = {"/data/calendars.txt.rtf", "/data/calendars.txt.txt", "/data/calendars.rtf",
                                       "/data/calendars.rtfd",    "/data/calendar.txt",      "/calendars.txt.rtf",
                                       "/calendars.txt.txt",      "/calendars.rtf"};
constexpr const char* kStatusPath = "/.crosspoint/crossfade/calendar-status.txt";
constexpr const char* kDir = "/.crosspoint/crossfade";
constexpr const char* kSettingsPath = "/.crosspoint/crossfade/calendar.txt";
constexpr const char* kEventsPath = "/.crosspoint/crossfade/calendar.bin";
constexpr size_t kSubscriptionsMax = 8192;
constexpr size_t kSettingsMax = 4096;
constexpr int kLearnedMax = 12;

// calendar.bin: this header, then `count` cal::Occurrence. Another layout (version, or the struct's size) is ignored.
constexpr uint32_t kMagic = 0x4C434643;  // "CFCL"
constexpr uint16_t kVersion = 1;
struct FileHeader {
  uint32_t magic;
  uint16_t version;
  uint16_t recordSize;
  uint32_t count;
  uint32_t unknownZoneTimes;
  int64_t fetchedAt;                    // device wall seconds
  uint32_t calendarIds[kMaxCalendars];  // Occurrence::calendar indexes these (0 = unused)
  char calendarNames[kMaxCalendars][24];
};

struct Learned {
  uint32_t id;
  char name[24];
};

// How a calendar came out of the last update, by its id.
struct Status {
  uint32_t id = 0;
  CalendarState state = CalendarState::NotFetched;
  uint16_t events = 0;
};

struct State {
  // Subscriptions and settings.
  cal::Subscription subs[kMaxCalendars];
  int subCount = 0;
  FileStatus file;
  char fileText[72] = {};
  Status status[kMaxCalendars] = {};
  int days = 30;
  uint32_t offIds[kMaxCalendars * 2] = {};  // calendars switched off (kept for ones not in the file just now)
  int offCount = 0;
  Learned learned[kLearnedMax] = {};
  int learnedCount = 0;
  // The saved events.
  FileHeader head = {};
  cal::Occurrence items[kMaxEvents];
  int count = 0;
  // Text handed out by pointer.
  char lastUpdate[40] = {};
  char lastUpdateTime[16] = {};
  char result[96] = {};
  char failedName[24] = {};
};

State* g_state = nullptr;  // PSRAM; read and written under g_lock once g_loaded
std::mutex g_lock;
std::atomic<bool> g_loaded{false};
std::atomic<uint32_t> g_version{0};
std::atomic<bool> g_fetching{false};
std::atomic<uint8_t> g_lastResult{static_cast<uint8_t>(FetchResult::Ok)};

void bump() {
  uint32_t v = g_version.load() + 1;
  if (v == 0) v = 1;
  g_version.store(v);
}

int64_t wallFromTm(const struct tm& t) {
  return static_cast<int64_t>(cal::daysFromCivil(t.tm_year + 1900, t.tm_mon + 1, t.tm_mday)) * cal::kDay +
         t.tm_hour * 3600 + t.tm_min * 60 + t.tm_sec;
}

DateTime dateTimeOf(const int64_t wall) {
  DateTime out;
  int y, m, d;
  const int32_t day = cal::dayOf(wall);
  cal::civilFromDays(day, y, m, d);
  const int32_t second = cal::secondOfDay(wall);
  out.year = static_cast<int16_t>(y);
  out.month = static_cast<uint8_t>(m);
  out.day = static_cast<uint8_t>(d);
  out.hour = static_cast<uint8_t>(second / 3600);
  out.minute = static_cast<uint8_t>(second % 3600 / 60);
  out.weekday = static_cast<uint8_t>(cal::weekdayOf(day));
  return out;
}

int validDays(const int days) { return days == 7 || days == 14 || days == 60 ? days : 30; }

// --- Under g_lock ---------------------------------------------------------------------------------------------

bool isOff(const State& s, const uint32_t id) {
  for (int i = 0; i < s.offCount; ++i) {
    if (s.offIds[i] == id) return true;
  }
  return false;
}

int subIndexOf(const State& s, const uint32_t id) {
  for (int i = 0; i < s.subCount; ++i) {
    if (s.subs[i].id == id) return i;
  }
  return -1;
}

// The name shown for subscription i: the file's, else the feed's own (learned at a fetch), else "Calendar N".
void displayName(const State& s, const int i, char* out, const size_t cap) {
  if (s.subs[i].name[0]) {
    snprintf(out, cap, "%s", s.subs[i].name);
    return;
  }
  for (int k = 0; k < s.learnedCount; ++k) {
    if (s.learned[k].id == s.subs[i].id && s.learned[k].name[0]) {
      snprintf(out, cap, "%s", s.learned[k].name);
      return;
    }
  }
  snprintf(out, cap, tr(STR_CAL_CALENDAR_N), i + 1);
}

// The saved calendars that are shown, as bits by Occurrence::calendar: still subscribed, and switched on.
uint32_t shownMask(const State& s) {
  uint32_t mask = 0;
  for (int i = 0; i < kMaxCalendars; ++i) {
    const uint32_t id = s.head.calendarIds[i];
    if (id != 0 && !isOff(s, id) && subIndexOf(s, id) >= 0) mask |= 1u << i;
  }
  return mask;
}

void fillEvent(const State& s, const cal::Occurrence& o, const int sub, Event& out) {
  out = Event{};
  snprintf(out.title, sizeof(out.title), "%s", o.title);
  snprintf(out.location, sizeof(out.location), "%s", o.location);
  displayName(s, sub, out.calendar, sizeof(out.calendar));
  out.start = dateTimeOf(o.start);
  out.end = dateTimeOf(o.end);
  out.allDay = o.allDay();
  out.wholeDay = out.allDay;
}

// --- Files (main task) ----------------------------------------------------------------------------------------

// Reads the subscriptions file into `subs` and says in the log what it found, line by line: line numbers, names and
// hosts only (the rest of an address is a private key). Returns the count.
int readSubscriptionsFile(cal::Subscription* subs, FileStatus& status) {
  status = FileStatus{};
  const char* path = nullptr;
  for (const char* candidate : kSubscriptionsPaths) {
    if (Storage.exists(candidate)) {
      path = candidate;
      break;
    }
  }
  if (!path) {
    status.state = FileState::Missing;
    for (const char* near : kNearMisses) {
      if (!Storage.exists(near)) continue;
      const char* slash = strrchr(near, '/');
      snprintf(status.nearMiss, sizeof(status.nearMiss), "%s", slash ? slash + 1 : near);
      LOG_INF("CAL", "no %s; found %s, which is not read (the file must be plain text named calendars.txt)",
              kSubscriptionsPath, near);
      return 0;
    }
    LOG_INF("CAL", "no %s", kSubscriptionsPath);
    return 0;
  }
  if (strcmp(path, kSubscriptionsPath) != 0) LOG_INF("CAL", "no %s: reading %s in its place", kSubscriptionsPath, path);
  std::string text;
  if (!Storage.readFileToString("CAL", path, kSubscriptionsMax, text)) {
    status.state = FileState::Unreadable;
    LOG_ERR("CAL", "calendars.txt: could not be read (empty, or over %u bytes)", static_cast<unsigned>(kSubscriptionsMax));
    return 0;
  }
  auto* tally = new (std::nothrow) cal::SubscriptionTally();
  const int count = cal::parseSubscriptions(text.data(), text.size(), subs, kMaxCalendars, tally);
  const size_t bytes = text.size();
  // The addresses carry private keys: do not leave a copy on the heap.
  std::fill(text.begin(), text.end(), '\0');
  status.state = FileState::Ok;
  status.accepted = count;
  if (!tally) return count;
  if (tally->rtf) {
    status.state = FileState::NotPlainText;
    LOG_ERR("CAL", "calendars.txt is not plain text: it is a rich-text (RTF) document of %u bytes, nothing read",
            static_cast<unsigned>(bytes));
    delete tally;
    return 0;
  }
  status.lines = tally->lines;
  status.linesNotRead = tally->rejected;
  // "calendars.txt: 4 lines, 3 accepted; line 2 (Work, calendar.google.com): accepted; line 3: not an address"
  std::string line = "calendars.txt: " + std::to_string(tally->lines) + " lines, " + std::to_string(tally->accepted) +
                     " accepted";
  for (int i = 0; i < tally->lineCount; ++i) {
    const cal::SubscriptionTally::Line& l = tally->line[i];
    line += "; line " + std::to_string(l.number);
    if (l.name[0] || l.host[0]) {
      line += " (";
      line += l.name;
      if (l.name[0] && l.host[0]) line += ", ";
      line += l.host;
      line += ")";
    }
    line += ": ";
    line += cal::lineResultText(l.result);
  }
  if (tally->lines > tally->lineCount) line += "; and " + std::to_string(tally->lines - tally->lineCount) + " more";
  if (tally->rejected > 0) {
    LOG_ERR("CAL", "%s", line.c_str());
  } else {
    LOG_INF("CAL", "%s", line.c_str());
  }
  delete tally;
  return count;
}

void readSubscriptions(State& s) { s.subCount = readSubscriptionsFile(s.subs, s.file); }

// calendar-status.txt: "result=<n>", "failed=<name>", "cal=<id>,<state>,<events>" per calendar.
void readStatus(State& s) {
  if (!Storage.exists(kStatusPath)) return;
  std::string text;
  if (!Storage.readFileToString("CAL", kStatusPath, 1024, text)) return;
  int n = 0;
  size_t pos = 0;
  while (pos < text.size()) {
    size_t end = text.find('\n', pos);
    if (end == std::string::npos) end = text.size();
    const std::string line = text.substr(pos, end - pos);
    pos = end + 1;
    if (line.rfind("result=", 0) == 0) {
      const int r = atoi(line.c_str() + 7);
      if (r >= 0 && r <= static_cast<int>(FetchResult::Busy)) g_lastResult.store(static_cast<uint8_t>(r));
    } else if (line.rfind("failed=", 0) == 0) {
      snprintf(s.failedName, sizeof(s.failedName), "%s", line.c_str() + 7);
    } else if (line.rfind("cal=", 0) == 0 && n < kMaxCalendars) {
      unsigned id = 0;
      int state = 0;
      int events = 0;
      if (sscanf(line.c_str() + 4, "%x,%d,%d", &id, &state, &events) == 3 && id != 0 && state >= 0 &&
          state <= static_cast<int>(CalendarState::NotACalendar)) {
        s.status[n].id = id;
        s.status[n].state = static_cast<CalendarState>(state);
        s.status[n].events = static_cast<uint16_t>(events < 0 ? 0 : events > 65535 ? 65535 : events);
        ++n;
      }
    }
  }
}

void readSettings(State& s) {
  s.days = 30;
  s.offCount = 0;
  s.learnedCount = 0;
  if (!Storage.exists(kSettingsPath)) return;
  std::string text;
  if (!Storage.readFileToString("CAL", kSettingsPath, kSettingsMax, text)) return;
  size_t pos = 0;
  while (pos < text.size()) {
    size_t end = text.find('\n', pos);
    if (end == std::string::npos) end = text.size();
    std::string line = text.substr(pos, end - pos);
    pos = end + 1;
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
    const size_t eq = line.find('=');
    if (eq == std::string::npos) continue;
    const std::string key = line.substr(0, eq);
    const std::string value = line.substr(eq + 1);
    if (key == "days") {
      s.days = validDays(atoi(value.c_str()));
    } else if (key == "off") {
      const uint32_t id = static_cast<uint32_t>(strtoul(value.c_str(), nullptr, 16));
      if (id && s.offCount < static_cast<int>(sizeof(s.offIds) / sizeof(s.offIds[0]))) s.offIds[s.offCount++] = id;
    } else if (key.rfind("name.", 0) == 0) {
      const uint32_t id = static_cast<uint32_t>(strtoul(key.c_str() + 5, nullptr, 16));
      if (id && !value.empty() && s.learnedCount < kLearnedMax) {
        Learned& l = s.learned[s.learnedCount++];
        l.id = id;
        snprintf(l.name, sizeof(l.name), "%s", value.c_str());
      }
    }
  }
}

bool writeAtomic(const char* path, const void* head, const size_t headSize, const void* data, const size_t size) {
  Storage.ensureDirectoryExists(kDir);
  char tmp[64];
  snprintf(tmp, sizeof(tmp), "%s.new", path);
  HalFile file;
  if (!Storage.openFileForWrite("CAL", tmp, file)) return false;
  bool ok = true;
  if (head && headSize) ok = file.write(head, headSize) == headSize;
  if (data && size) ok = ok && file.write(data, size) == size;
  ok = file.close() && ok;
  if (!ok || !Storage.replaceFile(tmp, path)) {
    Storage.remove(tmp);
    LOG_ERR("CAL", "Could not write %s", path);
    return false;
  }
  return true;
}

// The settings as text, from a copy taken under the lock.
bool writeSettings(const int days, const uint32_t* offIds, const int offCount, const Learned* learned,
                   const int learnedCount) {
  std::string text = "days=" + std::to_string(days) + "\n";
  char line[64];
  for (int i = 0; i < offCount; ++i) {
    snprintf(line, sizeof(line), "off=%08x\n", static_cast<unsigned>(offIds[i]));
    text += line;
  }
  for (int i = 0; i < learnedCount; ++i) {
    snprintf(line, sizeof(line), "name.%08x=%s\n", static_cast<unsigned>(learned[i].id), learned[i].name);
    text += line;
  }
  return writeAtomic(kSettingsPath, nullptr, 0, text.data(), text.size());
}

bool saveSettings() {
  int days;
  uint32_t offIds[kMaxCalendars * 2];
  int offCount;
  Learned learned[kLearnedMax];
  int learnedCount;
  {
    std::lock_guard<std::mutex> lock(g_lock);
    days = g_state->days;
    offCount = g_state->offCount;
    memcpy(offIds, g_state->offIds, sizeof(offIds));
    learnedCount = g_state->learnedCount;
    memcpy(learned, g_state->learned, sizeof(learned));
  }
  return writeSettings(days, offIds, offCount, learned, learnedCount);
}

void readEvents(State& s) {
  s.count = 0;
  s.head = FileHeader{};
  HalFile file;
  if (!Storage.exists(kEventsPath) || !Storage.openFileForRead("CAL", kEventsPath, file)) return;
  FileHeader h{};
  bool ok = file.read(&h, sizeof(h)) == static_cast<int>(sizeof(h)) && h.magic == kMagic && h.version == kVersion &&
            h.recordSize == sizeof(cal::Occurrence) && h.count <= static_cast<uint32_t>(kMaxEvents);
  if (ok && h.count) {
    const size_t bytes = h.count * sizeof(cal::Occurrence);
    ok = file.read(s.items, bytes) == static_cast<int>(bytes);
  }
  file.close();
  if (!ok) {
    LOG_INF("CAL", "%s: not this build's format, ignored", kEventsPath);
    return;
  }
  // Text read from a file is not trusted to be terminated.
  for (auto& name : h.calendarNames) name[sizeof(name) - 1] = '\0';
  for (uint32_t i = 0; i < h.count; ++i) {
    s.items[i].title[sizeof(s.items[i].title) - 1] = '\0';
    s.items[i].location[sizeof(s.items[i].location) - 1] = '\0';
  }
  s.head = h;
  s.count = static_cast<int>(h.count);
}

}  // namespace

// --- store ------------------------------------------------------------------------------------------------------

namespace store {

// --- Time on the device, and the calendar's local clock -----------------------------------------------------------
// The truth, in one place:
//  * The RTC chip (HalClock) is read as if it held UTC, and shown through the time zone chosen in System > Clock
//    (timezones::applyToClock sets the C library's TZ; "UTC0" when none was ever chosen). Only a clock sync
//    (HalClock::syncFromNTP: System > Clock > Sync, or the first Wi-Fi join of the old Wi-Fi screen) writes the
//    RTC, and it writes true UTC and sets SETTINGS.clockHasBeenSynced.
//  * A Picco that was never synced that way still carries the time its maker's firmware left in the RTC, which is
//    LOCAL WALL TIME. With no time zone chosen it is shown unshifted, so the clock on the screen is right, but
//    the C library believes the device is in UTC (localtime_r gives an offset of 0).
//  * time(nullptr) is seeded from the RTC at start-up, so on such a device it is local wall time labelled as UTC.
//    A Wi-Fi session starts SNTP (trustedtime::startSync), which sets time() to TRUE UTC without touching the RTC:
//    from then on time() and the RTC differ by the zone's offset, and the saved clock floor makes later starts
//    begin from that true UTC too. So time() changes meaning during a boot and must not be used as "local time".
// The calendar therefore takes "now" from the RTC as the screen's clock shows it, and the offset of an event's
// instant from, in this order:
//   1. the time zone chosen in System > Clock, when it is a real zone (anything but plain UTC): the C library's
//      rule, daylight saving per date;
//   2. the weather place's zone by name (the forecast's "timezone", kept by cosmos), from lib/Calendar's
//      built-in rules: daylight saving per date;
//   3. the weather place's offset at the last forecast, when its zone is not in the built-in table;
//   4. nothing (UTC): no zone chosen and no weather place.
// "Now" is the RTC as it reads, with every source: it is the time the screen's clock shows, so the calendar and the
// clock always agree, and no offset is added to it. (Until 5o the place's offset was added when
// SETTINGS.clockHasBeenSynced was set; that flag can be set on a device whose RTC holds local time, and the
// calendar's "now" was then 5 hours early in New York.) A device whose RTC was synced to UTC with no zone chosen
// shows UTC on its clock and here alike; choosing a zone in System > Clock puts both right.

namespace {

std::mutex g_zoneLock;
cal::Zone g_placeZone;          // the built-in zone for g_placeZoneName
char g_placeZoneName[48] = {};
bool g_placeZoneKnown = false;

}  // namespace

ZoneSource zoneSource(char* name, const size_t cap) {
  if (cap > 0) name[0] = '\0';
  const TimezoneInfo& chosen = timezones::table()[timezones::activeIndex()];
  if (chosen.stdOffsetQ != 0 || strcmp(chosen.posixTz, "UTC0") != 0) {
    snprintf(name, cap, "%s", chosen.name);
    return ZoneSource::Chosen;
  }
  char place[48];
  int32_t offset = 0;
  if (!cosmos::store::placeZone(place, sizeof(place), offset)) return ZoneSource::None;
  std::lock_guard<std::mutex> lock(g_zoneLock);
  if (strcmp(place, g_placeZoneName) != 0) {
    snprintf(g_placeZoneName, sizeof(g_placeZoneName), "%s", place);
    g_placeZoneKnown = place[0] && cal::builtinZone(place, g_placeZone);
  }
  snprintf(name, cap, "%s", place);
  return g_placeZoneKnown ? ZoneSource::PlaceZone : ZoneSource::PlaceOffset;
}

int32_t localOffset(const int64_t utc, void*) {
  char name[48];
  switch (zoneSource(name, sizeof(name))) {
    case ZoneSource::Chosen: {
      const time_t t = static_cast<time_t>(utc);
      struct tm local{};
      if (!localtime_r(&t, &local)) return 0;
      return static_cast<int32_t>(wallFromTm(local) - utc);
    }
    case ZoneSource::PlaceZone: {
      std::lock_guard<std::mutex> lock(g_zoneLock);
      return cal::zoneOffsetForUtc(g_placeZone, utc);
    }
    case ZoneSource::PlaceOffset: {
      char place[48];
      int32_t offset = 0;
      cosmos::store::placeZone(place, sizeof(place), offset);
      return offset;
    }
    case ZoneSource::None:
      break;
  }
  return 0;
}

bool nowWall(int64_t& wall) {
  struct tm t{};
  const bool clockValid = halClock.isAvailable() && halClock.localTime(t) && t.tm_year + 1900 >= 2025;
  const int64_t utc = clockValid ? 0 : trustedtime::trustedNow();
  return cal::deviceNowWall(clockValid, clockValid ? wallFromTm(t) : 0, utc,
                            utc > 0 ? localOffset(utc, nullptr) : 0, wall);
}

void formatTime(const int hour, const int minute, char* out, const size_t cap) {
  if (SETTINGS.clockFormat == 1) {
    snprintf(out, cap, "%d:%02d %s", hour % 12 == 0 ? 12 : hour % 12, minute, hour >= 12 ? tr(STR_CAL_PM) : tr(STR_CAL_AM));
  } else {
    snprintf(out, cap, "%02d:%02d", hour, minute);
  }
}

void plan(Plan& out) {
  load();
  out.count = 0;
  out.days = 30;
  std::lock_guard<std::mutex> lock(g_lock);
  if (!g_state) return;
  out.count = g_state->subCount;
  out.days = g_state->days;
  for (int i = 0; i < kMaxCalendars; ++i) {
    const bool used = i < out.count;
    if (used) {
      out.subs[i] = g_state->subs[i];
    } else {
      memset(static_cast<void*>(&out.subs[i]), 0, sizeof(out.subs[i]));
    }
    out.enabled[i] = used && !isOff(*g_state, g_state->subs[i].id);
  }
}

int keepOld(const uint32_t calendarId, const uint8_t index, cal::EventList& into, const int64_t windowStart,
            const int64_t windowEnd) {
  std::lock_guard<std::mutex> lock(g_lock);
  if (!g_state) return 0;
  int kept = 0;
  for (int i = 0; i < g_state->count; ++i) {
    const cal::Occurrence& o = g_state->items[i];
    if (o.calendar >= kMaxCalendars || g_state->head.calendarIds[o.calendar] != calendarId) continue;
    if (o.start >= windowEnd || (o.end > o.start ? o.end <= windowStart : o.start < windowStart)) continue;
    cal::Occurrence copy = o;
    copy.calendar = index;
    into.add(copy);
    ++kept;
  }
  return kept;
}

bool commit(const Plan& p, const cal::Occurrence* items, int count, const int64_t fetchedAtWall,
            const char feedNames[kMaxCalendars][24], const uint32_t unknownZoneTimes) {
  load();
  if (!g_state) return false;
  if (count > kMaxEvents) count = kMaxEvents;
  FileHeader h{};
  h.magic = kMagic;
  h.version = kVersion;
  h.recordSize = sizeof(cal::Occurrence);
  h.count = static_cast<uint32_t>(count);
  h.unknownZoneTimes = unknownZoneTimes;
  h.fetchedAt = fetchedAtWall;
  {
    std::lock_guard<std::mutex> lock(g_lock);
    State& s = *g_state;
    // A feed's own name, for a calendar the file gives none.
    for (int i = 0; i < p.count; ++i) {
      if (p.subs[i].name[0] || !feedNames[i][0]) continue;
      int slot = -1;
      for (int k = 0; k < s.learnedCount; ++k) {
        if (s.learned[k].id == p.subs[i].id) slot = k;
      }
      if (slot < 0) {
        if (s.learnedCount == kLearnedMax) {
          // Full: the oldest gives way.
          memmove(&s.learned[0], &s.learned[1], sizeof(Learned) * (kLearnedMax - 1));
          --s.learnedCount;
        }
        slot = s.learnedCount++;
      }
      s.learned[slot].id = p.subs[i].id;
      snprintf(s.learned[slot].name, sizeof(s.learned[slot].name), "%s", feedNames[i]);
    }
    for (int i = 0; i < p.count; ++i) {
      h.calendarIds[i] = p.subs[i].id;
      const int sub = subIndexOf(s, p.subs[i].id);
      if (sub >= 0) displayName(s, sub, h.calendarNames[i], sizeof(h.calendarNames[i]));
    }
    s.head = h;
    if (count) memcpy(s.items, items, sizeof(cal::Occurrence) * static_cast<size_t>(count));
    s.count = count;
  }
  bump();
  // The file is written from the caller's copy: readers are not held up by the card.
  const bool wrote = writeAtomic(kEventsPath, &h, sizeof(h), items, sizeof(cal::Occurrence) * static_cast<size_t>(count));
  saveSettings();
  return wrote;
}

void setFetching(const bool on) { g_fetching.store(on); }

void setStatus(const Plan& p, const int index, const CalendarState state, const int events) {
  if (!g_state || index < 0 || index >= p.count) return;
  const uint32_t id = p.subs[index].id;
  std::lock_guard<std::mutex> lock(g_lock);
  State& s = *g_state;
  // The calendar's own slot; else a free one; else one of a calendar no longer in the file.
  int slot = -1;
  for (int i = 0; i < kMaxCalendars && slot < 0; ++i) {
    if (s.status[i].id == id) slot = i;
  }
  for (int i = 0; i < kMaxCalendars && slot < 0; ++i) {
    if (s.status[i].id == 0) slot = i;
  }
  for (int i = 0; i < kMaxCalendars && slot < 0; ++i) {
    if (subIndexOf(s, s.status[i].id) < 0) slot = i;
  }
  if (slot < 0) return;
  s.status[slot].id = id;
  s.status[slot].state = state;
  s.status[slot].events = static_cast<uint16_t>(events < 0 ? 0 : events > 65535 ? 65535 : events);
}

void setResult(const FetchResult result, const char* failedName) {
  g_lastResult.store(static_cast<uint8_t>(result));
  std::string text = "result=" + std::to_string(static_cast<int>(result)) + "\n";
  if (g_state) {
    std::lock_guard<std::mutex> lock(g_lock);
    snprintf(g_state->failedName, sizeof(g_state->failedName), "%s", failedName ? failedName : "");
    text += "failed=" + std::string(g_state->failedName) + "\n";
    char line[40];
    for (const Status& st : g_state->status) {
      if (st.id == 0) continue;
      snprintf(line, sizeof(line), "cal=%08x,%d,%u\n", static_cast<unsigned>(st.id), static_cast<int>(st.state),
               static_cast<unsigned>(st.events));
      text += line;
    }
  }
  bump();
  // On the card too: a Wi-Fi session ends with a restart, and the pages say how the update went after it.
  if (g_state) writeAtomic(kStatusPath, nullptr, 0, text.data(), text.size());
}

}  // namespace store

// --- Public -----------------------------------------------------------------------------------------------------

void load() {
  if (g_loaded.load()) return;
  void* memory = heap_caps_malloc(sizeof(State), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!memory) memory = malloc(sizeof(State));
  if (!memory) {
    LOG_ERR("CAL", "No memory for the calendar (%u bytes)", static_cast<unsigned>(sizeof(State)));
    return;
  }
  State* s = new (memory) State();
  readSubscriptions(*s);
  readSettings(*s);
  readEvents(*s);
  readStatus(*s);
  {
    std::lock_guard<std::mutex> lock(g_lock);
    g_state = s;
  }
  g_loaded.store(true);
  bump();
  LOG_INF("CAL", "%d calendars, %d saved events, next %d days", s->subCount, s->count, s->days);
}

void reloadSubscriptions() {
  if (!g_loaded.load()) {
    load();
    return;
  }
  // Read outside the lock (card I/O), then swap in when it differs. The list is 2.6 KB: from PSRAM, not the stack.
  const size_t bytes = sizeof(cal::Subscription) * kMaxCalendars;
  void* memory = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!memory) memory = malloc(bytes);
  if (!memory) return;
  memset(memory, 0, bytes);
  auto* fresh = static_cast<cal::Subscription*>(memory);
  FileStatus file;
  const int count = readSubscriptionsFile(fresh, file);
  bool changed;
  {
    std::lock_guard<std::mutex> lock(g_lock);
    changed = count != g_state->subCount;
    for (int i = 0; i < count && !changed; ++i) {
      changed = fresh[i].id != g_state->subs[i].id || strcmp(fresh[i].name, g_state->subs[i].name) != 0;
    }
    if (changed) {
      for (int i = 0; i < count; ++i) g_state->subs[i] = fresh[i];
      g_state->subCount = count;
    }
    changed = changed || file.state != g_state->file.state || file.linesNotRead != g_state->file.linesNotRead ||
              strcmp(file.nearMiss, g_state->file.nearMiss) != 0;
    g_state->file = file;
  }
  memset(memory, 0, bytes);  // the addresses are private
  free(memory);
  if (changed) bump();
}

bool configured() {
  if (!g_loaded.load()) return false;
  std::lock_guard<std::mutex> lock(g_lock);
  return g_state->subCount > 0;
}

bool today(DateTime& out) {
  int64_t now;
  if (!store::nowWall(now)) return false;
  out = dateTimeOf(now);
  return true;
}

int eventsOn(const int dayOffsetFromToday, Event* out, const int max) {
  if (!g_loaded.load() || !out || max <= 0 || dayOffsetFromToday < 0) return 0;
  int64_t now;
  if (!store::nowWall(now)) return 0;
  const int64_t dayStart = (static_cast<int64_t>(cal::dayOf(now)) + dayOffsetFromToday) * cal::kDay;
  constexpr int kBatch = 32;
  cal::DayEntry entries[kBatch];
  std::lock_guard<std::mutex> lock(g_lock);
  const State& s = *g_state;
  if (dayOffsetFromToday > s.days) return 0;
  const int n = cal::eventsOnDay(s.items, s.count, dayStart, entries, max < kBatch ? max : kBatch, shownMask(s));
  for (int i = 0; i < n; ++i) {
    const cal::Occurrence& o = *entries[i].occurrence;
    fillEvent(s, o, subIndexOf(s, s.head.calendarIds[o.calendar]), out[i]);
    out[i].wholeDay = entries[i].allDay;
    out[i].part = static_cast<Part>(entries[i].part);
  }
  return n;
}

bool next(Event& out) {
  if (!g_loaded.load()) return false;
  int64_t now;
  if (!store::nowWall(now)) return false;
  std::lock_guard<std::mutex> lock(g_lock);
  const State& s = *g_state;
  const cal::Occurrence* o = cal::nextEvent(s.items, s.count, now, 7, shownMask(s));
  if (!o) return false;
  fillEvent(s, *o, subIndexOf(s, s.head.calendarIds[o->calendar]), out);
  return true;
}

uint32_t version() { return g_version.load(); }

int windowDays() {
  if (!g_loaded.load()) return 30;
  std::lock_guard<std::mutex> lock(g_lock);
  return g_state->days;
}

bool updatedToday() {
  if (!g_loaded.load()) return false;
  int64_t now;
  if (!store::nowWall(now)) return false;
  std::lock_guard<std::mutex> lock(g_lock);
  return g_state->head.fetchedAt > 0 && cal::dayOf(g_state->head.fetchedAt) == cal::dayOf(now);
}

const char* lastUpdateTimeText() {
  if (!g_loaded.load()) return "";
  std::lock_guard<std::mutex> lock(g_lock);
  State& s = *g_state;
  s.lastUpdateTime[0] = '\0';
  if (s.head.fetchedAt > 0) {
    const DateTime at = dateTimeOf(s.head.fetchedAt);
    store::formatTime(at.hour, at.minute, s.lastUpdateTime, sizeof(s.lastUpdateTime));
  }
  return s.lastUpdateTime;
}

const char* lastUpdateText() {
  if (!g_loaded.load()) return tr(STR_CAL_NEVER);
  int64_t now = 0;
  const bool haveNow = store::nowWall(now);
  std::lock_guard<std::mutex> lock(g_lock);
  State& s = *g_state;
  if (s.head.fetchedAt <= 0) return tr(STR_CAL_NEVER);
  const DateTime at = dateTimeOf(s.head.fetchedAt);
  char time[16];
  store::formatTime(at.hour, at.minute, time, sizeof(time));
  const int32_t ago = haveNow ? cal::dayOf(now) - cal::dayOf(s.head.fetchedAt) : -1;
  if (ago == 0) {
    snprintf(s.lastUpdate, sizeof(s.lastUpdate), "%s %s", tr(STR_CAL_TODAY), time);
  } else if (ago == 1) {
    snprintf(s.lastUpdate, sizeof(s.lastUpdate), "%s %s", tr(STR_CAL_YESTERDAY), time);
  } else {
    char date[24];
    cf::dates::dayMonth(at.day, (at.month + 11) % 12, date, sizeof(date), true);  // "4 Dec" ("4.12." and so on)
    snprintf(s.lastUpdate, sizeof(s.lastUpdate), "%s %s", date, time);
  }
  return s.lastUpdate;
}

FetchResult lastResult() { return static_cast<FetchResult>(g_lastResult.load()); }

uint32_t unknownZoneTimes() {
  if (!g_loaded.load()) return 0;
  std::lock_guard<std::mutex> lock(g_lock);
  return g_state->head.unknownZoneTimes;
}

const char* resultText() {
  if (!g_loaded.load()) return "";
  std::lock_guard<std::mutex> lock(g_lock);
  State& s = *g_state;
  s.result[0] = '\0';
  switch (lastResult()) {
    case FetchResult::Ok:
      break;
    case FetchResult::Partial:
      snprintf(s.result, sizeof(s.result), tr(STR_CAL_RESULT_PARTIAL), s.failedName);
      break;
    case FetchResult::Failed:
      snprintf(s.result, sizeof(s.result), "%s", tr(STR_CAL_RESULT_FAILED));
      break;
    case FetchResult::NotConfigured:
      snprintf(s.result, sizeof(s.result), "%s", tr(STR_CAL_RESULT_NOT_SET_UP));
      break;
    case FetchResult::NothingEnabled:
      snprintf(s.result, sizeof(s.result), "%s", tr(STR_CAL_RESULT_NONE_ON));
      break;
    case FetchResult::NoClock:
      snprintf(s.result, sizeof(s.result), "%s", tr(STR_CAL_RESULT_NO_CLOCK));
      break;
    case FetchResult::LowMemory:
      snprintf(s.result, sizeof(s.result), "%s", tr(STR_CAL_RESULT_LOW_MEMORY));
      break;
    case FetchResult::Busy:
      snprintf(s.result, sizeof(s.result), "%s", tr(STR_CAL_RESULT_BUSY));
      break;
  }
  return s.result;
}

bool fetching() { return g_fetching.load(); }

bool lastFetch(DateTime& at, int32_t& ageMinutes) {
  ageMinutes = 0;
  if (!g_loaded.load()) return false;
  int64_t now = 0;
  const bool haveNow = store::nowWall(now);
  std::lock_guard<std::mutex> lock(g_lock);
  const int64_t fetchedAt = g_state->head.fetchedAt;
  if (fetchedAt <= 0) return false;
  at = dateTimeOf(fetchedAt);
  if (haveNow && now > fetchedAt) {
    const int64_t minutes = (now - fetchedAt) / 60;
    ageMinutes = static_cast<int32_t>(minutes > INT32_MAX ? INT32_MAX : minutes);
  }
  return true;
}

int enabledCalendars(char* names, const int cap) {
  if (names && cap > 0) names[0] = '\0';
  if (!g_loaded.load()) return 0;
  std::lock_guard<std::mutex> lock(g_lock);
  const State& s = *g_state;
  int n = 0;
  size_t at = 0;
  for (int i = 0; i < s.subCount; ++i) {
    if (isOff(s, s.subs[i].id)) continue;
    ++n;
    if (!names || cap <= 0 || at + 1 >= static_cast<size_t>(cap)) continue;
    char name[24];
    displayName(s, i, name, sizeof(name));
    const int w = snprintf(names + at, static_cast<size_t>(cap) - at, at ? " \xC2\xB7 %s" : "%s", name);
    if (w < 0) continue;
    at = at + static_cast<size_t>(w) < static_cast<size_t>(cap) ? at + static_cast<size_t>(w) : static_cast<size_t>(cap) - 1;
  }
  return n;
}

void fileStatus(FileStatus& out) {
  out = FileStatus{};
  if (!g_loaded.load()) return;
  std::lock_guard<std::mutex> lock(g_lock);
  out = g_state->file;
}

const char* fileStatusText() {
  if (!g_loaded.load()) return "";
  std::lock_guard<std::mutex> lock(g_lock);
  State& s = *g_state;
  s.fileText[0] = '\0';
  switch (s.file.state) {
    case FileState::Missing:
      if (s.file.nearMiss[0]) {
        snprintf(s.fileText, sizeof(s.fileText), tr(STR_CAL_FILE_NEAR_FORMAT), s.file.nearMiss);
      } else {
        snprintf(s.fileText, sizeof(s.fileText), "%s", tr(STR_CAL_FILE_NONE));
      }
      break;
    case FileState::NotPlainText:
      snprintf(s.fileText, sizeof(s.fileText), "%s", tr(STR_CAL_FILE_RTF));
      break;
    case FileState::Unreadable:
      snprintf(s.fileText, sizeof(s.fileText), "%s", tr(STR_CAL_FILE_UNREADABLE));
      break;
    case FileState::Ok:
      if (s.file.linesNotRead == 1) {
        snprintf(s.fileText, sizeof(s.fileText), "%s", tr(STR_CAL_FILE_LINE_ONE));
      } else if (s.file.linesNotRead > 1) {
        snprintf(s.fileText, sizeof(s.fileText), tr(STR_CAL_FILE_LINES_FORMAT), s.file.linesNotRead);
      } else if (s.file.accepted == 0) {
        snprintf(s.fileText, sizeof(s.fileText), "%s", tr(STR_CAL_FILE_EMPTY));
      }
      break;
  }
  return s.fileText;
}

bool calendarStatus(const int index, CalendarState& state, int& events) {
  state = CalendarState::NotFetched;
  events = 0;
  if (!g_loaded.load()) return false;
  std::lock_guard<std::mutex> lock(g_lock);
  const State& s = *g_state;
  if (index < 0 || index >= s.subCount) return false;
  for (const Status& st : s.status) {
    if (st.id != s.subs[index].id) continue;
    state = st.state;
    events = st.events;
    break;
  }
  return true;
}

void calendarStatusText(const int index, char* out, const int cap) {
  if (!out || cap <= 0) return;
  out[0] = '\0';
  CalendarState state;
  int events = 0;
  if (!calendarStatus(index, state, events)) return;
  switch (state) {
    case CalendarState::NotFetched:
      snprintf(out, static_cast<size_t>(cap), "%s", tr(STR_CAL_STATE_NOT_FETCHED));
      break;
    case CalendarState::Fetched:
      if (events == 1) {
        snprintf(out, static_cast<size_t>(cap), "%s", tr(STR_CAL_EVENT_ONE));
      } else {
        snprintf(out, static_cast<size_t>(cap), tr(STR_CAL_EVENTS_FORMAT), events);
      }
      break;
    case CalendarState::CouldNotFetch:
      snprintf(out, static_cast<size_t>(cap), "%s", tr(STR_CAL_STATE_FAILED));
      break;
    case CalendarState::NotACalendar:
      snprintf(out, static_cast<size_t>(cap), "%s", tr(STR_CAL_STATE_NOT_CAL));
      break;
  }
}

void noteNotFetched() {
  load();
  reloadSubscriptions();
  if (!g_state || fetching()) return;
  store::Plan* plan = new (std::nothrow) store::Plan();
  if (!plan) return;
  store::plan(*plan);
  int wanted = 0;
  for (int i = 0; i < plan->count; ++i) {
    if (!plan->enabled[i]) continue;
    ++wanted;
    CalendarState state;
    int events = 0;
    calendarStatus(i, state, events);
    store::setStatus(*plan, i, CalendarState::CouldNotFetch, events);
  }
  if (wanted > 0) {
    LOG_INF("CAL", "Not updated: the Wi-Fi session did not get on the network (%d calendars waiting)", wanted);
    store::setResult(FetchResult::Failed, nullptr);
  }
  memset(static_cast<void*>(plan), 0, sizeof(*plan));  // the addresses are private
  delete plan;
}

int calendarCount() {
  if (!g_loaded.load()) return 0;
  std::lock_guard<std::mutex> lock(g_lock);
  return g_state->subCount;
}

bool calendarInfo(const int index, char* name, const int nameCap, bool& enabled) {
  if (!g_loaded.load() || !name || nameCap <= 0) return false;
  std::lock_guard<std::mutex> lock(g_lock);
  const State& s = *g_state;
  if (index < 0 || index >= s.subCount) return false;
  displayName(s, index, name, static_cast<size_t>(nameCap));
  enabled = !isOff(s, s.subs[index].id);
  return true;
}

void setCalendarEnabled(const int index, const bool enabled) {
  load();
  if (!g_state) return;
  {
    std::lock_guard<std::mutex> lock(g_lock);
    State& s = *g_state;
    if (index < 0 || index >= s.subCount) return;
    const uint32_t id = s.subs[index].id;
    // Drop the id from the list, then put it back when switching off.
    int kept = 0;
    for (int i = 0; i < s.offCount; ++i) {
      if (s.offIds[i] != id) s.offIds[kept++] = s.offIds[i];
    }
    s.offCount = kept;
    if (!enabled) {
      const int cap = static_cast<int>(sizeof(s.offIds) / sizeof(s.offIds[0]));
      if (s.offCount == cap) {
        memmove(&s.offIds[0], &s.offIds[1], sizeof(uint32_t) * (cap - 1));
        --s.offCount;
      }
      s.offIds[s.offCount++] = id;
    }
  }
  bump();
  if (!saveSettings()) LOG_ERR("CAL", "Could not save the calendar settings");
}

void setWindowDays(const int days) {
  load();
  if (!g_state) return;
  {
    std::lock_guard<std::mutex> lock(g_lock);
    g_state->days = validDays(days);
  }
  bump();
  if (!saveSettings()) LOG_ERR("CAL", "Could not save the calendar settings");
}

}  // namespace cf::calendar

#endif  // CROSSFADE_AUDIO
