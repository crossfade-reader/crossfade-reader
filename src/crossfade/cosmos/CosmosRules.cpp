#include "CosmosRules.h"

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO || defined(CF_HOST_TEST)

#include <cstring>

#include "CosmosText.h"

namespace cf::cosmos::rules {

namespace {

// A fetch time that makes the data stale: unknown (0: never, or fetched without a clock), in the future (the clock
// moved back), or older than kStaleSeconds. Without a clock now, the age is unknown: this boot's attempt decides.
bool stale(const int64_t at, const Clock& clock) {
  if (clock.nowUtc <= 0) {
    return !clock.attemptedThisBoot || clock.msSinceAttempt >= static_cast<uint32_t>(kStaleSeconds * 1000);
  }
  return at <= 0 || at > clock.nowUtc || clock.nowUtc - at >= kStaleSeconds;
}

}  // namespace

bool wantsWeather(const Settings& s) { return s.location[0] != '\0'; }

bool wantsStop(const Settings& s, const int stop) {
  if (stop < 0 || stop >= kStops) return false;
  const Stop& st = s.stops[stop];
  if (!st.configured()) return false;
  const auto* info = ::cosmos::transit::findSystem(st.system);
  if (!info || info->support != ::cosmos::transit::Support::Ready) return false;
  // A GTFS-realtime stop is found in its feed by its stop_ids; the subway's feeds are per line group, so a
  // subway stop needs its line too.
  if (info->reader == ::cosmos::transit::Reader::GtfsRt && st.match[0] == '\0') return false;
  return st.system != ::cosmos::transit::System::NycSubway || st.line[0] != '\0';
}

bool wantsArrivals(const Settings& s) { return wantsStop(s, 0) || wantsStop(s, 1); }

bool wantsReading(const Settings& s, const bool haveKey) { return haveKey && s.birth.complete(); }

bool weatherStale(const Settings& s, const Cache& c, const Clock& clock) {
  if (!wantsWeather(s)) return false;
  if (!c.hasPlace || strcmp(c.placeQuery, s.location) != 0) return true;
  if (!c.hasWeather || c.weatherUnits != s.units) return true;
  return stale(c.weatherAt, clock);
}

bool stopStale(const Settings& s, const Cache& c, const int stop, const Clock& clock) {
  if (!wantsStop(s, stop)) return false;
  char key[sizeof(c.stopFor[0])];
  text::stopKey(s.stops[stop], key, sizeof(key));
  if (!c.hasStop[stop] || strcmp(c.stopFor[stop], key) != 0) return true;
  return stale(c.stopAt[stop], clock);
}

bool readingMissing(const Settings& s, const ReadingCache& r, const bool haveKey, const Clock& clock) {
  if (!wantsReading(s, haveKey) || clock.nowUtc <= 0) return false;
  char today[11];
  text::isoDate(clock.localDay, today, sizeof(today));
  char birth[sizeof(r.birthFor)];
  text::birthKey(s.birth, birth, sizeof(birth));
  const bool sameBirth = strcmp(r.birthFor, birth) == 0;
  return !(sameBirth && r.reading.valid() && strcmp(r.reading.date, today) == 0);  // today's is not here
}

bool readingDue(const Settings& s, const ReadingCache& r, const bool haveKey, const Clock& clock) {
  if (!readingMissing(s, r, haveKey, clock)) return false;
  char today[11];
  text::isoDate(clock.localDay, today, sizeof(today));
  char birth[sizeof(r.birthFor)];
  text::birthKey(s.birth, birth, sizeof(birth));
  const bool sameBirth = strcmp(r.birthFor, birth) == 0;
  // New birth details get a fresh try; the same ones at most kReadingTriesPerDay a day.
  if (sameBirth && strcmp(r.triedDay, today) == 0 && r.triesToday >= kReadingTriesPerDay) return false;
  return true;
}

Wanted wanted(const Settings& s, const ReadingCache& r, const bool haveKey, const Clock& clock, const uint8_t what,
              const bool calendarsSetUp) {
  Wanted w;
  w.weather = (what & kFetchWeather) && wantsWeather(s);
  for (int i = 0; i < kStops; ++i) w.stop[i] = (what & kFetchArrivals) && wantsStop(s, i);
  w.reading = (what & kFetchReading) &&
              (what == kFetchReading ? readingMissing(s, r, haveKey, clock) : readingDue(s, r, haveKey, clock));
  w.calendar = (what & kFetchCalendars) && calendarsSetUp;
  return w;
}

bool refreshDue(const Settings& s, const Cache& c, const ReadingCache& r, const bool haveKey, const Clock& clock) {
  const bool due = weatherStale(s, c, clock) || stopStale(s, c, 0, clock) || stopStale(s, c, 1, clock) ||
                   readingDue(s, r, haveKey, clock);
  if (!due) return false;
  if (clock.attemptedThisBoot && clock.msSinceAttempt < static_cast<uint32_t>(kRetrySeconds * 1000)) return false;
  // The saved attempt time spans restarts and sleep (when the clock is trusted).
  if (clock.nowUtc > 0 && c.attemptAt > 0 && c.attemptAt <= clock.nowUtc && clock.nowUtc - c.attemptAt < kRetrySeconds) {
    return false;
  }
  return true;
}

}  // namespace cf::cosmos::rules

#endif  // CROSSFADE_AUDIO || CF_HOST_TEST
