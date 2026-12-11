#include "CosmosStations.h"

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO || defined(CF_HOST_TEST)

#include <cstdio>
#include <cstring>

namespace cf::cosmos::stations {

namespace {

using ::cosmos::transit::System;

// Short names, as a tile shows them. The subway platform is the ID plus N or S; "towards" names what each direction
// heads for. TfL platforms are named by bound.
// Manhattan's, then Brooklyn's; the first is what at() falls back on.
const Station kStations[] = {
    {System::NycSubway, "127", "Times Sq", "1 2 3", "N", "Uptown", "S", "Downtown"},
    {System::NycSubway, "R16", "Times Sq", "N Q R W", "N", "Queens", "S", "Downtown"},
    {System::NycSubway, "725", "Times Sq", "7", "N", "Hudson Yards", "S", "Queens"},
    {System::NycSubway, "631", "Grand Central", "4 5 6", "N", "Uptown", "S", "Downtown"},
    {System::NycSubway, "D17", "Herald Sq", "B D F M", "N", "Uptown", "S", "Downtown"},
    {System::NycSubway, "635", "Union Sq", "4 5 6", "N", "Uptown", "S", "Downtown"},
    {System::NycSubway, "L03", "Union Sq", "L", "N", "8 Av", "S", "Brooklyn"},
    {System::NycSubway, "A32", "W 4 St", "A C E", "N", "Uptown", "S", "Downtown"},
    {System::NycSubway, "A38", "Fulton St", "A C", "N", "Uptown", "S", "Brooklyn"},
    {System::NycSubway, "A41", "Jay St", "A C F", "N", "Manhattan", "S", "Brooklyn"},
    {System::NycSubway, "R29", "Jay St", "R", "N", "Manhattan", "S", "Bay Ridge"},
    {System::NycSubway, "235", "Atlantic Av", "2 3 4 5", "N", "Manhattan", "S", "Brooklyn"},
    {System::NycSubway, "D24", "Atlantic Av", "B Q", "N", "Manhattan", "S", "Coney Island"},
    {System::NycSubway, "R31", "Atlantic Av", "D N R", "N", "Manhattan", "S", "Brooklyn"},
    {System::NycSubway, "L08", "Bedford Av", "L", "N", "Manhattan", "S", "Canarsie"},
    // The bounds per line were checked against TfL's live arrivals on 2 Dec 2026 (WriteInk gave every line of a
    // station one pair, which no Piccadilly, Circle, Central or Jubilee platform here, nor Northern at London
    // Bridge or Bank, would match).
    {System::London, "940GZZLUKSX", "King's Cross", "victoria:NS northern:NS piccadilly:EW circle:EW", "", "", "",
     ""},
    {System::London, "940GZZLUOXC", "Oxford Circus", "victoria:NS central:EW bakerloo:NS", "", "", "", ""},
    {System::London, "940GZZLUWLO", "Waterloo", "jubilee:EW northern:NS bakerloo:NS", "", "", "", ""},
    {System::London, "940GZZLULNB", "London Bridge", "jubilee:EW northern:NS", "", "", "", ""},
    {System::London, "940GZZLUBNK", "Bank", "central:EW northern:NS", "", "", "", ""},
};

constexpr int kCount = static_cast<int>(sizeof(kStations) / sizeof(kStations[0]));

}  // namespace

int count(const System system) {
  int n = 0;
  for (const auto& s : kStations) n += s.system == system ? 1 : 0;
  return n;
}

const Station& at(const System system, int index) {
  for (const auto& s : kStations) {
    if (s.system == system && index-- == 0) return s;
  }
  return kStations[0];
}

const Station* find(const Stop& stop) {
  for (int i = 0; i < kCount; ++i) {
    if (kStations[i].system == stop.system && strcmp(kStations[i].id, stop.id) == 0) return &kStations[i];
  }
  return nullptr;
}

int lineCount(const Station& station) {
  int n = 0;
  for (const char* p = station.lines; *p;) {
    while (*p == ' ') ++p;
    if (!*p) break;
    ++n;
    while (*p && *p != ' ') ++p;
  }
  return n;
}

Line lineAt(const Station& station, const int index) {
  Line out;
  const char* p = station.lines;
  for (int i = 0; *p; ++i) {
    while (*p == ' ') ++p;
    const char* end = p;
    while (*end && *end != ' ') ++end;
    if (i == index) {
      const char* colon = static_cast<const char*>(memchr(p, ':', static_cast<size_t>(end - p)));
      const int len = static_cast<int>((colon ? colon : end) - p);
      snprintf(out.line, sizeof(out.line), "%.*s", len, p);
      if (colon && colon[1] == 'E') {
        out.first = out.firstTowards = "Eastbound";
        out.second = out.secondTowards = "Westbound";
      } else if (colon) {
        out.first = out.firstTowards = "Northbound";
        out.second = out.secondTowards = "Southbound";
      } else {
        out.first = station.first;
        out.firstTowards = station.firstTowards;
        out.second = station.second;
        out.secondTowards = station.secondTowards;
      }
      return out;
    }
    p = end;
  }
  return out;
}

void apply(Stop& stop, const Station& station) {
  stop = Stop{};
  stop.system = station.system;
  snprintf(stop.id, sizeof(stop.id), "%s", station.id);
  snprintf(stop.name, sizeof(stop.name), "%s", station.name);
  const Line first = lineAt(station, 0);
  snprintf(stop.line, sizeof(stop.line), "%s", first.line);
  snprintf(stop.direction, sizeof(stop.direction), "%s", first.first);
  snprintf(stop.towards, sizeof(stop.towards), "%s", first.firstTowards);
  upgrade(stop);
}

void upgrade(Stop& stop) {
  if (!stop.configured()) return;
  const auto starts = [&](const char* prefix) { return strncmp(stop.id, prefix, strlen(prefix)) == 0; };
  if (stop.system == System::NycSubway) {
    if (strcmp(stop.line, "SI") == 0 || strcmp(stop.line, "SIR") == 0) {
      stop.system = System::StatenIsland;
      snprintf(stop.line, sizeof(stop.line), "SI");
    }
  } else if (stop.system == System::London) {
    if (starts("940GZZDL")) {
      stop.system = System::Dlr;
    } else if (starts("940GZZCR")) {
      stop.system = System::LondonTrams;
    } else if (starts("910G")) {
      stop.system = ::cosmos::transit::containsNoCase(stop.line, "elizabeth") ? System::Elizabeth : System::Overground;
    }
  }
  if (stop.system == System::NycSubway || stop.system == System::StatenIsland) {
    // The platform is the station's id and N or S; the feed is the line group's.
    if (!stop.direction[0]) snprintf(stop.direction, sizeof(stop.direction), "N");
    const bool south = stop.direction[0] == 'S';
    if (!stop.match[0]) snprintf(stop.match, sizeof(stop.match), "%s%s", stop.id, south ? "S" : "N");
    if (!stop.otherMatch[0]) {
      snprintf(stop.otherMatch, sizeof(stop.otherMatch), "%s%s", stop.id, south ? "N" : "S");
      snprintf(stop.otherDirection, sizeof(stop.otherDirection), "%s", south ? "N" : "S");
    }
    if (!stop.otherTowards[0]) snprintf(stop.otherTowards, sizeof(stop.otherTowards), "%s", otherTowards(stop));
    if (!stop.feed[0] && stop.system == System::NycSubway) {
      ::cosmos::transit::subwayFeedSuffix(stop.line, stop.feed, sizeof(stop.feed));
    }
    if (!stop.mark[0]) {
      size_t n = 0;
      for (; stop.line[n] && n + 1 < sizeof(stop.mark); ++n) {
        const char c = stop.line[n];
        stop.mark[n] = c >= 'a' && c <= 'z' ? static_cast<char>(c - 32) : c;
      }
      stop.mark[n] = '\0';
    }
    return;
  }
  if (::cosmos::transit::findSystem(stop.system) &&
      ::cosmos::transit::findSystem(stop.system)->reader == ::cosmos::transit::Reader::Tfl) {
    // A stop with a bound keeps its line's other bound beside it.
    if (!stop.otherDirection[0]) {
      const System was = stop.system;
      stop.system = System::London;  // otherPlatform() asks for the old number
      snprintf(stop.otherDirection, sizeof(stop.otherDirection), "%s", otherPlatform(stop));
      stop.system = was;
    }
    if (!stop.otherTowards[0]) snprintf(stop.otherTowards, sizeof(stop.otherTowards), "%s", stop.otherDirection);
  }
}

const char* otherTowards(const Stop& stop) {
  const Station* s = find(stop);
  if (!s) return "";
  for (int i = 0; i < lineCount(*s); ++i) {
    const Line l = lineAt(*s, i);
    if (strcmp(l.line, stop.line) != 0) continue;
    return strcmp(stop.direction, l.first) == 0 ? l.secondTowards : l.firstTowards;
  }
  return "";
}

const char* otherPlatform(const Stop& stop) {
  if (stop.system != System::London) return "";
  static const char* const kPairs[4][2] = {
      {"Northbound", "Southbound"}, {"Southbound", "Northbound"}, {"Eastbound", "Westbound"}, {"Westbound", "Eastbound"}};
  for (const auto& pair : kPairs) {
    if (::cosmos::transit::containsNoCase(pair[0], stop.direction) && stop.direction[0] &&
        strlen(stop.direction) == strlen(pair[0])) {
      return pair[1];
    }
  }
  return "";
}

}  // namespace cf::cosmos::stations

#endif  // CROSSFADE_AUDIO || CF_HOST_TEST
