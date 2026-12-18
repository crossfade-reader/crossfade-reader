#pragma once

// The Cosmos data's internal state (src/crossfade/cosmos): the settings, what the fetches brought, the day's reading
// and what updateLocal() computed. Plain data, no Arduino: the host tests build it (test/cosmos). CosmosData.h is
// the public side; CosmosStore.cpp holds one State and serves the get functions from it under a lock.

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO || defined(CF_HOST_TEST)

#include <CosmosEphemeris.h>
#include <CosmosHoroscope.h>
#include <CosmosSkyCache.h>
#include <CosmosSummary.h>
#include <CosmosTransit.h>
#include <TransitSystems.h>
#include <CosmosWeather.h>

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace cf::cosmos {

constexpr int kStops = 2;

// A stop as the set-up screens save it: a station, one of its lines and one of that line's directions, each with
// what the system's reader needs (the station list's S, L and D lines: scripts/transit/stnfile.py says what the
// fields mean to each reader). The other direction of the same line is kept beside it where the line has one, for
// the tile's second page.
struct Stop {
  ::cosmos::transit::System system = ::cosmos::transit::System::None;
  char id[48] = {};         // the station's id for the reader: GTFS parent stop ("127"), TfL StopPoint id
  char name[40] = {};       // "Times Sq-42 St"
  char line[40] = {};       // the reader's line filter ("F", "victoria"); empty for every line
  char lineName[40] = {};   // "8 Av Express"; empty for a stop saved before 5m
  char mark[5] = {};        // the line's short code for its mark ("A", "BAB")
  char feed[12] = {};       // New York: the line group's feed ("-ace")
  char direction[16] = {};  // the direction's value for the reader: "N", "inbound", "Northbound"; may be empty
  char towards[28] = {};    // its row's name, shown as "to <towards>": "Manhattan"
  char match[120] = {};     // GTFS-realtime: the direction's stop_ids ("R16N"); Vienna: RBL numbers; ...
  char ends[160] = {};      // where the direction's trains end, when that is what tells them apart
  char otherDirection[16] = {};
  char otherTowards[28] = {};
  char otherMatch[120] = {};
  char otherEnds[160] = {};

  bool configured() const { return system != ::cosmos::transit::System::None && id[0] != '\0'; }
  ::cosmos::transit::StopSpec spec() const {
    ::cosmos::transit::StopSpec s;
    s.id = id;
    s.line = line;
    s.feed = feed;
    s.direction = direction;
    s.match = match;
    s.ends = ends;
    s.otherDirection = otherDirection;
    s.otherMatch = otherMatch;
    s.otherEnds = otherEnds;
    return s;
  }
};

// settings.txt. (Builds before 6c also kept a star sign, "sign=", for the built-in sign line: such a line is skipped.)
struct Settings {
  char location[40] = {};     // a US ZIP code or a place name
  char units = 'F';           // 'F' or 'C'
  Stop stops[kStops];
  ::cosmos::horoscope::Birth birth;
};

// cache.bin: the last answers, each with its fetch time. Plain data: saved as bytes behind a header.
// F: the forecast's layout. Cache is this build's; CacheFiveDays is cache.bin's layout before 7b3 (its forecast held
// five days), read once and widened (CosmosStore.cpp, cache::fromFiveDays()).
template <class F>
struct CacheOf {
  // The place the location last resolved to.
  char placeQuery[40] = {};
  char placeName[32] = {};
  double latitude = 0;
  double longitude = 0;
  bool hasPlace = false;

  int64_t weatherAt = 0;  // UTC of the fetch (0: never, or no clock)
  bool hasWeather = false;
  char weatherUnits = 'F';  // the units the forecast is in
  int32_t utcOffset = 0;    // the place's, from the forecast
  F forecast;

  int64_t airAt = 0;
  bool hasAir = false;
  ::cosmos::weather::Air air;

  int64_t stopAt[kStops] = {};
  bool hasStop[kStops] = {};
  char stopFor[kStops][40] = {};  // stopKey() of the stop each list was fetched for
  ::cosmos::transit::Arrivals arrivals[kStops];
  ::cosmos::transit::Arrivals opposite[kStops];  // the subway's other direction

  int64_t attemptAt = 0;  // UTC of the last refresh attempt (0: unknown)
};
using Cache = CacheOf<::cosmos::weather::Forecast>;
using CacheFiveDays = CacheOf<::cosmos::weather::ForecastOf<5>>;

namespace cache {
// A cache.bin from before 7b3 in this build's layout: every part as it was, its five days the first five (the others
// absent until the next update).
inline void fromFiveDays(const CacheFiveDays& in, Cache& out) {
  // Field by field (no whole-struct temporary on the stack: the cache is a few KB).
  memcpy(out.placeQuery, in.placeQuery, sizeof(out.placeQuery));
  memcpy(out.placeName, in.placeName, sizeof(out.placeName));
  out.latitude = in.latitude;
  out.longitude = in.longitude;
  out.hasPlace = in.hasPlace;
  out.weatherAt = in.weatherAt;
  out.hasWeather = in.hasWeather;
  out.weatherUnits = in.weatherUnits;
  out.utcOffset = in.utcOffset;
  ::cosmos::weather::widen(in.forecast, out.forecast);
  out.airAt = in.airAt;
  out.hasAir = in.hasAir;
  out.air = in.air;
  for (int i = 0; i < kStops; ++i) {
    out.stopAt[i] = in.stopAt[i];
    out.hasStop[i] = in.hasStop[i];
    memcpy(out.stopFor[i], in.stopFor[i], sizeof(out.stopFor[i]));
    out.arrivals[i] = in.arrivals[i];
    out.opposite[i] = in.opposite[i];
  }
  out.attemptAt = in.attemptAt;
}
}  // namespace cache

// reading.bin: the day's personal reading and the birth details it is for.
struct ReadingCache {
  ::cosmos::horoscope::Reading reading;
  char birthFor[64] = {};  // birthKey() of the details it was fetched for
  char triedDay[11] = {};  // local date of the last attempt, "2026-12-02"
  uint8_t triesToday = 0;
  int64_t fetchedAt = 0;  // UTC
};

// What updateLocal() computed.
struct LocalSky {
  int64_t at = 0;  // UTC the positions are for (0: never)
  int32_t localDay = 0;
  ::cosmos::ephemeris::Sky positions{};
  ::cosmos::ephemeris::SkyEvents events{};
  int64_t nextNew = 0;
  int64_t nextFull = 0;
  int64_t nextFirstQuarter = 0;
  int64_t nextLastQuarter = 0;
};

// Everything the get functions read. Lives in PSRAM (about 12 KB).
struct State {
  bool loaded = false;
  Settings settings;
  Cache cache;
  ReadingCache reading;
  ::cosmos::summary::Summary summary;
  bool hasSummary = false;
  LocalSky local;
  bool haveKey = false;  // a FreeAstroAPI key is saved (the key itself is never kept here)
};

}  // namespace cf::cosmos

#endif  // CROSSFADE_AUDIO || CF_HOST_TEST
