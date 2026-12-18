// The pure halves of src/crossfade/cosmos: the settings file, the refresh rules, the public structs made from the
// state, and updateLocal()'s sky. The SD card, Wi-Fi and the lock are the firmware's (CosmosStore.cpp,
// CosmosFetch.cpp) and are not built here.
#include <CosmosEphemeris.h>
#include <CosmosHoroscope.h>
#include <CosmosSummary.h>
#include <gtest/gtest.h>

#include <cstring>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "crossfade/cosmos/CosmosBlob.h"
#include "crossfade/cosmos/CosmosData.h"
#include "crossfade/cosmos/CosmosModel.h"
#include "crossfade/cosmos/CosmosRules.h"
#include "crossfade/cosmos/CosmosSnapshot.h"
#include "crossfade/cosmos/CosmosStations.h"
#include "crossfade/cosmos/CosmosText.h"

using namespace cf::cosmos;
using ::cosmos::transit::System;

namespace {

std::string fileText(const std::string& name) {
  std::ifstream file(std::string(COSMOS_TEST_DIR) + "/" + name, std::ios::binary);
  EXPECT_TRUE(file.good()) << name;
  std::stringstream text;
  text << file.rdbuf();
  return text.str();
}

// 2 Dec 2026 15:15 New York (20:15 UTC), the live forecast's moment.
constexpr int64_t kNow = 1796242500;

Settings newYork() {
  Settings s;
  snprintf(s.location, sizeof(s.location), "10036");
  s.units = 'F';
  return s;
}

// A state whose weather is the live Open-Meteo answer for New York, fetched at kNow (the place: Times Square).
std::unique_ptr<State> stateWithWeather() {
  auto s = std::make_unique<State>();
  s->loaded = true;
  s->settings = newYork();
  Cache& c = s->cache;
  snprintf(c.placeQuery, sizeof(c.placeQuery), "10036");
  snprintf(c.placeName, sizeof(c.placeName), "New York");
  c.latitude = 40.7580;
  c.longitude = -73.9855;
  c.hasPlace = true;
  ::cosmos::weather::ForecastParser parser;
  const std::string body = fileText("live/open-meteo-forecast.json");
  parser.feed(body.data(), body.size());
  EXPECT_TRUE(parser.result().valid);
  c.forecast = parser.result();
  int32_t offset = 0;
  parser.utcOffsetSeconds(offset);
  c.utcOffset = offset;
  c.hasWeather = true;
  c.weatherUnits = 'F';
  c.weatherAt = kNow;
  ::cosmos::weather::AirParser air;
  const std::string airBody = fileText("live/open-meteo-air.json");
  air.feed(airBody.data(), airBody.size());
  c.air = air.result();
  c.hasAir = true;
  c.airAt = kNow;
  return s;
}

rules::Clock clockAt(const int64_t now) {
  rules::Clock clock;
  clock.nowUtc = now;
  clock.localDay = text::dayNumber(now - 5 * 3600);
  return clock;
}

}  // namespace

// --- The settings file -----------------------------------------------------------------------------------------

TEST(CosmosData, SettingsRoundTrip) {
  Settings s = newYork();
  s.units = 'C';
  stations::apply(s.stops[0], stations::at(System::NycSubway, 0));
  s.stops[1].system = System::London;
  snprintf(s.stops[1].id, sizeof(s.stops[1].id), "940GZZLUOXC");
  snprintf(s.stops[1].line, sizeof(s.stops[1].line), "victoria");
  s.birth.year = 1985;
  s.birth.month = 3;
  s.birth.day = 14;
  s.birth.hour = 12;
  s.birth.minute = 0;
  snprintf(s.birth.city, sizeof(s.birth.city), "New York");
  char text[2048];
  const size_t n = text::formatSettings(s, text, sizeof(text));
  ASSERT_GT(n, 0u);
  Settings back;
  EXPECT_GT(text::parseSettings(text, n, back), 20);
  EXPECT_EQ(strstr(text, "sign="), nullptr);  // 6c: no star sign is kept (the built-in sign line is gone)
  EXPECT_STREQ(back.location, "10036");
  EXPECT_EQ(back.units, 'C');
  EXPECT_EQ(back.stops[0].system, System::NycSubway);
  EXPECT_STREQ(back.stops[0].id, "127");
  EXPECT_STREQ(back.stops[0].line, "1");
  EXPECT_STREQ(back.stops[0].direction, "N");
  EXPECT_STREQ(back.stops[0].towards, "Uptown");
  EXPECT_EQ(back.stops[1].system, System::London);
  EXPECT_STREQ(back.stops[1].line, "victoria");
  EXPECT_EQ(back.birth.year, 1985);
  EXPECT_EQ(back.birth.hour, 12);
  EXPECT_STREQ(back.birth.city, "New York");
  EXPECT_TRUE(back.birth.complete());
  // Too small a buffer: nothing, not half a file.
  EXPECT_EQ(text::formatSettings(s, text, 40), 0u);
}

TEST(CosmosData, ReadsAWriteInkSettingsFile) {
  const char* writeink =
      "sign=11\r\nlocation=Saint Paul\nunits=F\nstop.system=2\nstop.id=308209\nstop.line=B67\n"
      "second.system=3\nsecond.id=940GZZLUKSX\nsecond.name=King's Cross\nquoteEvery=1\ndeck=angelic\nshow=63\n"
      "birth.year=1985\nbirth.month=13\nbirth.hour=-1\n  birth.city = Leeds\n# a comment=x\nnot a line\n";
  Settings s;
  text::parseSettings(writeink, strlen(writeink), s);
  EXPECT_STREQ(s.location, "Saint Paul");
  EXPECT_EQ(s.stops[0].system, System::None);  // WriteInk's NYC bus is left out
  EXPECT_FALSE(s.stops[0].configured());
  EXPECT_EQ(s.stops[1].system, System::London);
  EXPECT_STREQ(s.stops[1].name, "King's Cross");
  EXPECT_EQ(s.birth.month, 0);  // out of range
  EXPECT_EQ(s.birth.hour, -1);
  EXPECT_STREQ(s.birth.city, " Leeds");  // the value is kept as written after '='
}

// 6c: a file from a build that showed the built-in sign line (a star sign chosen, nothing else) reads as nothing set
// up: no reading, no crash. With the birth details and a key beside it, it is the personal reading's set-up.
TEST(CosmosData, AnOldStarSignSettingReadsAsNotSetUp) {
  const char* old = "sign=4\nlocation=\nunits=F\n";
  auto s = std::make_unique<State>();
  EXPECT_EQ(text::parseSettings(old, strlen(old), s->settings), 2);  // location and units; the sign is skipped
  s->haveKey = false;
  EXPECT_FALSE(snapshot::configured(*s, Kind::Reading));
  EXPECT_EQ(snapshot::readingState(*s, text::dayNumber(kNow)), ReadingState::NoKey);
  auto r = std::make_unique<Reading>();
  EXPECT_FALSE(snapshot::makeReading(*s, text::dayNumber(kNow), *r));
  s->haveKey = true;
  EXPECT_FALSE(snapshot::configured(*s, Kind::Reading));  // a key alone is not enough
  EXPECT_EQ(snapshot::readingState(*s, text::dayNumber(kNow)), ReadingState::NoBirth);
  const char* full = "sign=4\nbirth.year=1985\nbirth.month=3\nbirth.day=14\nbirth.hour=-1\nbirth.city=New York\n";
  s->settings = Settings{};
  text::parseSettings(full, strlen(full), s->settings);
  EXPECT_TRUE(snapshot::configured(*s, Kind::Reading));
  EXPECT_EQ(snapshot::readingState(*s, text::dayNumber(kNow)), ReadingState::NotFetched);
  // Written back, the old line is gone.
  char text[2048];
  ASSERT_GT(text::formatSettings(s->settings, text, sizeof(text)), 0u);
  EXPECT_EQ(strstr(text, "sign="), nullptr);
}

// The sign a reading names, as the Horoscope tile and page draw it.
TEST(CosmosData, TheReadingsSign) {
  EXPECT_EQ(snapshot::signOfKey("aries"), 0);
  EXPECT_EQ(snapshot::signOfKey("taurus"), 1);
  EXPECT_EQ(snapshot::signOfKey("Leo"), 4);
  EXPECT_EQ(snapshot::signOfKey("SAGITTARIUS"), 8);
  EXPECT_EQ(snapshot::signOfKey("pisces"), 11);
  EXPECT_EQ(snapshot::signOfKey(""), Reading::kNoSign);
  EXPECT_EQ(snapshot::signOfKey("ophiuchus"), Reading::kNoSign);
  EXPECT_EQ(snapshot::signOfKey(nullptr), Reading::kNoSign);
}

TEST(CosmosData, KeyFile) {
  char key[64];
  EXPECT_TRUE(text::keyFromFile("abc123\n", 7, key, sizeof(key)));
  EXPECT_STREQ(key, "abc123");
  EXPECT_TRUE(text::keyFromFile("  abc123  \r\nsecond line\n", 25, key, sizeof(key)));
  EXPECT_STREQ(key, "abc123");
  EXPECT_TRUE(text::keyFromFile("\xEF\xBB\xBF" "abc", 6, key, sizeof(key)));  // byte order mark
  EXPECT_STREQ(key, "abc");
  EXPECT_TRUE(text::keyFromFile("nonewline", 9, key, sizeof(key)));
  EXPECT_STREQ(key, "nonewline");
  EXPECT_FALSE(text::keyFromFile("\n\n", 2, key, sizeof(key)));
  EXPECT_FALSE(text::keyFromFile("toolongforthis", 14, key, 8));
  EXPECT_TRUE(text::cleanKey(" ab c\t1 ", key, sizeof(key)));
  EXPECT_STREQ(key, "abc1");
  EXPECT_FALSE(text::cleanKey("   ", key, sizeof(key)));
}

TEST(CosmosData, DatesAndKeys) {
  EXPECT_EQ(text::dayNumber(0), 0);
  EXPECT_EQ(text::dayNumber(-1), -1);
  char date[11];
  text::isoDate(text::dayNumber(kNow), date, sizeof(date));
  EXPECT_STREQ(date, "2026-12-02");
  EXPECT_EQ(text::weekday(text::dayNumber(kNow)), 3);  // a Wednesday
  int y = 0, m = 0, d = 0;
  text::civilFromDays(text::dayNumber(951782400), y, m, d);  // 29 Feb 2000
  EXPECT_EQ(y, 2000);
  EXPECT_EQ(m, 2);
  EXPECT_EQ(d, 29);
  ::cosmos::horoscope::Birth b;
  b.year = 1985;
  b.month = 3;
  b.day = 14;
  snprintf(b.city, sizeof(b.city), "New York");
  char key[64];
  text::birthKey(b, key, sizeof(key));
  EXPECT_STREQ(key, "1985-03-14 --:-- New York");
  b.hour = 12;
  b.minute = 0;
  text::birthKey(b, key, sizeof(key));
  EXPECT_STREQ(key, "1985-03-14 12:00 New York");
  Stop st;
  stations::apply(st, stations::at(System::London, 1));
  text::stopKey(st, key, sizeof(key));
  EXPECT_STREQ(key, "3|940GZZLUOXC|victoria|Northbound");
}

TEST(CosmosData, Stations) {
  EXPECT_EQ(stations::count(System::NycSubway), 15);
  EXPECT_EQ(stations::count(System::London), 5);
  Stop st;
  stations::apply(st, stations::at(System::NycSubway, 0));  // Times Sq 1 2 3
  EXPECT_STREQ(st.id, "127");
  EXPECT_STREQ(st.line, "1");
  EXPECT_STREQ(stations::otherTowards(st), "Downtown");
  snprintf(st.direction, sizeof(st.direction), "S");
  EXPECT_STREQ(stations::otherTowards(st), "Uptown");
  Stop typed;
  typed.system = System::NycSubway;
  snprintf(typed.id, sizeof(typed.id), "F20");
  EXPECT_EQ(stations::find(typed), nullptr);
  EXPECT_STREQ(stations::otherTowards(typed), "");
  // Each TfL line has its own platforms' bounds (as the live arrivals name them).
  const auto& oxford = stations::at(System::London, 1);
  ASSERT_EQ(stations::lineCount(oxford), 3);
  const stations::Line central = stations::lineAt(oxford, 1);
  EXPECT_STREQ(central.line, "central");
  EXPECT_STREQ(central.first, "Eastbound");
  EXPECT_STREQ(central.second, "Westbound");
  EXPECT_STREQ(stations::lineAt(oxford, 0).first, "Northbound");
  EXPECT_STREQ(stations::lineAt(oxford, 3).line, "");  // past the end
  Stop tube;
  stations::apply(tube, oxford);
  snprintf(tube.line, sizeof(tube.line), "central");
  snprintf(tube.direction, sizeof(tube.direction), "Eastbound");
  EXPECT_STREQ(stations::otherTowards(tube), "Westbound");
  const auto& bridge = stations::at(System::London, 3);  // London Bridge: Jubilee east-west, Northern north-south
  EXPECT_STREQ(stations::lineAt(bridge, 0).first, "Eastbound");
  EXPECT_STREQ(stations::lineAt(bridge, 1).first, "Northbound");
  const stations::Line a = stations::lineAt(stations::at(System::NycSubway, 7), 2);  // W 4 St A C E: the E
  EXPECT_STREQ(a.line, "E");
  EXPECT_STREQ(a.first, "N");
  EXPECT_STREQ(a.secondTowards, "Downtown");
}

// --- When to refresh -------------------------------------------------------------------------------------------

TEST(CosmosData, RefreshDue) {
  Settings none;
  Cache c;
  ReadingCache r;
  EXPECT_FALSE(rules::refreshDue(none, c, r, true, clockAt(kNow)));  // nothing set up

  const Settings s = newYork();
  EXPECT_TRUE(rules::refreshDue(s, c, r, false, clockAt(kNow)));  // never fetched

  const auto st = stateWithWeather();
  EXPECT_FALSE(rules::refreshDue(s, st->cache, r, false, clockAt(kNow + 30 * 60)));  // half an hour old
  EXPECT_TRUE(rules::refreshDue(s, st->cache, r, false, clockAt(kNow + 61 * 60)));   // over an hour
  EXPECT_TRUE(rules::refreshDue(s, st->cache, r, false, clockAt(kNow - 60)));        // the clock went back

  Settings celsius = s;
  celsius.units = 'C';
  EXPECT_TRUE(rules::refreshDue(celsius, st->cache, r, false, clockAt(kNow + 60)));  // other units
  Settings moved = s;
  snprintf(moved.location, sizeof(moved.location), "London");
  EXPECT_TRUE(rules::refreshDue(moved, st->cache, r, false, clockAt(kNow + 60)));  // other place

  // An attempt 5 minutes ago (saved, or this boot's) holds it off for 10.
  Cache tried = st->cache;
  tried.attemptAt = kNow + 61 * 60 - 5 * 60;
  EXPECT_FALSE(rules::refreshDue(s, tried, r, false, clockAt(kNow + 61 * 60)));
  rules::Clock boot = clockAt(kNow + 61 * 60);
  boot.attemptedThisBoot = true;
  boot.msSinceAttempt = 9 * 60 * 1000;
  EXPECT_FALSE(rules::refreshDue(s, st->cache, r, false, boot));
  boot.msSinceAttempt = 11 * 60 * 1000;
  EXPECT_TRUE(rules::refreshDue(s, st->cache, r, false, boot));

  // Without a clock the age is unknown: once, then once an hour of uptime.
  rules::Clock noClock;
  EXPECT_TRUE(rules::refreshDue(s, st->cache, r, false, noClock));
  noClock.attemptedThisBoot = true;
  noClock.msSinceAttempt = 20 * 60 * 1000;
  EXPECT_FALSE(rules::refreshDue(s, st->cache, r, false, noClock));
  noClock.msSinceAttempt = 61 * 60 * 1000;
  EXPECT_TRUE(rules::refreshDue(s, st->cache, r, false, noClock));
}

TEST(CosmosData, StopsAndReadingDue) {
  Settings s;
  // A subway stop needs its line (its feed is per line group).
  s.stops[0].system = System::NycSubway;
  snprintf(s.stops[0].id, sizeof(s.stops[0].id), "R16");
  EXPECT_FALSE(rules::wantsStop(s, 0));
  snprintf(s.stops[0].line, sizeof(s.stops[0].line), "N");
  stations::upgrade(s.stops[0]);  // as reading settings.txt does: the platform ids and the feed
  EXPECT_STREQ(s.stops[0].match, "R16N");
  EXPECT_STREQ(s.stops[0].otherMatch, "R16S");
  EXPECT_STREQ(s.stops[0].feed, "-nqrw");
  EXPECT_TRUE(rules::wantsStop(s, 0));
  Cache c;
  EXPECT_TRUE(rules::stopStale(s, c, 0, clockAt(kNow)));
  text::stopKey(s.stops[0], c.stopFor[0], sizeof(c.stopFor[0]));
  c.hasStop[0] = true;
  c.stopAt[0] = kNow;
  EXPECT_FALSE(rules::stopStale(s, c, 0, clockAt(kNow + 59 * 60)));
  snprintf(s.stops[0].direction, sizeof(s.stops[0].direction), "S");  // the other platform
  EXPECT_TRUE(rules::stopStale(s, c, 0, clockAt(kNow + 60)));

  Settings a;
  a.birth.year = 1985;
  a.birth.month = 3;
  a.birth.day = 14;
  ReadingCache r;
  EXPECT_FALSE(rules::readingDue(a, r, true, clockAt(kNow)));  // no city
  snprintf(a.birth.city, sizeof(a.birth.city), "New York");
  EXPECT_FALSE(rules::readingDue(a, r, false, clockAt(kNow)));  // no key
  EXPECT_TRUE(rules::readingDue(a, r, true, clockAt(kNow)));
  EXPECT_FALSE(rules::readingDue(a, r, true, rules::Clock{}));  // no clock: no "today"
  // Today's, for these details: not again.
  text::birthKey(a.birth, r.birthFor, sizeof(r.birthFor));
  snprintf(r.reading.date, sizeof(r.reading.date), "2026-12-02");
  snprintf(r.reading.theme, sizeof(r.reading.theme), "Calm");
  EXPECT_FALSE(rules::readingDue(a, r, true, clockAt(kNow)));
  EXPECT_TRUE(rules::readingDue(a, r, true, clockAt(kNow + 86400)));  // tomorrow
  // Three tries a day.
  snprintf(r.reading.date, sizeof(r.reading.date), "2026-12-01");
  snprintf(r.triedDay, sizeof(r.triedDay), "2026-12-02");
  r.triesToday = 3;
  EXPECT_FALSE(rules::readingDue(a, r, true, clockAt(kNow)));
  a.birth.hour = 7;  // new details get a fresh try
  EXPECT_TRUE(rules::readingDue(a, r, true, clockAt(kNow)));
}

// rc4: what each page's own Update fetches when asked for its part alone, on a new day with yesterday's data (the
// planning the session runs: rules::wanted(), through CosmosFetch.cpp wantsNetwork() and fetchConnected()). The
// route (beside a station or the session of its own) does not change it: both take the same parts to the same call.
namespace {
struct Everything {
  Settings s;
  Cache c;
  ReadingCache r;
};
std::unique_ptr<Everything> setUpYesterday() {
  auto e = std::make_unique<Everything>();
  e->s = newYork();
  e->s.stops[0].system = System::NycSubway;
  snprintf(e->s.stops[0].id, sizeof(e->s.stops[0].id), "R16");
  snprintf(e->s.stops[0].line, sizeof(e->s.stops[0].line), "N");
  stations::upgrade(e->s.stops[0]);
  e->s.birth.year = 1985;
  e->s.birth.month = 3;
  e->s.birth.day = 14;
  snprintf(e->s.birth.city, sizeof(e->s.birth.city), "New York");
  // Yesterday's reading for these details (the owner's rc2-b log: saved for 2026-12-17, today 2026-12-18).
  text::birthKey(e->s.birth, e->r.birthFor, sizeof(e->r.birthFor));
  snprintf(e->r.reading.date, sizeof(e->r.reading.date), "2026-12-01");
  snprintf(e->r.reading.theme, sizeof(e->r.reading.theme), "Calm");
  return e;
}
}  // namespace

TEST(CosmosData, EachPagesPartAloneOnANewDay) {
  auto e = setUpYesterday();
  const rules::Clock today = clockAt(kNow);  // 2026-12-02
  const auto weather = rules::wanted(e->s, e->r, true, today, kFetchWeather, true);
  EXPECT_TRUE(weather.weather);
  EXPECT_FALSE(weather.stop[0] || weather.reading || weather.calendar);
  const auto transit = rules::wanted(e->s, e->r, true, today, kFetchArrivals, true);
  EXPECT_TRUE(transit.stop[0]);
  EXPECT_FALSE(transit.weather || transit.reading || transit.calendar);
  const auto horoscope = rules::wanted(e->s, e->r, true, today, kFetchReading, true);
  EXPECT_TRUE(horoscope.reading);  // the case rc2 lost: yesterday's reading, the Horoscope page's own Update
  EXPECT_FALSE(horoscope.weather || horoscope.stop[0] || horoscope.calendar);
  const auto calendar = rules::wanted(e->s, e->r, true, today, kFetchCalendars, true);
  EXPECT_TRUE(calendar.calendar);
  EXPECT_FALSE(calendar.weather || calendar.stop[0] || calendar.reading);
  // Home: everything that is due.
  const auto home = rules::wanted(e->s, e->r, true, today, kFetchAll, true);
  EXPECT_TRUE(home.weather && home.stop[0] && home.reading && home.calendar);
}

// rc4: today's three tries spent (failed): the Horoscope page's own Update still tries (it said "Nothing to update"
// in rc2); Home's and the automatic refreshes do not ask for the reading again today.
TEST(CosmosData, TheHoroscopePagesUpdateTriesWhateverTodaysTries) {
  auto e = setUpYesterday();
  const rules::Clock today = clockAt(kNow);
  snprintf(e->r.triedDay, sizeof(e->r.triedDay), "2026-12-02");
  e->r.triesToday = rules::kReadingTriesPerDay;
  EXPECT_FALSE(rules::readingDue(e->s, e->r, true, today));
  EXPECT_TRUE(rules::readingMissing(e->s, e->r, true, today));
  EXPECT_TRUE(rules::wanted(e->s, e->r, true, today, kFetchReading, true).reading);
  EXPECT_FALSE(rules::wanted(e->s, e->r, true, today, kFetchAll, true).reading);
  // Today's reading here: nothing for the page to fetch, whatever asks.
  snprintf(e->r.reading.date, sizeof(e->r.reading.date), "2026-12-02");
  EXPECT_FALSE(rules::wanted(e->s, e->r, true, today, kFetchReading, true).reading);
  EXPECT_FALSE(rules::wanted(e->s, e->r, true, today, kFetchReading, true).any());
  // No key, or no clock: nothing either (the page says why).
  snprintf(e->r.reading.date, sizeof(e->r.reading.date), "2026-12-01");
  EXPECT_FALSE(rules::wanted(e->s, e->r, false, today, kFetchReading, true).reading);
  EXPECT_FALSE(rules::wanted(e->s, e->r, true, rules::Clock{}, kFetchReading, true).reading);
}

// --- The structs the tiles read --------------------------------------------------------------------------------

TEST(CosmosData, WeatherSunAir) {
  const auto s = stateWithWeather();
  Weather w;
  ASSERT_TRUE(snapshot::makeWeather(*s, true, w));
  EXPECT_STREQ(w.place, "New York");
  EXPECT_EQ(w.units, 'F');
  EXPECT_EQ(w.temperature, 48);
  EXPECT_EQ(w.feelsLike, 42);
  EXPECT_EQ(w.condition, Condition::Clear);
  EXPECT_STREQ(w.windPoint, "S");  // from 200 degrees
  EXPECT_EQ(w.humidity, 49);
  EXPECT_EQ(w.hourCount, Weather::kHours);
  EXPECT_EQ(w.hours[0].hour, 18);
  EXPECT_EQ(w.hours[5].hour, 9);
  // The next six hours, one by one, from the hour after the fetch's (15:00 in the saved answer).
  ASSERT_EQ(w.nextCount, Weather::kNext);
  for (int i = 0; i < Weather::kNext; ++i) {
    EXPECT_EQ(w.next[i].hour, 16 + i) << i;
    EXPECT_NE(w.next[i].condition, Condition::Unknown) << i;
    EXPECT_GE(w.next[i].rainChance, 0) << i;
    EXPECT_EQ(w.next[i].temperature, s->cache.forecast.today[16 + i].temperature) << i;
  }
  EXPECT_EQ(w.dayCount, 5);  // the saved answer has six days: today and five (the forecast holds up to nine)
  EXPECT_EQ(w.days[0].weekday, 4);
  EXPECT_EQ(w.asOf, static_cast<uint32_t>(kNow));
  EXPECT_EQ(w.utcOffset, -18000);
  EXPECT_NE(w.summary[0], '\0');
  EXPECT_EQ(w.summary[strlen(w.summary) - 1], '.');
  EXPECT_EQ(w.words[0], '\0');  // the firmware side translates

  Sun sun;
  ASSERT_TRUE(snapshot::makeSun(*s, sun));
  EXPECT_EQ(sun.sunrise, 7 * 60 + 1);
  EXPECT_GT(sun.dayLength, 9 * 60);
  EXPECT_LT(sun.dayLength, 10 * 60);

  Air air;
  ASSERT_TRUE(snapshot::makeAir(*s, air));
  EXPECT_EQ(air.aqi, 78);
  EXPECT_EQ(air.band, 1);
  EXPECT_GE(air.uvPeakTenths, 0);
  EXPECT_GE(air.uvPeakHour, 6);
  EXPECT_LE(air.uvPeakHour, 17);

  EXPECT_TRUE(snapshot::configured(*s, Kind::Weather));
  EXPECT_EQ(snapshot::fetchedAt(*s, Kind::Weather), static_cast<uint32_t>(kNow));

  // Another location set and not fetched yet: nothing to show for it, but it is set up.
  snprintf(s->settings.location, sizeof(s->settings.location), "Paris");
  EXPECT_FALSE(snapshot::makeWeather(*s, true, w));
  EXPECT_FALSE(snapshot::makeSun(*s, sun));
  EXPECT_FALSE(snapshot::makeAir(*s, air));
  EXPECT_TRUE(snapshot::configured(*s, Kind::Weather));
  EXPECT_EQ(snapshot::fetchedAt(*s, Kind::Weather), 0u);
  s->settings.location[0] = '\0';
  EXPECT_FALSE(snapshot::configured(*s, Kind::Weather));
}

// The next hours are shown side by side: they stop at the first hour the answer did not have.
// 7b3: a ten-day answer (forecast_days=10; the live answer's six days continued) fills all nine days after today.
TEST(CosmosData, TenDayForecast) {
  ::cosmos::weather::ForecastParser parser;
  const std::string body = fileText("live/open-meteo-forecast-10day.json");
  parser.feed(body.data(), body.size());
  ASSERT_FALSE(parser.hasError());
  const ::cosmos::weather::Forecast& f = parser.result();
  ASSERT_TRUE(f.valid);
  for (int i = 0; i < ::cosmos::weather::Forecast::kDays; ++i) {
    ASSERT_GE(f.days[i].weekday, 0) << i;
    if (i) EXPECT_EQ(f.days[i].weekday, (f.days[i - 1].weekday + 1) % 7) << i;  // one day after the other
  }
  EXPECT_EQ(f.days[8].code, 51);  // the tenth day (index 9 in the answer)
  EXPECT_EQ(f.days[8].high, 55);
  EXPECT_TRUE(f.today[23].valid);  // today's hours as before: the 240 hours do not move them
  auto s = stateWithWeather();
  s->cache.forecast = f;
  auto w = std::make_unique<Weather>();
  ASSERT_TRUE(snapshot::makeWeather(*s, true, *w));
  EXPECT_EQ(w->dayCount, Weather::kDays);
  EXPECT_EQ(w->days[8].weekday, f.days[8].weekday);
}

// 7b3: a cache.bin saved before the ten days (version 2, five days in its forecast) still loads: every part as it was,
// five days, and nothing read past them.
TEST(CosmosData, AFiveDayCacheFromBeforeStillLoads) {
  auto s = stateWithWeather();
  const Cache& now = s->cache;
  auto old = std::make_unique<CacheFiveDays>();
  memcpy(old->placeQuery, now.placeQuery, sizeof(old->placeQuery));
  memcpy(old->placeName, now.placeName, sizeof(old->placeName));
  old->latitude = now.latitude;
  old->longitude = now.longitude;
  old->hasPlace = now.hasPlace;
  old->weatherAt = now.weatherAt;
  old->hasWeather = now.hasWeather;
  old->weatherUnits = now.weatherUnits;
  old->utcOffset = now.utcOffset;
  old->forecast.valid = now.forecast.valid;
  old->forecast.temperature = now.forecast.temperature;
  old->forecast.high = now.forecast.high;
  old->forecast.low = now.forecast.low;
  old->forecast.rainChance = now.forecast.rainChance;
  old->forecast.code = now.forecast.code;
  for (int i = 0; i < 6; ++i) old->forecast.hours[i] = now.forecast.hours[i];
  for (int i = 0; i < 6; ++i) old->forecast.next[i] = now.forecast.next[i];
  for (int i = 0; i < 5; ++i) old->forecast.days[i] = now.forecast.days[i];
  for (int i = 0; i < 24; ++i) old->forecast.today[i] = now.forecast.today[i];
  old->hasAir = now.hasAir;
  old->air = now.air;
  old->airAt = now.airAt;
  old->attemptAt = 1234;

  // The file as the build before wrote it.
  std::vector<uint8_t> file(sizeof(blob::Header) + sizeof(CacheFiveDays));
  const blob::Header head = blob::head(blob::Kind::Cache, blob::kCacheVersionFiveDays, sizeof(CacheFiveDays));
  memcpy(file.data(), &head, sizeof(head));
  memcpy(file.data() + sizeof(head), old.get(), sizeof(CacheFiveDays));

  // Read as CosmosStore.cpp readCache() reads it: not this build's layout, the five-day one, widened.
  blob::Header read{};
  memcpy(&read, file.data(), sizeof(read));
  EXPECT_FALSE(blob::accepts(read, blob::Kind::Cache, blob::kCacheVersion, sizeof(Cache)));
  ASSERT_TRUE(blob::accepts(read, blob::Kind::Cache, blob::kCacheVersionFiveDays, sizeof(CacheFiveDays)));
  auto back = std::make_unique<CacheFiveDays>();
  memcpy(back.get(), file.data() + sizeof(read), sizeof(CacheFiveDays));
  auto loaded = std::make_unique<State>();
  loaded->loaded = true;
  loaded->settings = newYork();
  cache::fromFiveDays(*back, loaded->cache);
  EXPECT_STREQ(loaded->cache.placeName, "New York");
  EXPECT_EQ(loaded->cache.attemptAt, 1234);
  EXPECT_EQ(loaded->cache.air.aqi, now.air.aqi);
  for (int i = 5; i < ::cosmos::weather::Forecast::kDays; ++i) EXPECT_EQ(loaded->cache.forecast.days[i].weekday, -1) << i;
  auto w = std::make_unique<Weather>();
  ASSERT_TRUE(snapshot::makeWeather(*loaded, true, *w));
  EXPECT_EQ(w->dayCount, 5);  // fewer rows until the next update
  for (int i = 0; i < 5; ++i) EXPECT_EQ(w->days[i].high, now.forecast.days[i].high) << i;
  EXPECT_EQ(w->temperature, now.forecast.temperature);
}

TEST(CosmosData, NextHoursStopAtTheFirstMissing) {
  const auto s = stateWithWeather();
  s->cache.forecast.next[2].hour = -1;
  Weather w;
  ASSERT_TRUE(snapshot::makeWeather(*s, true, w));
  EXPECT_EQ(w.nextCount, 2);
  s->cache.forecast.next[0].hour = -1;
  ASSERT_TRUE(snapshot::makeWeather(*s, true, w));
  EXPECT_EQ(w.nextCount, 0);
}

TEST(CosmosData, ArrivalsForTheStopSet) {
  State s;
  stations::apply(s.settings.stops[0], stations::at(System::NycSubway, 0));  // Times Sq, the 1, uptown
  Arrivals a;
  EXPECT_FALSE(snapshot::makeArrivals(s, 0, a));  // never fetched
  EXPECT_TRUE(snapshot::configured(s, Kind::Arrivals));
  EXPECT_FALSE(snapshot::configured(State{}, Kind::Arrivals));
  s.cache.arrivals[0].add(kNow + 120, "1");
  s.cache.arrivals[0].add(kNow + 60, "1");
  s.cache.arrivals[0].serverTime = kNow;
  s.cache.opposite[0].add(kNow + 300, "1");
  text::stopKey(s.settings.stops[0], s.cache.stopFor[0], sizeof(s.cache.stopFor[0]));
  s.cache.hasStop[0] = true;
  s.cache.stopAt[0] = kNow;
  ASSERT_TRUE(snapshot::makeArrivals(s, 0, a));
  EXPECT_EQ(a.system, TransitSystem::NycSubway);
  EXPECT_STREQ(a.stopName, "Times Sq");
  EXPECT_STREQ(a.towards, "Uptown");
  EXPECT_EQ(a.count, 2);
  EXPECT_EQ(a.times[0], static_cast<uint32_t>(kNow + 60));
  EXPECT_STREQ(a.routes[0], "1");
  EXPECT_STREQ(a.otherTowards, "Downtown");
  EXPECT_EQ(a.otherCount, 1);
  EXPECT_TRUE(a.hasOther);
  EXPECT_EQ(a.serverTime, static_cast<uint32_t>(kNow));
  EXPECT_EQ(snapshot::fetchedAt(s, Kind::Arrivals), static_cast<uint32_t>(kNow));
  EXPECT_FALSE(snapshot::makeArrivals(s, 1, a));  // no second stop
  EXPECT_FALSE(snapshot::makeArrivals(s, 2, a));
  // The stop changed (another line): the old list is not for it.
  snprintf(s.settings.stops[0].line, sizeof(s.settings.stops[0].line), "2");
  EXPECT_FALSE(snapshot::makeArrivals(s, 0, a));
  EXPECT_EQ(snapshot::fetchedAt(s, Kind::Arrivals), 0u);
}

TEST(CosmosData, ReadingForToday) {
  auto s = std::make_unique<State>();
  auto& b = s->settings.birth;
  b.year = 1985;
  b.month = 3;
  b.day = 14;
  snprintf(b.city, sizeof(b.city), "New York");
  s->haveKey = true;
  EXPECT_TRUE(snapshot::configured(*s, Kind::Reading));
  auto parser = std::make_unique<::cosmos::horoscope::Parser>();
  const std::string body = fileText("freeastro-daily-sample.json");
  parser->feed(body.data(), body.size());
  ASSERT_TRUE(parser->result().valid());
  s->reading.reading = parser->result();
  text::birthKey(b, s->reading.birthFor, sizeof(s->reading.birthFor));
  s->reading.fetchedAt = kNow;
  ::cosmos::summary::summarize(s->reading.reading, s->summary);
  s->hasSummary = true;
  int y = 0, m = 0, d = 0;
  const std::string date = s->reading.reading.date;
  ASSERT_EQ(date.size(), 10u);
  y = std::stoi(date.substr(0, 4));
  m = std::stoi(date.substr(5, 2));
  d = std::stoi(date.substr(8, 2));
  // The reading's own day, from the day number that prints as its date.
  int32_t day = text::dayNumber(kNow);
  for (int32_t probe = day - 400; probe < day + 400; ++probe) {
    int py = 0, pm = 0, pd = 0;
    text::civilFromDays(probe, py, pm, pd);
    if (py == y && pm == m && pd == d) day = probe;
  }
  auto r = std::make_unique<Reading>();
  ASSERT_TRUE(snapshot::makeReading(*s, day, *r));
  EXPECT_STREQ(r->date, s->reading.reading.date);
  EXPECT_GT(r->blurbCount, 0);
  EXPECT_NE(r->paragraph[0], '\0');
  EXPECT_GT(r->transitCount, 0);
  EXPECT_NE(r->transits[0].label[0], '\0');
  EXPECT_LE(r->transits[0].score, 100);
  EXPECT_EQ(r->asOf, static_cast<uint32_t>(kNow));
  EXPECT_EQ(r->sign, 1);  // the sample names "taurus"
  // What the Horoscope page's score card and Transits section show: the five scores, and for each of the day's
  // transits its strength, when it is exact, why it is part of the day (one sentence) and the whole explanation.
  const int8_t scores[Reading::kScores] = {48, 85, 35, 36, 34};  // overall, love, career, money, health
  for (int i = 0; i < Reading::kScores; ++i) EXPECT_EQ(r->scores[i], scores[i]) << i;
  ASSERT_EQ(r->transitCount, 5);  // the answer's transits_top holds five, and five are kept
  const Reading::Transit& first = r->transits[0];
  EXPECT_STREQ(first.label, "Mercury Opposition Natal Mercury");
  EXPECT_STREQ(first.planet, "mercury");
  EXPECT_STREQ(first.aspect, "opposition");
  EXPECT_STREQ(first.natal, "mercury");
  EXPECT_EQ(first.score, 95);  // 94.9
  int64_t exact = 0;
  ASSERT_TRUE(::cosmos::transit::parseIsoTime("2026-11-08T01:06:05Z", 20, exact));
  EXPECT_EQ(first.exactAt, static_cast<uint32_t>(exact));
  EXPECT_EQ(r->transits[2].exactAt, 0u);  // no exact time: it holds all day
  EXPECT_STREQ(first.why, "Thinking can split into two convincing narratives.");
  EXPECT_STREQ(first.main, s->reading.reading.transits[0].main);
  EXPECT_GT(strlen(first.main), 300u);
  EXPECT_STREQ(first.support[0], s->reading.reading.transits[0].support[0]);
  EXPECT_NE(first.support[1][0], '\0');
  EXPECT_EQ(first.support[2][0], '\0');
  for (int i = 0; i < r->transitCount; ++i) {
    EXPECT_NE(r->transits[i].why[0], '\0') << i;
    EXPECT_NE(r->transits[i].main[0], '\0') << i;
  }
  char title[64];
  snapshot::transitTitle(first.label, title, sizeof(title));
  EXPECT_STREQ(title, "Mercury opposition natal Mercury");
  snapshot::transitTitle("Sun Opposition Natal True Node", title, sizeof(title));
  EXPECT_STREQ(title, "Sun opposition natal True Node");
  snapshot::transitTitle("", title, sizeof(title));
  EXPECT_STREQ(title, "");
  EXPECT_FALSE(snapshot::makeReading(*s, day + 1, *r));  // yesterday's reading is not shown today
  EXPECT_TRUE(snapshot::makeReading(*s, 0, *r));         // without a clock the last one is
  b.hour = 3;                                            // other birth details: not theirs
  EXPECT_FALSE(snapshot::makeReading(*s, day, *r));
  s->haveKey = false;
  EXPECT_FALSE(snapshot::configured(*s, Kind::Reading));
}

// The reading from the fetch to the Horoscope page across the restart that follows a fetch: saved as reading.bin
// (CosmosBlob.h's header and the struct's bytes), the settings as settings.txt, both read back into a new State.
TEST(CosmosData, ReadingSavedLoadedAndShownOnThePage) {
  // The fetch's side.
  auto fetched = std::make_unique<State>();
  auto& b = fetched->settings.birth;
  b.year = 1985;
  b.month = 3;
  b.day = 14;
  b.hour = 12;
  b.minute = 0;
  snprintf(b.city, sizeof(b.city), "New York");
  auto parser = std::make_unique<::cosmos::horoscope::Parser>();
  const std::string body = fileText("freeastro-daily-sample.json");
  parser->feed(body.data(), body.size());
  ASSERT_TRUE(parser->result().valid());
  ReadingCache& rc = fetched->reading;
  rc.reading = parser->result();
  rc.fetchedAt = kNow;
  // The day it was asked for: the sample's own date, and the device's day when it is shown.
  const int32_t day = text::dayNumber(1794009600);  // 2026-11-07 00:00 UTC
  char today[11];
  text::isoDate(day, today, sizeof(today));
  ASSERT_STREQ(rc.reading.date, today);
  snprintf(rc.triedDay, sizeof(rc.triedDay), "%s", today);
  rc.triesToday = 1;
  text::birthKey(b, rc.birthFor, sizeof(rc.birthFor));

  // Saved.
  std::vector<uint8_t> file(sizeof(blob::Header) + sizeof(ReadingCache));
  const blob::Header head = blob::head(blob::Kind::Reading, blob::kReadingVersion, sizeof(ReadingCache));
  memcpy(file.data(), &head, sizeof(head));
  memcpy(file.data() + sizeof(head), &rc, sizeof(ReadingCache));
  char settingsText[2048];
  const size_t settingsLength = text::formatSettings(fetched->settings, settingsText, sizeof(settingsText));
  ASSERT_GT(settingsLength, 0u);

  // After the restart: a new State from the two files.
  auto loaded = std::make_unique<State>();
  text::parseSettings(settingsText, settingsLength, loaded->settings);
  loaded->haveKey = true;
  blob::Header read{};
  memcpy(&read, file.data(), sizeof(read));
  ASSERT_TRUE(blob::accepts(read, blob::Kind::Reading, blob::kReadingVersion, sizeof(ReadingCache)));
  memcpy(&loaded->reading, file.data() + sizeof(read), sizeof(ReadingCache));
  ASSERT_TRUE(snapshot::adoptReading(*loaded, true));
  EXPECT_TRUE(loaded->hasSummary);
  EXPECT_EQ(snapshot::readingState(*loaded, day), ReadingState::Shown);
  // Today's reading is here: no fetch is due for it.
  rules::Clock clock;
  clock.nowUtc = 1794009600 + 9 * 3600;
  clock.localDay = day;
  EXPECT_FALSE(rules::readingDue(loaded->settings, loaded->reading, true, clock));

  // The page's YOUR READING part: the theme, the paragraph and the tip.
  auto r = std::make_unique<Reading>();
  ASSERT_TRUE(snapshot::makeReading(*loaded, day, *r));
  snapshot::ReadingText page;
  snapshot::readingText(*r, "Tip: %s", page);
  ASSERT_EQ(page.count, 3);
  EXPECT_STREQ(page.parts[0], "Stability");
  EXPECT_EQ(page.parts[1], r->paragraph);
  EXPECT_GT(strlen(page.parts[1]), 80u);
  EXPECT_EQ(std::string(page.parts[2]).rfind("Tip: ", 0), 0u);
  EXPECT_GT(strlen(page.parts[2]), 8u);
  // The same text as before the restart.
  ::cosmos::summary::summarize(fetched->reading.reading, fetched->summary);
  EXPECT_STREQ(r->paragraph, fetched->summary.paragraph);
  EXPECT_STREQ(r->tip, fetched->summary.tip);
  // Without a paragraph the first blurb stands in; without a tip there are two parts.
  auto bare = std::make_unique<Reading>(*r);
  bare->paragraph[0] = '\0';
  bare->tip[0] = '\0';
  snapshot::readingText(*bare, "Tip: %s", page);
  ASSERT_EQ(page.count, 2);
  EXPECT_EQ(page.parts[1], bare->blurbs[0]);

  // Each condition that keeps a reading off the page, by name.
  EXPECT_EQ(snapshot::readingState(*loaded, day + 1), ReadingState::OtherDay);
  EXPECT_FALSE(snapshot::makeReading(*loaded, day + 1, *r));
  EXPECT_EQ(snapshot::readingState(*loaded, 0), ReadingState::Shown);  // no clock: the last one
  loaded->settings.birth.minute = 1;
  EXPECT_EQ(snapshot::readingState(*loaded, day), ReadingState::OtherBirth);
  loaded->settings.birth.minute = 0;
  loaded->haveKey = false;
  EXPECT_EQ(snapshot::readingState(*loaded, day), ReadingState::Shown);  // a saved reading needs no key
  loaded->settings.birth.city[0] = '\0';
  EXPECT_EQ(snapshot::readingState(*loaded, day), ReadingState::NoKey);
  loaded->haveKey = true;
  EXPECT_EQ(snapshot::readingState(*loaded, day), ReadingState::NoBirth);

  // A file of another build's format is not read, and then there is no reading.
  auto other = std::make_unique<State>();
  other->settings = fetched->settings;
  other->haveKey = true;
  blob::Header old = head;
  old.version = blob::kReadingVersion + 1;
  EXPECT_FALSE(blob::accepts(old, blob::Kind::Reading, blob::kReadingVersion, sizeof(ReadingCache)));
  old = head;
  old.size -= 4;
  EXPECT_FALSE(blob::accepts(old, blob::Kind::Reading, blob::kReadingVersion, sizeof(ReadingCache)));
  EXPECT_FALSE(blob::accepts(head, blob::Kind::Cache, blob::kCacheVersion, sizeof(Cache)));
  EXPECT_FALSE(snapshot::adoptReading(*other, false));
  EXPECT_EQ(snapshot::readingState(*other, day), ReadingState::NotFetched);
  EXPECT_FALSE(snapshot::makeReading(*other, day, *r));
  EXPECT_TRUE(rules::readingDue(other->settings, other->reading, true, clock));
}

TEST(CosmosData, LocalSky) {
  auto sky = std::make_unique<::cosmos::ephemeris::SkyCache>();
  LocalSky local;
  bool skyChanged = false;
  const int32_t day = text::dayNumber(kNow - 5 * 3600);
  EXPECT_FALSE(snapshot::computeLocal(local, *sky, 0, day, skyChanged));  // no clock
  ASSERT_TRUE(snapshot::computeLocal(local, *sky, kNow, day, skyChanged));
  EXPECT_TRUE(skyChanged);  // a cold cache
  EXPECT_EQ(local.at, kNow);
  EXPECT_GT(local.nextNew, kNow);
  EXPECT_GT(local.nextFull, kNow);
  EXPECT_LT(local.nextNew - kNow, 30 * 86400LL);
  // The quarters too: each within a lunar month, and the four phases about a week apart, in the Moon's order.
  EXPECT_GT(local.nextFirstQuarter, kNow);
  EXPECT_GT(local.nextLastQuarter, kNow);
  EXPECT_LT(local.nextFirstQuarter - kNow, 30 * 86400LL);
  EXPECT_LT(local.nextLastQuarter - kNow, 30 * 86400LL);
  {
    // In cycle order from the new moon: new, first quarter, full, last quarter; each 6 to 9 days after the one
    // before (taken around the month).
    const int64_t month = 2551443;  // a synodic month in seconds
    const int64_t t[4] = {local.nextNew, local.nextFirstQuarter, local.nextFull, local.nextLastQuarter};
    for (int i = 0; i < 4; ++i) {
      int64_t gap = (t[(i + 1) % 4] - t[i]) % month;
      if (gap < 0) gap += month;
      EXPECT_GT(gap, 6 * 86400LL) << i;
      EXPECT_LT(gap, 9 * 86400LL) << i;
    }
  }
  // Nothing new ten minutes on; a quarter of an hour on, positions again.
  EXPECT_FALSE(snapshot::computeLocal(local, *sky, kNow + 600, day, skyChanged));
  EXPECT_FALSE(skyChanged);
  EXPECT_TRUE(snapshot::computeLocal(local, *sky, kNow + 900, day, skyChanged));
  // A new day: at once.
  EXPECT_TRUE(snapshot::computeLocal(local, *sky, kNow + 960, day + 1, skyChanged));

  State s;
  s.local = local;
  Moon moon;
  ASSERT_TRUE(snapshot::makeMoon(s, moon));
  const auto positions = ::cosmos::ephemeris::compute(kNow + 960);
  EXPECT_EQ(moon.sign, ::cosmos::ephemeris::signOf(positions.moonLongitude));
  EXPECT_EQ(static_cast<int>(moon.phase), static_cast<int>(positions.phase));
  EXPECT_EQ(moon.illumination, positions.moonIllumination);
  EXPECT_EQ(moon.nextFirstQuarter, static_cast<uint32_t>(local.nextFirstQuarter));
  EXPECT_EQ(moon.nextLastQuarter, static_cast<uint32_t>(local.nextLastQuarter));
  Sky sk;
  ASSERT_TRUE(snapshot::makeSky(s, sk));
  EXPECT_EQ(sk.sunSign, 8);  // the Sun is in Sagittarius on 2 December
  const auto events = ::cosmos::ephemeris::skyEvents(kNow + 960, 30);
  EXPECT_EQ(sk.retrograde, events.retrograde);
  EXPECT_EQ(sk.stationCount, events.stationCount);
  EXPECT_EQ(sk.nextLunarFull, events.nextLunar.full);
  EXPECT_TRUE(snapshot::configured(s, Kind::Moon));
  EXPECT_FALSE(snapshot::makeMoon(State{}, moon));
}
