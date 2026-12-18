#pragma once

// When the Cosmos data wants the network, as pure functions of the settings, the caches and the clock (host-tested
// in test/cosmos). CosmosStore.cpp and CosmosFetch.cpp apply them.

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO || defined(CF_HOST_TEST)

#include <cstdint>

#include "CosmosData.h"
#include "CosmosModel.h"

namespace cf::cosmos::rules {

// Weather and arrivals older than this make refreshDue() true (Home asks when it opens and the data is over an
// hour old).
constexpr int64_t kStaleSeconds = 60 * 60;
// No new attempt this soon after the last one (a failed refresh is not retried on every visit to Home).
constexpr int64_t kRetrySeconds = 10 * 60;
// FreeAstroAPI's free plan allows 80 calls a day; WriteInk tries at most three times a day.
constexpr uint8_t kReadingTriesPerDay = 3;

struct Clock {
  int64_t nowUtc = 0;           // 0: no trusted clock
  int32_t localDay = 0;         // today's local day number (valid with nowUtc)
  uint32_t msSinceAttempt = 0;  // since this boot's last attempt (when attemptedThisBoot)
  bool attemptedThisBoot = false;
};

bool wantsWeather(const Settings& s);
bool wantsStop(const Settings& s, int stop);
bool wantsArrivals(const Settings& s);
// The personal reading needs a complete birth (date and city) and a key.
bool wantsReading(const Settings& s, bool haveKey);

// The weather (place, forecast and air) needs fetching: never fetched, for another location or units, or stale.
bool weatherStale(const Settings& s, const Cache& c, const Clock& clock);
// A stop's arrivals need fetching: never fetched, for another stop, or stale.
bool stopStale(const Settings& s, const Cache& c, int stop, const Clock& clock);
// Today's reading is missing (another day, other birth details), and today's tries are not used up. Needs a clock
// (the reading is per local day): false without one.
bool readingDue(const Settings& s, const ReadingCache& r, bool haveKey, const Clock& clock);

// Today's reading is missing (another day, other birth details), whatever today's tries: what the Horoscope page's
// own Update asks for (rc4: a tap tries whenever today's reading is not here; the limit above keeps the automatic
// refreshes from asking again and again). Needs a clock: false without one.
bool readingMissing(const Settings& s, const ReadingCache& r, bool haveKey, const Clock& clock);

// What a refresh that asks for `what` (CosmosData.h kFetch*: a page's own part alone, or all for Home and the
// automatic refresh) fetches now. calendarsSetUp: the calendars have an address to fetch (calendar::configured()).
// The reading: a page's Update for it alone (what == kFetchReading) whenever today's is missing, anything else only
// while today's tries last (readingDue()).
struct Wanted {
  bool weather = false;
  bool stop[kStops] = {false, false};
  bool reading = false;
  bool calendar = false;
  bool any() const { return weather || stop[0] || stop[1] || reading || calendar; }
};
Wanted wanted(const Settings& s, const ReadingCache& r, bool haveKey, const Clock& clock, uint8_t what,
              bool calendarsSetUp);

// Home should refresh now: something above is due, and no attempt in the last kRetrySeconds (the saved attempt time
// spans restarts; without a clock, this boot's attempt counts instead, once per kStaleSeconds of uptime).
bool refreshDue(const Settings& s, const Cache& c, const ReadingCache& r, bool haveKey, const Clock& clock);

}  // namespace cf::cosmos::rules

#endif  // CROSSFADE_AUDIO || CF_HOST_TEST
