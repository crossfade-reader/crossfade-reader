// The parsers against real answers from the public services, fetched once from a computer with curl on
// 2 Dec 2026 (no key, no personal data in the requests; test/cosmos/live/):
//   open-meteo-forecast.json   api.open-meteo.com/v1/forecast, the request forecastUrl() builds, New York, °F
//   open-meteo-air.json        air-quality-api.open-meteo.com, current us_aqi, pm2_5, ozone
//   open-meteo-geocoding.json  geocoding-api.open-meteo.com, name=London
//   zippopotam-10036.json      api.zippopotam.us/us/10036's shape (key order, spacing) as the service sent it, with
//                              the values for the test (Times Square) written in, not fetched
//   tfl-940GZZLUOXC.json       api.tfl.gov.uk/StopPoint/940GZZLUOXC/Arrivals (Oxford Circus)
//   mta-gtfs-ace.pb            api-endpoint.mta.info .../nyct%2Fgtfs-ace (GTFS-realtime protobuf, 110 KB)
// They pin what the services sent that day; fetch them again to check a parser against today's answers.
#include <CosmosTransit.h>
#include <CosmosWeather.h>
#include <gtest/gtest.h>

#include "crossfade/cosmos/CosmosSnapshot.h"
#include "crossfade/cosmos/CosmosStations.h"
#include "crossfade/cosmos/CosmosText.h"
#include "crossfade/home/CfTilePlans.h"

#include <cstring>
#include <memory>
#include <fstream>
#include <sstream>
#include <string>

using namespace cosmos;

namespace {

std::string live(const char* name) {
  std::ifstream file(std::string(COSMOS_TEST_DIR) + "/live/" + name, std::ios::binary);
  EXPECT_TRUE(file.good()) << name;
  std::stringstream text;
  text << file.rdbuf();
  return text.str();
}

template <typename Parser>
void feedText(Parser& parser, const std::string& body, const size_t piece) {
  for (size_t at = 0; at < body.size(); at += piece) parser.feed(body.data() + at, std::min(piece, body.size() - at));
}

}  // namespace

TEST(CosmosLive, OpenMeteoForecast) {
  const std::string body = live("open-meteo-forecast.json");
  for (const size_t piece : {size_t{1}, size_t{536}, body.size()}) {
    weather::ForecastParser parser;
    feedText(parser, body, piece);
    ASSERT_FALSE(parser.hasError());
    const weather::Forecast& f = parser.result();
    ASSERT_TRUE(f.valid);
    EXPECT_EQ(f.temperature, 48);  // 48.3 at 15:15
    EXPECT_EQ(f.feelsLike, 42);
    EXPECT_EQ(f.humidity, 49);
    EXPECT_EQ(f.windSpeed, 5);  // 4.5 mph, rounded half away from zero
    EXPECT_EQ(f.windFrom, 200);
    EXPECT_EQ(f.code, 0);
    EXPECT_EQ(f.sunrise, 7 * 60 + 1);
    EXPECT_GT(f.sunset, 16 * 60);
    EXPECT_GE(f.high, f.low);
    // The current hour is 15: slots at 18, 21, 0, 3, 6 and 9.
    const int want[weather::Forecast::kHours] = {18, 21, 0, 3, 6, 9};
    for (int i = 0; i < weather::Forecast::kHours; ++i) EXPECT_EQ(f.hours[i].hour, want[i]) << i;
    // This answer was saved with forecast_days=6: five days after today; the slots for more stay empty (7b3).
    for (int i = 0; i < weather::Forecast::kDays; ++i) {
      if (i >= 5) {
        EXPECT_EQ(f.days[i].weekday, -1) << i;
        continue;
      }
      EXPECT_GE(f.days[i].weekday, 0) << i;
      EXPECT_GE(f.days[i].high, f.days[i].low) << i;
    }
    EXPECT_EQ(f.days[0].weekday, 4);  // Thursday 3 December 2026
    int today = 0;
    int uvMax = -1;
    for (const auto& h : f.today) {
      today += h.valid ? 1 : 0;
      if (h.uvTenths != 0xFF && h.uvTenths > uvMax) uvMax = h.uvTenths;
    }
    EXPECT_EQ(today, 24);
    EXPECT_GE(uvMax, 0);
    int32_t offset = 0;
    ASSERT_TRUE(parser.utcOffsetSeconds(offset));
    EXPECT_EQ(offset, -18000);
  }
}

TEST(CosmosLive, OpenMeteoAir) {
  weather::AirParser parser;
  feedText(parser, live("open-meteo-air.json"), 97);
  ASSERT_FALSE(parser.hasError());
  EXPECT_TRUE(parser.result().valid);
  EXPECT_EQ(parser.result().aqi, 78);
  EXPECT_EQ(parser.result().pm25Tenths, 193);
  EXPECT_EQ(parser.result().ozone, 16);
  EXPECT_EQ(weather::aqiBand(parser.result().aqi), 1);
}

TEST(CosmosLive, Places) {
  weather::PlaceParser geo;
  feedText(geo, live("open-meteo-geocoding.json"), 33);
  ASSERT_TRUE(geo.result().valid);
  EXPECT_STREQ(geo.result().name, "London");
  EXPECT_NEAR(geo.result().latitude, 51.50853, 1e-5);
  weather::PlaceParser zip;
  feedText(zip, live("zippopotam-10036.json"), 33);
  ASSERT_TRUE(zip.result().valid);
  EXPECT_STREQ(zip.result().name, "New York");
  EXPECT_NEAR(zip.result().latitude, 40.758, 1e-5);
  EXPECT_NEAR(zip.result().longitude, -73.9855, 1e-5);
}

TEST(CosmosLive, TflArrivals) {
  const std::string body = live("tfl-940GZZLUOXC.json");
  transit::TflParser victoria("victoria", "Northbound");
  feedText(victoria, body, 211);
  ASSERT_FALSE(victoria.hasError());
  const transit::Arrivals& a = victoria.result();
  ASSERT_EQ(a.count, 4);
  int64_t first = 0;
  ASSERT_TRUE(transit::parseIsoTime("2026-12-02T20:28:00Z", 20, first));
  EXPECT_EQ(a.times[0], first);
  EXPECT_STREQ(a.routes[0], "Victoria");
  EXPECT_GT(a.serverTime, first - 3600);
  transit::TflParser any("", "");
  feedText(any, body, 4096);
  EXPECT_EQ(any.result().count, transit::Arrivals::kMax);
  // The Central line's platforms here are east- and westbound (the bundled stations say so; WriteInk's said
  // Northbound, which matched nothing).
  transit::TflParser central("central", "Eastbound");
  feedText(central, body, 512);
  EXPECT_GT(central.result().count, 0);
  transit::TflParser wrong("central", "Northbound");
  feedText(wrong, body, 512);
  EXPECT_EQ(wrong.result().count, 0);
}

// "London trains do not show" (5i, on the device): the whole way from TfL's answer to what a Transit tile says, for
// the second stop as the settings page saves it (Oxford Circus, Victoria line, Northbound).
//
// The answer parses and is kept: four Northbound Victoria trains, eight the other way. But TfL predicts only the
// next 25 minutes (30 predictions, the last one 25 min out), and the four at this platform all arrive within 11
// minutes of the fetch. The data is fetched once (an hour passes before it is stale, and nothing fetches on a
// timer), so from the twelfth minute the tile had nothing left to show and said "None soon", as if no trains ran.
// 5j: such a stop is Passed (its data is out of date), not None; the other bound is kept as a page of its own.
TEST(CosmosLive, LondonFromTheAnswerToTheTile) {
  using namespace cf::cosmos;
  namespace tiles = cf::home::tiles;
  const std::string body = live("tfl-940GZZLUOXC.json");
  auto state = std::make_unique<State>();
  State& s = *state;
  stations::apply(s.settings.stops[0], stations::at(transit::System::NycSubway, 0));
  Stop& stop = s.settings.stops[1];
  stations::apply(stop, stations::at(transit::System::London, 1));
  ASSERT_STREQ(stop.id, "940GZZLUOXC");
  ASSERT_STREQ(stop.line, "victoria");
  ASSERT_STREQ(stop.direction, "Northbound");
  ASSERT_STREQ(stations::otherPlatform(stop), "Southbound");

  // As CosmosFetch.cpp's fetchStop() does.
  transit::TflParser parser(stop.line, stop.direction, stations::otherPlatform(stop));
  feedText(parser, body, 1460);
  ASSERT_FALSE(parser.hasError());
  const transit::Tally& tally = parser.tally();
  EXPECT_EQ(tally.seen, 30);
  EXPECT_EQ(tally.kept, 4);
  EXPECT_EQ(tally.keptOther, 8);
  EXPECT_EQ(tally.otherLine, 18);
  EXPECT_EQ(tally.otherPlatform, 0);
  char why[160];
  transit::describe(tally, why, sizeof(why));
  EXPECT_STREQ(why, "30 read: 4 kept, 8 the other way, 18 on other lines");
  int64_t fetched = 0;
  ASSERT_TRUE(transit::parseIsoTime("2026-12-02T20:27:42Z", 20, fetched));
  s.cache.arrivals[1] = parser.result();
  s.cache.opposite[1] = parser.other();
  text::stopKey(stop, s.cache.stopFor[1], sizeof(s.cache.stopFor[1]));
  s.cache.hasStop[1] = true;
  s.cache.stopAt[1] = fetched;

  // The second stop's slot, as the tile reads it.
  Arrivals a;
  ASSERT_TRUE(snapshot::makeArrivals(s, 1, a));
  EXPECT_EQ(a.system, TransitSystem::London);
  EXPECT_STREQ(a.stopName, "Oxford Circus");
  EXPECT_STREQ(a.towards, "Northbound");
  ASSERT_EQ(a.count, 4);
  EXPECT_STREQ(a.routes[0], "Victoria");
  EXPECT_EQ(a.serverTime, static_cast<uint32_t>(fetched));
  EXPECT_TRUE(a.hasOther);
  EXPECT_STREQ(a.otherTowards, "Southbound");
  EXPECT_EQ(a.otherCount, Arrivals::kMax);
  char name[16];
  tiles::lineName(a.line, a.routes[0], name, sizeof(name));
  EXPECT_STREQ(name, "Victoria");

  // At the fetch: three to show.
  const uint32_t now = static_cast<uint32_t>(fetched);
  tiles::Upcoming up;
  tiles::upcoming(a.times, a.count, now, 3, up);
  EXPECT_EQ(up.state, tiles::ArrivalState::Live);
  ASSERT_EQ(up.count, 3);
  EXPECT_EQ(up.minutes[0], 0);
  EXPECT_EQ(up.minutes[1], 2);
  EXPECT_EQ(up.minutes[2], 7);
  // TfL's horizon: this platform's last prediction is under 11 minutes from the fetch...
  EXPECT_LT(a.times[a.count - 1], now + 11 * 60);
  tiles::upcoming(a.times, a.count, now + 9 * 60, 3, up);
  EXPECT_EQ(up.state, tiles::ArrivalState::Live);
  EXPECT_EQ(up.count, 1);
  // ... so twelve minutes on (and for the rest of the hour before the data counts as stale) none is left. That is
  // old data, not an empty timetable.
  for (const uint32_t later : {12u * 60, 30u * 60, 59u * 60}) {
    tiles::upcoming(a.times, a.count, now + later, 3, up);
    EXPECT_EQ(up.state, tiles::ArrivalState::Passed) << later;
    EXPECT_EQ(up.count, 0) << later;
    EXPECT_EQ(up.gone, 4) << later;
  }
  // The device's clock is UTC inside whatever its time zone: an arrival is compared as UTC seconds, so a reader in
  // New York (UTC-5) gets the same minutes.
  tiles::upcoming(a.otherTimes, a.otherCount, now, 3, up);
  EXPECT_EQ(up.state, tiles::ArrivalState::Live);
  EXPECT_EQ(up.minutes[0], 2);

  // A platform word that matches none of the line's platforms (WriteInk's "Northbound" for the Central line): the
  // stop is fetched, holds no arrivals, and the log line says why.
  transit::TflParser wrong("central", "Northbound", "Southbound");
  feedText(wrong, body, 1460);
  EXPECT_EQ(wrong.result().count, 0);
  transit::describe(wrong.tally(), why, sizeof(why));
  EXPECT_STREQ(why, "30 read: 18 on other lines, 12 at other platforms");
  tiles::upcoming(nullptr, 0, now, 3, up);
  EXPECT_EQ(up.state, tiles::ArrivalState::None);

  // A cache saved before 5j has no other bound for a London stop: no page for it.
  s.cache.opposite[1] = transit::Arrivals{};
  ASSERT_TRUE(snapshot::makeArrivals(s, 1, a));
  EXPECT_FALSE(a.hasOther);
  // A stop taking every platform has no other bound either.
  Stop any = stop;
  any.direction[0] = '\0';
  EXPECT_STREQ(stations::otherPlatform(any), "");
  Stop east = stop;
  snprintf(east.direction, sizeof(east.direction), "Eastbound");
  EXPECT_STREQ(stations::otherPlatform(east), "Westbound");
  EXPECT_STREQ(stations::otherPlatform(s.settings.stops[0]), "");  // the subway's is its other platform
}

TEST(CosmosLive, MtaSubwayFeed) {
  const std::string body = live("mta-gtfs-ace.pb");
  ASSERT_GT(body.size(), 50000u);
  // 42 St-Port Authority Bus Terminal (A27, the A, C and E at Times Square), northbound, the A; the other direction
  // in the same pass.
  transit::GtfsRtParser parser("A27N", "A", "A27S");
  for (size_t at = 0; at < body.size(); at += 1460) {
    parser.feed(reinterpret_cast<const uint8_t*>(body.data()) + at, std::min<size_t>(1460, body.size() - at));
  }
  ASSERT_FALSE(parser.hasError());
  const transit::Arrivals& north = parser.result();
  const transit::Arrivals& south = parser.other();
  EXPECT_GT(north.serverTime, 1790000000);  // the feed header's timestamp (December 2026)
  ASSERT_GT(north.count, 0);
  ASSERT_GT(south.count, 0);
  // The tally: what was read at the stop's two platforms and what the line kept.
  const transit::Tally& tally = parser.tally();
  EXPECT_GE(tally.kept, north.count);
  EXPECT_GE(tally.keptOther, south.count);
  EXPECT_GT(tally.otherLine, 0);  // the C stops here too
  EXPECT_EQ(tally.seen, tally.kept + tally.keptOther + tally.otherLine + tally.noTime + tally.past);
  for (int i = 0; i < north.count; ++i) {
    EXPECT_STREQ(north.routes[i], "A") << i;
    EXPECT_GE(north.times[i], north.serverTime - 30) << i;
    EXPECT_LT(north.times[i], north.serverTime + 3 * 3600) << i;
    if (i > 0) EXPECT_GE(north.times[i], north.times[i - 1]) << i;
  }
}
