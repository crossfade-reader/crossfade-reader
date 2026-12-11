#pragma once

// The transit systems CrossFade can show next trains for: official, live, keyless feeds (the 5m survey's 35
// systems; 6c read the whole-network feeds the survey had left out for size, added six and dropped VR: 40). Each
// row names its reader, where its arrivals come from, and its station list's file on the SD card
// (/transit/<key>.stn, built on a computer by scripts/transit/build_stations.py).
// Pure: no Arduino, no SD card; host-tested in test/cosmos.

#include <cstddef>
#include <cstdint>

#include "CosmosTransit.h"

namespace cosmos::transit {

// The two reader families: one GTFS-realtime feed for a whole system (or line group), filtered on the device as it
// streams in; or a small answer for one stop from the agency's own API.
enum class Family : uint8_t { GtfsRt = 1, PerStop = 2 };

// What reads a system's answers (TransitReaders.h).
enum class Reader : uint8_t {
  GtfsRt,
  Tfl,
  Septa,
  Mbta,
  NexTrip,
  Umo,
  IrishRail,
  Luas,
  WienerLinien,
  Sl,
  Entur,
  HkMtr,
  HkLightRail,
  NjTransit,
};

// North America is the United States and Canada (Toronto's streetcars, Calgary's CTrain).
enum class Region : uint8_t { NorthAmerica, UkIreland, Europe, AsiaPacific, Count };

enum class Support : uint8_t {
  Ready,         // can be set up and fetched
  FeedTooLarge,  // its feed was measured over kFeedLimitBytes: listed, not fetched (none at present)
};

// How a line's mark is drawn (cf::glyph::lineMark's `style`): a disc with the route's letter (New York), a bar
// with London's line name, or the plain fallback, a bar with the line's short code.
enum class MarkStyle : uint8_t { None = 0, Disc = 1, London = 3, Bar = 4 };

// The clock a system's answers are written in, for those that give local times without a zone.
enum class Zone : uint8_t { Utc, UsEastern, Dublin, CentralEurope, HongKong };

// A feed over this is refused rather than read (measured sizes change with the hour, so every fetch counts). It
// only bounds the download: a feed streams through its reader as it arrives and nothing is sized from it. The
// largest feeds measured are Cleveland's and Calgary's, 1.6 to 1.8 MB (3 and 4 Dec 2026): 3 MB leaves them room to
// grow and keeps the longest fetch to about 20 s (the device took a 2 MB podcast feed in about 12 s).
constexpr size_t kFeedLimitBytes = 3 * 1024 * 1024;
// A per-stop answer is far smaller; over this something is wrong.
constexpr size_t kStopAnswerLimitBytes = 160 * 1024;

struct SystemInfo {
  System system;
  const char* key;       // settings.txt and the station list's file name: "nyc-subway"
  const char* name;      // "New York Subway"
  const char* place;     // "San Francisco Bay Area"; "" where the name says it
  Region region;
  Family family;
  Reader reader;
  Support support;
  MarkStyle mark;
  Zone zone;
  float latitude;        // the middle of where it runs, and how far it reaches from there, for "near"
  float longitude;
  uint16_t radiusKm;
  uint32_t measuredBytes;  // its largest measured answer (3 and 4 Dec 2026), uncompressed
  // Where the arrivals come from. {id} {line} {dir} {match} {feed} are the stop's fields, percent-encoded; {rbls}
  // (Vienna) is "stopId=" for each number of match and of the other direction's match.
  const char* endpoint;
  const char* credit;    // the line the Credits page shows
  // Not an official feed (NJ Transit: its website's own departure-board query, chosen for having no key or
  // sign-up): the set-up and the credits say it may stop working.
  bool unofficial = false;
};

int systemCount();
// The index-th system (0 .. systemCount() - 1), in the table's order: by region, then by name.
const SystemInfo& systemAt(int index);
// nullptr for None or a number not in the table.
const SystemInfo* findSystem(System system);
const SystemInfo* findSystem(const char* key);
const char* regionName(Region region);

// "/transit/nyc-subway.stn"; false when it does not fit.
bool stationListPath(const SystemInfo& info, char* out, size_t cap);
inline constexpr const char* kStationListFolder = "/transit";

// The fields of a stop a reader works from (the station list's S, L and D lines; cf::cosmos::Stop holds them).
struct StopSpec {
  const char* id = "";
  const char* line = "";
  const char* feed = "";
  const char* direction = "";
  const char* match = "";
  const char* ends = "";
  const char* otherDirection = "";
  const char* otherMatch = "";
  const char* otherEnds = "";
};

// The address to fetch a stop's arrivals from; false when it does not fit, or the stop lacks what it needs.
bool arrivalsUrl(const SystemInfo& info, const StopSpec& stop, char* out, size_t cap);
// The body to POST there (Entur's and NJ Transit's GraphQL queries); "" for the systems that GET. False when it
// does not fit.
bool arrivalsBody(const SystemInfo& info, const StopSpec& stop, char* out, size_t cap);
// The largest answer to accept.
size_t answerLimit(const SystemInfo& info);

// Great-circle distance in km (for "near": the weather place against a system or a station).
float distanceKm(float lat1, float lon1, float lat2, float lon2);
// The systems that reach within kNearKm of a place, nearest first (those the place is inside of: the smallest
// first); returns how many (at most max).
constexpr float kNearKm = 40.0f;
int nearSystems(float latitude, float longitude, const SystemInfo** out, int max);

// A local civil time in a zone as UTC epoch seconds (daylight saving by the zone's rule).
int64_t localToUtc(Zone zone, int year, int month, int day, int hour, int minute, int second);
// "2026-12-04 12:27:10", "2026-12-04T05:26:10" (no zone written) in the zone -> UTC. False when it does not parse.
bool parseLocalTime(Zone zone, const char* text, size_t length, int64_t& epoch);

}  // namespace cosmos::transit
