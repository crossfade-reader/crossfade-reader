#include "CosmosSnapshot.h"

#include <TransitReaders.h>

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO || defined(CF_HOST_TEST)

#include <strings.h>

#include <cmath>
#include <cstdio>
#include <cstring>

#include "CosmosRules.h"
#include "CosmosStations.h"
#include "CosmosText.h"

namespace cf::cosmos::snapshot {

namespace eph = ::cosmos::ephemeris;
namespace wx = ::cosmos::weather;
using ::cosmos::transit::System;

static_assert(Weather::kHours == wx::Forecast::kHours, "the public hours mirror the forecast's slots");
static_assert(Weather::kDays == wx::Forecast::kDays, "the public days mirror the forecast's");
static_assert(Weather::kNext == wx::Forecast::kNext, "the public next hours mirror the forecast's");
static_assert(Arrivals::kMax == ::cosmos::transit::Arrivals::kMax, "the public arrivals mirror the parser's");
static_assert(Reading::kTransits == ::cosmos::horoscope::Reading::kTransits, "the public transits mirror the parser's");
static_assert(Reading::Transit::kSupport == ::cosmos::horoscope::Transit::kSupport, "the public tips mirror the parser's");
static_assert(sizeof(Reading::Transit::main) == sizeof(::cosmos::horoscope::Transit::main), "the whole explanation fits");
static_assert(Reading::kBlurbs == ::cosmos::summary::Summary::kBlurbs, "the public blurbs mirror the summary's");
static_assert(sizeof(Reading::blurbs[0]) >= ::cosmos::summary::Summary::kBlurbBytes, "a whole blurb fits");
static_assert(sizeof(Reading::paragraph) >= ::cosmos::summary::Summary::kParagraphBytes, "a whole paragraph fits");
static_assert(Sky::kStations == eph::kPlanetCount, "one station per planet");

namespace {

uint32_t epoch32(const int64_t t) { return t <= 0 ? 0u : t > 0xFFFFFFFFLL ? 0xFFFFFFFFu : static_cast<uint32_t>(t); }

void copy(char* out, const size_t cap, const char* in) { snprintf(out, cap, "%s", in ? in : ""); }

// The weather in the cache is for the location set now.
bool weatherHere(const State& s) {
  const Cache& c = s.cache;
  return rules::wantsWeather(s.settings) && c.hasPlace && strcmp(c.placeQuery, s.settings.location) == 0;
}

bool stopHere(const State& s, const int stop) {
  if (stop < 0 || stop >= kStops || !rules::wantsStop(s.settings, stop) || !s.cache.hasStop[stop]) return false;
  char key[sizeof(s.cache.stopFor[0])];
  text::stopKey(s.settings.stops[stop], key, sizeof(key));
  return strcmp(s.cache.stopFor[stop], key) == 0;
}

bool readingHere(const State& s) {
  if (!s.hasSummary || !s.reading.reading.valid()) return false;
  char birth[sizeof(s.reading.birthFor)];
  text::birthKey(s.settings.birth, birth, sizeof(birth));
  return s.settings.birth.complete() && strcmp(s.reading.birthFor, birth) == 0;
}

int dayOfYear(const int64_t localSeconds) {
  const int32_t days = text::dayNumber(localSeconds);
  int y = 0, m = 0, d = 0;
  text::civilFromDays(days, y, m, d);
  // 1-366: the days of the months before, then the day of the month.
  static const int kCum[12] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334};
  const bool leap = (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
  return kCum[m - 1] + d + (leap && m > 2 ? 1 : 0);
}

void copyArrivals(const ::cosmos::transit::Arrivals& in, uint32_t* times, char (*routes)[12], uint8_t& count) {
  count = in.count > Arrivals::kMax ? Arrivals::kMax : in.count;
  for (int i = 0; i < count; ++i) {
    times[i] = epoch32(in.times[i]);
    copy(routes[i], sizeof(routes[i]), in.routes[i]);
  }
}

}  // namespace

Condition conditionOf(const int wmoCode) {
  switch (wx::kindForCode(wmoCode)) {
    case wx::Kind::Clear:
      return Condition::Clear;
    case wx::Kind::MostlyClear:
      return Condition::MostlyClear;
    case wx::Kind::PartlyCloudy:
      return Condition::PartlyCloudy;
    case wx::Kind::Cloudy:
      return Condition::Cloudy;
    case wx::Kind::Fog:
      return Condition::Fog;
    case wx::Kind::Drizzle:
      return Condition::Drizzle;
    case wx::Kind::Rain:
      return Condition::Rain;
    case wx::Kind::HeavyRain:
      return Condition::HeavyRain;
    case wx::Kind::FreezingRain:
      return Condition::FreezingRain;
    case wx::Kind::Snow:
      return Condition::Snow;
    case wx::Kind::Showers:
      return Condition::Showers;
    case wx::Kind::SnowShowers:
      return Condition::SnowShowers;
    case wx::Kind::Thunder:
      return Condition::Thunder;
    case wx::Kind::Unknown:
      break;
  }
  return Condition::Unknown;
}

bool makeWeather(const State& s, const bool clock12, Weather& out) {
  out = Weather{};
  const Cache& c = s.cache;
  if (!weatherHere(s) || !c.hasWeather || !c.forecast.valid) return false;
  const wx::Forecast& f = c.forecast;
  copy(out.place, sizeof(out.place), c.placeName);
  out.units = c.weatherUnits == 'C' ? 'C' : 'F';
  out.temperature = f.temperature;
  out.feelsLike = f.feelsLike;
  out.high = f.high;
  out.low = f.low;
  out.wmoCode = f.code;
  out.condition = conditionOf(f.code);
  out.windSpeed = f.windSpeed;
  out.windFrom = f.windFrom;
  if (f.windFrom >= 0) copy(out.windPoint, sizeof(out.windPoint), wx::compassPoint(f.windFrom));
  out.humidity = f.humidity;
  out.rainChance = f.rainChance;
  wx::daySummary(f, out.units, clock12, out.summary, sizeof(out.summary));
  for (int i = 0; i < wx::Forecast::kHours; ++i) {
    const auto& h = f.hours[i];
    if (h.hour < 0) continue;
    Weather::Hour& o = out.hours[out.hourCount++];
    o.hour = h.hour;
    o.temperature = h.temperature;
    o.condition = conditionOf(h.code);
    o.rainChance = h.rainChance;
  }
  // The next hours stop at the first one missing: they are shown side by side as "the next hours".
  for (int i = 0; i < wx::Forecast::kNext; ++i) {
    const auto& h = f.next[i];
    if (h.hour < 0) break;
    Weather::Hour& o = out.next[out.nextCount++];
    o.hour = h.hour;
    o.temperature = h.temperature;
    o.condition = conditionOf(h.code);
    o.rainChance = h.rainChance;
  }
  for (int i = 0; i < wx::Forecast::kDays; ++i) {
    const auto& d = f.days[i];
    if (d.weekday < 0) continue;
    Weather::Day& o = out.days[out.dayCount++];
    o.weekday = d.weekday;
    o.high = d.high;
    o.low = d.low;
    o.condition = conditionOf(d.code);
  }
  out.utcOffset = c.utcOffset;
  out.asOf = epoch32(c.weatherAt);
  return true;
}

bool makeSun(const State& s, Sun& out) {
  out = Sun{};
  const Cache& c = s.cache;
  if (!weatherHere(s) || !c.hasWeather) return false;
  out.sunrise = c.forecast.sunrise;
  out.sunset = c.forecast.sunset;
  if (out.sunrise >= 0 && out.sunset > out.sunrise) {
    out.dayLength = static_cast<int16_t>(out.sunset - out.sunrise);
  } else if (c.weatherAt > 0) {
    out.dayLength = static_cast<int16_t>(wx::dayLengthMinutes(c.latitude, dayOfYear(c.weatherAt + c.utcOffset)));
  }
  out.utcOffset = c.utcOffset;
  out.asOf = epoch32(c.weatherAt);
  return out.sunrise >= 0 || out.sunset >= 0 || out.dayLength >= 0;
}

bool makeAir(const State& s, Air& out) {
  out = Air{};
  const Cache& c = s.cache;
  if (!weatherHere(s)) return false;
  bool any = false;
  if (c.hasAir && c.air.valid) {
    out.aqi = c.air.aqi;
    out.band = static_cast<uint8_t>(wx::aqiBand(c.air.aqi));
    out.pm25Tenths = c.air.pm25Tenths;
    out.ozone = c.air.ozone;
    out.asOf = epoch32(c.airAt);
    any = true;
  }
  if (c.hasWeather) {
    for (int h = 0; h < wx::Forecast::kDayHours; ++h) {
      const auto& d = c.forecast.today[h];
      if (!d.valid || d.uvTenths == 0xFF) continue;
      if (d.uvTenths > out.uvPeakTenths) {
        out.uvPeakTenths = d.uvTenths;
        out.uvPeakHour = static_cast<int8_t>(h);
      }
    }
    any = any || out.uvPeakTenths >= 0;
  }
  return any;
}

bool makeMoon(const State& s, Moon& out) {
  out = Moon{};
  const LocalSky& l = s.local;
  if (l.at <= 0) return false;
  out.phase = static_cast<MoonPhase>(l.positions.phase);
  out.illumination = l.positions.moonIllumination;
  out.sign = eph::signOf(l.positions.moonLongitude);
  out.nextNew = epoch32(l.nextNew);
  out.nextFull = epoch32(l.nextFull);
  out.nextFirstQuarter = epoch32(l.nextFirstQuarter);
  out.nextLastQuarter = epoch32(l.nextLastQuarter);
  out.at = epoch32(l.at);
  return true;
}

bool makeSky(const State& s, Sky& out) {
  out = Sky{};
  const LocalSky& l = s.local;
  if (l.at <= 0) return false;
  out.sunSign = eph::signOf(l.positions.sunLongitude);
  out.moonSign = eph::signOf(l.positions.moonLongitude);
  out.mercurySign = eph::signOf(l.positions.mercuryLongitude);
  out.venusSign = eph::signOf(l.positions.venusLongitude);
  out.retrograde = l.events.retrograde;
  out.stationCount = l.events.stationCount > Sky::kStations ? Sky::kStations : l.events.stationCount;
  for (int i = 0; i < out.stationCount; ++i) {
    out.stations[i].planet = static_cast<uint8_t>(l.events.stations[i].planet);
    out.stations[i].retrograde = l.events.stations[i].retrograde;
    out.stations[i].at = epoch32(l.events.stations[i].at);
  }
  out.nextLunarFull = l.events.nextLunar.full;
  out.nextLunarAt = epoch32(l.events.nextLunar.at);
  out.at = epoch32(l.at);
  return true;
}

bool makeStop(const State& s, const int stop, Arrivals& out) {
  out = Arrivals{};
  if (stop < 0 || stop >= kStops || !rules::wantsStop(s.settings, stop)) return false;
  const Stop& st = s.settings.stops[stop];
  const bool fetched = stopHere(s, stop);
  out.fetched = fetched;
  out.system = static_cast<TransitSystem>(st.system);
  const auto* info = ::cosmos::transit::findSystem(st.system);
  using ::cosmos::transit::MarkStyle;
  const MarkStyle style = info ? info->mark : MarkStyle::None;
  out.markStyle = static_cast<uint8_t>(style);
  copy(out.stopName, sizeof(out.stopName), st.name[0] ? st.name : st.id);
  copy(out.line, sizeof(out.line), st.line);
  copy(out.mark, sizeof(out.mark), st.mark);
  // Beside the direction a tile writes the line shortly: the subway's letter ("A · to Manhattan"). London's comes
  // from the feed's own name for the line (CfTilePlans.h's lineName()). Where the mark is the plain bar it already
  // says the line's code, and the room goes to the station's name and the direction.
  if (style == MarkStyle::Disc) copy(out.lineLabel, sizeof(out.lineLabel), st.mark[0] ? st.mark : st.line);
  copy(out.towards, sizeof(out.towards), st.towards[0] ? st.towards : st.direction);
  if (fetched) copyArrivals(s.cache.arrivals[stop], out.times, out.routes, out.count);
  const bool tfl = info && info->reader == ::cosmos::transit::Reader::Tfl;
  // The other direction, where the same answer holds it. (A London answer saved before 5j was not read for the
  // other bound: its list has no time.)
  if (info && ::cosmos::transit::readsOtherDirection(*info, st.spec()) &&
      (!tfl || !fetched || s.cache.opposite[stop].serverTime > 0)) {
    const char* other = st.otherTowards[0] ? st.otherTowards : st.otherDirection;
    copy(out.otherTowards, sizeof(out.otherTowards), other);
    if (fetched) copyArrivals(s.cache.opposite[stop], out.otherTimes, out.otherRoutes, out.otherCount);
    out.hasOther = true;
  }
  if (fetched) {
    out.serverTime = epoch32(s.cache.arrivals[stop].serverTime);
    out.asOf = epoch32(s.cache.stopAt[stop]);
  }
  return true;
}

bool makeArrivals(const State& s, const int stop, Arrivals& out) {
  if (makeStop(s, stop, out) && out.fetched) return true;
  out = Arrivals{};
  return false;
}

uint8_t signOfKey(const char* key) {
  static const char* const kKeys[12] = {"aries", "taurus", "gemini",      "cancer",    "leo",      "virgo",
                                        "libra", "scorpio", "sagittarius", "capricorn", "aquarius", "pisces"};
  if (!key) return Reading::kNoSign;
  for (int i = 0; i < 12; ++i) {
    if (strcasecmp(key, kKeys[i]) == 0) return static_cast<uint8_t>(i);
  }
  return Reading::kNoSign;
}

ReadingState readingState(const State& s, const int32_t localDay) {
  // A saved reading for these birth details is shown on its day, with or without a key (the key is only needed to
  // fetch). Without a clock (localDay 0) the last one is shown.
  if (readingHere(s)) {
    if (localDay > 0) {
      char today[11];
      text::isoDate(localDay, today, sizeof(today));
      if (strcmp(s.reading.reading.date, today) != 0) return ReadingState::OtherDay;
    }
    return ReadingState::Shown;
  }
  if (!s.haveKey) return ReadingState::NoKey;
  if (!s.settings.birth.complete()) return ReadingState::NoBirth;
  if (!s.hasSummary || !s.reading.reading.valid()) return ReadingState::NotFetched;
  return ReadingState::OtherBirth;
}

bool adoptReading(State& s, const bool ok) {
  if (ok && s.reading.reading.valid()) {
    ::cosmos::summary::summarize(s.reading.reading, s.summary);
    s.hasSummary = true;
    return true;
  }
  s.reading = ReadingCache{};
  s.hasSummary = false;
  return false;
}

void readingText(const Reading& r, const char* tipFormat, ReadingText& out) {
  out = ReadingText{};
  if (r.theme[0]) out.parts[out.count++] = r.theme;
  if (r.paragraph[0]) {
    out.parts[out.count++] = r.paragraph;
  } else if (r.blurbCount > 0 && r.blurbs[0][0]) {
    out.parts[out.count++] = r.blurbs[0];
  }
  if (r.tip[0]) {
    snprintf(out.tip, sizeof(out.tip), tipFormat ? tipFormat : "%s", r.tip);
    out.parts[out.count++] = out.tip;
  }
}

void transitTitle(const char* label, char* out, const size_t cap) {
  if (cap == 0) return;
  snprintf(out, cap, "%s", label ? label : "");
  for (char* c = out + (out[0] ? 1 : 0); *c; ++c) {
    if (*c >= 'A' && *c <= 'Z' && c[-1] == ' ') *c = static_cast<char>(*c - 'A' + 'a');
  }
  // The natal point keeps its capitals: every word after "natal".
  char* natal = strstr(out, " natal ");
  for (char* c = natal ? natal + 7 : nullptr; c && *c; ++c) {
    if (*c >= 'a' && *c <= 'z' && c[-1] == ' ') *c = static_cast<char>(*c - 'a' + 'A');
  }
}

bool makeReading(const State& s, const int32_t localDay, Reading& out) {
  out = Reading{};
  if (readingState(s, localDay) != ReadingState::Shown) return false;
  const auto& r = s.reading.reading;
  copy(out.date, sizeof(out.date), r.date);
  out.sign = signOfKey(r.sign);
  copy(out.theme, sizeof(out.theme), r.theme);
  for (int i = 0; i < Reading::kKeywords && i < ::cosmos::horoscope::Reading::kKeywords; ++i) {
    copy(out.keywords[i], sizeof(out.keywords[i]), r.keywords[i]);
  }
  for (int i = 0; i < Reading::kScores; ++i) out.scores[i] = r.scores[i];
  const auto& sum = s.summary;
  out.blurbCount = sum.blurbCount > Reading::kBlurbs ? Reading::kBlurbs : sum.blurbCount;
  for (int i = 0; i < out.blurbCount; ++i) copy(out.blurbs[i], sizeof(out.blurbs[i]), sum.blurbs[i]);
  copy(out.paragraph, sizeof(out.paragraph), sum.paragraph);
  copy(out.tip, sizeof(out.tip), sum.tip);
  out.transitCount = r.transitCount > Reading::kTransits ? Reading::kTransits : r.transitCount;
  for (int i = 0; i < out.transitCount; ++i) {
    const auto& t = r.transits[i];
    Reading::Transit& o = out.transits[i];
    copy(o.label, sizeof(o.label), t.label);
    copy(o.planet, sizeof(o.planet), t.planet);
    copy(o.aspect, sizeof(o.aspect), t.aspect);
    copy(o.natal, sizeof(o.natal), t.natal);
    o.score = static_cast<uint8_t>(t.score < 0 ? 0 : t.score > 100 ? 100 : std::lround(t.score));
    o.exactAt = epoch32(t.exactAt);
    ::cosmos::summary::condense(t.main, o.why, sizeof(o.why));
    copy(o.main, sizeof(o.main), t.main);
    for (int k = 0; k < Reading::Transit::kSupport; ++k) copy(o.support[k], sizeof(o.support[k]), t.support[k]);
  }
  out.asOf = epoch32(s.reading.fetchedAt);
  return true;
}

bool configured(const State& s, const Kind kind) {
  switch (kind) {
    case Kind::Weather:
    case Kind::Sun:
    case Kind::Air:
      return rules::wantsWeather(s.settings);
    case Kind::Moon:
    case Kind::Sky:
      return true;
    case Kind::Arrivals:
      return rules::wantsArrivals(s.settings);
    case Kind::Reading:
      return rules::wantsReading(s.settings, s.haveKey);
    case Kind::Count:
      break;
  }
  return false;
}

uint32_t fetchedAt(const State& s, const Kind kind) {
  const Cache& c = s.cache;
  switch (kind) {
    case Kind::Weather:
    case Kind::Sun:
      return weatherHere(s) && c.hasWeather ? epoch32(c.weatherAt) : 0;
    case Kind::Air:
      return weatherHere(s) && c.hasAir ? epoch32(c.airAt) : 0;
    case Kind::Moon:
    case Kind::Sky:
      return epoch32(s.local.at);
    case Kind::Arrivals: {
      uint32_t oldest = 0;
      bool any = false;
      for (int i = 0; i < kStops; ++i) {
        if (!rules::wantsStop(s.settings, i)) continue;
        const uint32_t at = stopHere(s, i) ? epoch32(c.stopAt[i]) : 0;
        if (at == 0) return 0;
        oldest = !any || at < oldest ? at : oldest;
        any = true;
      }
      return oldest;
    }
    case Kind::Reading:
      return readingHere(s) ? epoch32(s.reading.fetchedAt) : 0;
    case Kind::Count:
      break;
  }
  return 0;
}

bool computeLocal(LocalSky& local, eph::SkyCache& skyCache, const int64_t now, const int32_t localDay,
                  bool& skyChanged) {
  skyChanged = false;
  if (now <= 0) return false;
  skyChanged = eph::refresh(skyCache, now, false);
  constexpr int64_t kRecompute = 15 * 60;
  const bool due = local.at <= 0 || now < local.at || now - local.at >= kRecompute || local.localDay != localDay ||
                   skyChanged;
  if (!due) return false;
  local.at = now;
  local.localDay = localDay;
  local.positions = eph::compute(now);
  local.events = eph::eventsFrom(skyCache, now, 30);
  // The next new and full moons are searched again once they pass (or when the clock jumped back a lot).
  constexpr int64_t kLunarMonth = 30 * 86400LL;
  if (local.nextNew <= now || local.nextNew - now > kLunarMonth) local.nextNew = eph::nextPhase(now, false).at;
  if (local.nextFull <= now || local.nextFull - now > kLunarMonth) local.nextFull = eph::nextPhase(now, true).at;
  if (local.nextFirstQuarter <= now || local.nextFirstQuarter - now > kLunarMonth) {
    local.nextFirstQuarter = eph::nextQuarter(now, false);
  }
  if (local.nextLastQuarter <= now || local.nextLastQuarter - now > kLunarMonth) {
    local.nextLastQuarter = eph::nextQuarter(now, true);
  }
  return true;
}

}  // namespace cf::cosmos::snapshot

#endif  // CROSSFADE_AUDIO || CF_HOST_TEST
