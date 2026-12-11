#pragma once

// Helpers for the calendar host tests: run a text through the parser with a "device" in a named zone, and read the
// result back as plain lines.

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "CalEvents.h"
#include "CalZones.h"
#include "IcsParser.h"

namespace caltest {

inline int32_t deviceOffset(int64_t utc, void* context) {
  return cal::zoneOffsetForUtc(*static_cast<const cal::Zone*>(context), utc);
}

// "2026-12-02" -> that midnight as wall seconds.
inline int64_t day(const char* ymd) {
  int y, m, d;
  sscanf(ymd, "%d-%d-%d", &y, &m, &d);
  return static_cast<int64_t>(cal::daysFromCivil(y, m, d)) * cal::kDay;
}
inline int64_t at(const char* ymd, int hour, int minute = 0) { return day(ymd) + hour * 3600 + minute * 60; }

inline std::string stamp(int64_t wall, bool withTime) {
  int y, m, d;
  cal::civilFromDays(cal::dayOf(wall), y, m, d);
  char text[32];
  const int s = cal::secondOfDay(wall);
  if (withTime) {
    snprintf(text, sizeof(text), "%04d-%02d-%02d %02d:%02d", y, m, d, s / 3600, s % 3600 / 60);
  } else {
    snprintf(text, sizeof(text), "%04d-%02d-%02d", y, m, d);
  }
  return text;
}

// "2026-12-03 09:30>09:45 Stand-up", "2026-12-03 * Rent due" (all-day, one day), "2026-12-05..2026-12-06 * Trip"
// (all-day, the last day it covers), with " @ place" when it has a location.
inline std::string describe(const cal::Occurrence& o) {
  std::string line;
  if (o.allDay()) {
    line = stamp(o.start, false);
    if (o.end - o.start > cal::kDay) line += ".." + stamp(o.end - 1, false);
    line += " *";
  } else {
    line = stamp(o.start, true) + ">";
    line += cal::dayOf(o.end) == cal::dayOf(o.start) ? stamp(o.end, true).substr(11) : stamp(o.end, true);
  }
  line += std::string(" ") + o.title;
  if (o.location[0]) line += std::string(" @ ") + o.location;
  return line;
}

struct Run {
  std::vector<cal::Occurrence> storage;
  cal::EventList list;
  cal::IcsStats stats;
  std::string name;

  explicit Run(int capacity = 400) : storage(static_cast<size_t>(capacity)), list(storage.data(), capacity) {}

  std::vector<std::string> lines() const {
    std::vector<std::string> out;
    for (int i = 0; i < list.count(); ++i) out.push_back(describe(list[i]));
    return out;
  }
  std::string text() const {
    std::string out;
    for (const std::string& l : lines()) out += l + "\n";
    return out;
  }
};

// Parses `ics` for the window of `days` days from `today`, the device being in `deviceZone` (a built-in name).
// piece: how many bytes each feed() call gets (0 = all at once).
inline void parse(Run& run, const std::string& ics, const char* today, int days, const char* deviceZone = "UTC",
                  size_t piece = 0, uint8_t calendar = 0) {
  cal::Zone zone;
  if (!cal::builtinZone(deviceZone, zone)) abort();
  auto* parser = new cal::IcsParser(run.list, day(today), days, &deviceOffset, &zone, calendar);
  if (piece == 0) piece = ics.size() ? ics.size() : 1;
  for (size_t pos = 0; pos < ics.size(); pos += piece) parser->feed(ics.data() + pos, std::min(piece, ics.size() - pos));
  parser->finish();
  run.stats = parser->stats();
  run.name = parser->calendarName();
  delete parser;
  run.list.sort();
}

inline std::string parsed(const std::string& ics, const char* today, int days, const char* deviceZone = "UTC") {
  Run run;
  parse(run, ics, today, days, deviceZone);
  return run.text();
}

// A calendar around the given body (events, zones).
inline std::string calendar(const std::string& body) {
  return "BEGIN:VCALENDAR\r\nVERSION:2.0\r\nPRODID:-//test//EN\r\n" + body + "END:VCALENDAR\r\n";
}
// One VEVENT from its property lines ("\n"-separated, written as CRLF).
inline std::string event(const std::string& properties) {
  std::string out = "BEGIN:VEVENT\r\n";
  std::istringstream in(properties);
  std::string line;
  while (std::getline(in, line)) {
    if (!line.empty()) out += line + "\r\n";
  }
  return out + "END:VEVENT\r\n";
}

inline std::string fixture(const char* name) {
  std::ifstream in(std::string(CALENDAR_TEST_DIR) + "/fixtures/" + name, std::ios::binary);
  std::ostringstream text;
  text << in.rdbuf();
  return text.str();
}

// The US Eastern zone as Google Calendar writes it.
inline const char* newYorkBlock() {
  return "BEGIN:VTIMEZONE\r\nTZID:America/New_York\r\nBEGIN:DAYLIGHT\r\nTZOFFSETFROM:-0500\r\nTZOFFSETTO:-0400\r\n"
         "TZNAME:EDT\r\nDTSTART:19700308T020000\r\nRRULE:FREQ=YEARLY;BYMONTH=3;BYDAY=2SU\r\nEND:DAYLIGHT\r\n"
         "BEGIN:STANDARD\r\nTZOFFSETFROM:-0400\r\nTZOFFSETTO:-0500\r\nTZNAME:EST\r\nDTSTART:19701101T020000\r\n"
         "RRULE:FREQ=YEARLY;BYMONTH=11;BYDAY=1SU\r\nEND:STANDARD\r\nEND:VTIMEZONE\r\n";
}

}  // namespace caltest
