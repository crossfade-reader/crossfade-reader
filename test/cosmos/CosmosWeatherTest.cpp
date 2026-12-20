#include <gtest/gtest.h>

#include <cstring>
#include <string>

#include "CosmosWeather.h"

using namespace cosmos::weather;

namespace {

// A real Open-Meteo forecast response, trimmed of nothing but whitespace.
const char kForecast[] =
    R"({"latitude":40.76,"longitude":-73.99,"generationtime_ms":0.05,"utc_offset_seconds":-18000,)"
    R"("timezone":"America/New_York","timezone_abbreviation":"GMT-5","elevation":21.0,)"
    R"("current_units":{"time":"iso8601","interval":"seconds","temperature_2m":"°F","weather_code":"wmo code"},)"
    R"("current":{"time":"2026-11-06T07:00","interval":900,"temperature_2m":67.6,"weather_code":2},)"
    R"("daily_units":{"time":"iso8601","temperature_2m_max":"°F","temperature_2m_min":"°F",)"
    R"("precipitation_probability_max":"%"},)"
    R"("daily":{"time":["2026-11-06"],"temperature_2m_max":[71.2],"temperature_2m_min":[53.6],)"
    R"("precipitation_probability_max":[10]}})";

template <typename Parser>
void feedInPieces(Parser& parser, const char* text, size_t piece) {
  const size_t length = std::strlen(text);
  for (size_t at = 0; at < length; at += piece) {
    parser.feed(text + at, std::min(piece, length - at));
  }
}

}  // namespace

TEST(CosmosWeather, ParsesAnOpenMeteoForecast) {
  for (size_t piece : {size_t{1}, size_t{7}, sizeof(kForecast)}) {
    ForecastParser parser;
    feedInPieces(parser, kForecast, piece);
    ASSERT_FALSE(parser.hasError());
    const Forecast& f = parser.result();
    EXPECT_TRUE(f.valid);
    EXPECT_EQ(f.temperature, 68);
    EXPECT_EQ(f.code, 2);
    EXPECT_EQ(f.high, 71);
    EXPECT_EQ(f.low, 54);
    EXPECT_EQ(f.rainChance, 10);
  }
}

// A real response for the full request (7 Nov 2026 15:00; its place's coordinates replaced with Times Square's).
// CrossFade: the hourly series begins at local midnight, as Open-Meteo answers forecast_days=6 (checked against a live
// answer on 2 Dec 2026, see CosmosLiveTest); WriteInk's copy still began at 15:00, from an older forecast_hours=13
// request, so its hourly test failed there. Hours 15:00-03:00 are the real values; the others are filled in.
const char kFullForecast[] =
    R"({"latitude":40.75952,"longitude":-73.98527,"utc_offset_seconds":-18000,"timezone":"America/New_York",)"
    R"("current_units":{"time":"iso8601","interval":"seconds","temperature_2m":"°F"},)"
    R"("current":{"time":"2026-11-07T15:00","interval":900,"temperature_2m":83.5,"apparent_temperature":88.1,)"
    R"("relative_humidity_2m":62,"weather_code":1,"wind_speed_10m":6.9,"wind_direction_10m":345},)"
    R"("hourly_units":{"time":"iso8601","temperature_2m":"°F"},)"
    R"("hourly":{"time":["2026-11-07T00:00","2026-11-07T01:00","2026-11-07T02:00","2026-11-07T03:00","2026-11-07T04:00","2026-11-07T05:00",)"
    R"("2026-11-07T06:00","2026-11-07T07:00","2026-11-07T08:00","2026-11-07T09:00","2026-11-07T10:00","2026-11-07T11:00",)"
    R"("2026-11-07T12:00","2026-11-07T13:00","2026-11-07T14:00","2026-11-07T15:00","2026-11-07T16:00","2026-11-07T17:00",)"
    R"("2026-11-07T18:00","2026-11-07T19:00","2026-11-07T20:00","2026-11-07T21:00","2026-11-07T22:00","2026-11-07T23:00",)"
    R"("2026-11-08T00:00","2026-11-08T01:00","2026-11-08T02:00","2026-11-08T03:00","2026-11-08T04:00","2026-11-08T05:00",)"
    R"("2026-11-08T06:00","2026-11-08T07:00","2026-11-08T08:00","2026-11-08T09:00","2026-11-08T10:00","2026-11-08T11:00"],)"
    R"("temperature_2m":[68.0,69.0,70.0,71.0,72.0,73.0,74.0,75.0,76.0,77.0,78.0,79.0,)"
    R"(80.0,81.0,82.0,83.5,82.9,81.3,77.4,75.4,73.5,72.0,70.7,69.3,)"
    R"(67.9,66.7,65.6,64.8,63.5,63.0,62.5,62.0,61.5,61.0,60.5,60.0],)"
    R"("weather_code":[1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,0,0,0,1,0,0,0,0,0,0,0,0,3,3,3,3,3,61,3,3],)"
    R"("precipitation_probability":[0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,)"
    R"(0,0,0,0,0,0,10,0,0,null,20,20,20,20,20,55,20,20]},)"
    R"("daily_units":{"time":"iso8601","sunrise":"iso8601"},)"
    R"("daily":{"time":["2026-11-07","2026-11-08","2026-11-09","2026-11-10","2026-11-11","2026-11-12"],)"
    R"("weather_code":[3,1,3,3,51,95],"temperature_2m_max":[83.9,84.2,83.1,79.0,77.4,80.2],)"
    R"("temperature_2m_min":[67.1,68.0,69.3,70.1,66.2,65.0],"precipitation_probability_max":[6,3,12,20,45,60],)"
    R"("sunrise":["2026-11-07T06:41","2026-11-08T06:42"],"sunset":["2026-11-07T17:42","2026-11-08T17:41"]}})";

TEST(CosmosWeather, ParsesTheFullForecast) {
  for (size_t piece : {size_t{1}, size_t{11}, sizeof(kFullForecast)}) {
    ForecastParser parser;
    feedInPieces(parser, kFullForecast, piece);
    ASSERT_FALSE(parser.hasError());
    const Forecast& f = parser.result();
    EXPECT_TRUE(f.valid);
    EXPECT_EQ(f.temperature, 84);
    EXPECT_EQ(f.feelsLike, 88);
    EXPECT_EQ(f.humidity, 62);
    EXPECT_EQ(f.windSpeed, 7);
    EXPECT_EQ(f.windFrom, 345);
    EXPECT_EQ(f.high, 84);
    EXPECT_EQ(f.low, 67);
    EXPECT_EQ(f.rainChance, 6);
    EXPECT_EQ(f.sunrise, 6 * 60 + 41);
    EXPECT_EQ(f.sunset, 17 * 60 + 42);
    EXPECT_EQ(f.hours[0].hour, 18);
    EXPECT_EQ(f.hours[0].temperature, 77);
    EXPECT_EQ(f.hours[1].hour, 21);
    EXPECT_EQ(f.hours[2].hour, 0);
    EXPECT_EQ(f.hours[2].rainChance, 10);
    EXPECT_EQ(f.hours[3].hour, 3);
    EXPECT_EQ(f.hours[3].rainChance, -1);  // null
    EXPECT_EQ(f.hours[4].hour, 6);
    EXPECT_EQ(f.hours[5].hour, 9);
    EXPECT_EQ(f.hours[5].code, 61);
    EXPECT_EQ(f.hours[5].rainChance, 55);
    EXPECT_TRUE(f.today[0].valid);
    EXPECT_EQ(f.today[15].temperature, 84);
    EXPECT_EQ(f.days[0].weekday, 0);       // Sunday 8 November
    EXPECT_EQ(f.days[0].high, 84);
    EXPECT_EQ(f.days[0].low, 68);
    EXPECT_EQ(f.days[0].code, 1);
    EXPECT_EQ(f.days[4].weekday, 4);  // Thursday 12 November
    EXPECT_EQ(f.days[4].code, 95);
  }
  EXPECT_STREQ(compassPoint(345), "N");
  EXPECT_STREQ(compassPoint(44), "NE");
  EXPECT_STREQ(compassPoint(200), "S");
  EXPECT_STREQ(compassPoint(-90), "W");
}

// The next six hours, one by one, from the hour after the current one (they count from "current.time", not from the
// start of the list), with each hour's temperature, weather code and chance of rain.
TEST(CosmosWeather, ParsesTheNextSixHours) {
  for (size_t piece : {size_t{1}, size_t{11}, sizeof(kFullForecast)}) {
    ForecastParser parser;
    feedInPieces(parser, kFullForecast, piece);
    ASSERT_FALSE(parser.hasError());
    const Forecast& f = parser.result();
    const int hours[Forecast::kNext] = {16, 17, 18, 19, 20, 21};
    const int temps[Forecast::kNext] = {83, 81, 77, 75, 74, 72};  // 82.9, 81.3, 77.4, 75.4, 73.5, 72.0
    const int codes[Forecast::kNext] = {0, 0, 0, 1, 0, 0};
    for (int i = 0; i < Forecast::kNext; ++i) {
      EXPECT_EQ(f.next[i].hour, hours[i]) << i;
      EXPECT_EQ(f.next[i].temperature, temps[i]) << i;
      EXPECT_EQ(f.next[i].code, codes[i]) << i;
      EXPECT_EQ(f.next[i].rainChance, 0) << i;
    }
    // The three-hour slots are untouched by them.
    EXPECT_EQ(f.hours[0].hour, 18);
    EXPECT_EQ(f.hours[1].hour, 21);
  }
}

// Late in the evening the next hours run into tomorrow's part of the list; a list that ends early leaves the rest
// absent (hour -1), and a missing chance of rain stays -1.
TEST(CosmosWeather, NextHoursCrossMidnightAndStopWhereTheListEnds) {
  const char body[] =
      R"({"current":{"time":"2026-11-07T22:00","temperature_2m":70.0,"weather_code":3},)"
      R"("hourly":{"time":["2026-11-07T00:00","2026-11-07T01:00","2026-11-07T02:00","2026-11-07T03:00",)"
      R"("2026-11-07T04:00","2026-11-07T05:00","2026-11-07T06:00","2026-11-07T07:00","2026-11-07T08:00",)"
      R"("2026-11-07T09:00","2026-11-07T10:00","2026-11-07T11:00","2026-11-07T12:00","2026-11-07T13:00",)"
      R"("2026-11-07T14:00","2026-11-07T15:00","2026-11-07T16:00","2026-11-07T17:00","2026-11-07T18:00",)"
      R"("2026-11-07T19:00","2026-11-07T20:00","2026-11-07T21:00","2026-11-07T22:00","2026-11-07T23:00",)"
      R"("2026-11-08T00:00","2026-11-08T01:00"],)"
      R"("temperature_2m":[50,50,50,50,50,50,50,50,50,50,50,50,50,50,50,50,50,50,50,50,50,50,70,69,68.4,67.6],)"
      R"("weather_code":[3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,61,63,95],)"
      R"("precipitation_probability":[0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,30,45,null,80]}})";
  ForecastParser parser;
  feedInPieces(parser, body, 13);
  ASSERT_FALSE(parser.hasError());
  const Forecast& f = parser.result();
  EXPECT_EQ(f.next[0].hour, 23);
  EXPECT_EQ(f.next[0].temperature, 69);
  EXPECT_EQ(f.next[0].code, 61);
  EXPECT_EQ(f.next[0].rainChance, 45);
  EXPECT_EQ(f.next[1].hour, 0);
  EXPECT_EQ(f.next[1].temperature, 68);
  EXPECT_EQ(f.next[1].rainChance, -1);  // null
  EXPECT_EQ(f.next[2].hour, 1);
  EXPECT_EQ(f.next[2].code, 95);
  EXPECT_EQ(f.next[2].rainChance, 80);
  for (int i = 3; i < Forecast::kNext; ++i) EXPECT_EQ(f.next[i].hour, -1) << i;
}

// Without "current.time" there is no telling which items are the next hours: none are filled.
TEST(CosmosWeather, NextHoursNeedTheCurrentTime) {
  ForecastParser parser;
  feedInPieces(parser,
               R"({"current":{"temperature_2m":70.0},"hourly":{"time":["2026-11-07T00:00","2026-11-07T01:00"],)"
               R"("temperature_2m":[60,61]}})",
               64);
  ASSERT_FALSE(parser.hasError());
  for (int i = 0; i < Forecast::kNext; ++i) EXPECT_EQ(parser.result().next[i].hour, -1) << i;
}

TEST(CosmosWeather, MissingFieldsStayUnset) {
  ForecastParser parser;
  feedInPieces(parser, R"({"current":{"weather_code":61},"daily":{"temperature_2m_max":[]}})", 64);
  EXPECT_FALSE(parser.result().valid);
  EXPECT_EQ(parser.result().rainChance, -1);
  EXPECT_EQ(parser.result().code, 61);
}

TEST(CosmosWeather, KindsForWmoCodes) {
  EXPECT_EQ(kindForCode(0), Kind::Clear);
  EXPECT_EQ(kindForCode(2), Kind::PartlyCloudy);
  EXPECT_EQ(kindForCode(45), Kind::Fog);
  EXPECT_EQ(kindForCode(63), Kind::Rain);
  EXPECT_EQ(kindForCode(75), Kind::Snow);
  EXPECT_EQ(kindForCode(81), Kind::Showers);
  EXPECT_EQ(kindForCode(99), Kind::Thunder);
  EXPECT_EQ(kindForCode(42), Kind::Unknown);
}

TEST(CosmosWeather, NightIsBeforeSunriseOrFromSunset) {
  const int rise = 6 * 60 + 41, set = 17 * 60 + 42;
  EXPECT_TRUE(isNight(23 * 60, rise, set));
  EXPECT_TRUE(isNight(3 * 60, rise, set));
  EXPECT_TRUE(isNight(set, rise, set));
  EXPECT_FALSE(isNight(rise, rise, set));
  EXPECT_FALSE(isNight(12 * 60, rise, set));
  EXPECT_FALSE(isNight(23 * 60, -1, set));
  EXPECT_FALSE(isNight(23 * 60, rise, -1));
}

TEST(CosmosWeather, Urls) {
  char url[512];
  ASSERT_TRUE(forecastUrl(40.7580, -73.9855, 'F', url, sizeof(url)));
  EXPECT_NE(std::string(url).find("latitude=40.7580&longitude=-73.9855"), std::string::npos);
  EXPECT_NE(std::string(url).find("temperature_unit=fahrenheit&wind_speed_unit=mph"), std::string::npos);
  EXPECT_NE(std::string(url).find("forecast_days=10"), std::string::npos);  // 7b3: today and nine days
  EXPECT_NE(std::string(url).find("timezone=auto"), std::string::npos);
  EXPECT_FALSE(forecastUrl(1, 2, 'C', url, 40));

  EXPECT_TRUE(isUsZip("10036"));
  EXPECT_FALSE(isUsZip("1120"));
  EXPECT_FALSE(isUsZip("London"));
  ASSERT_TRUE(placeUrl("10036", url, sizeof(url)));
  EXPECT_STREQ(url, "https://api.zippopotam.us/us/10036");
  ASSERT_TRUE(placeUrl("Saint Paul", url, sizeof(url)));
  EXPECT_NE(std::string(url).find("name=Saint%20Paul"), std::string::npos);
}

TEST(CosmosWeather, ParsesAZippopotamPlace) {
  PlaceParser parser;
  feedInPieces(parser,
               R"({"post code": "10036", "country": "United States", "country abbreviation": "US", "places": )"
               R"([{"place name": "New York", "longitude": "-73.9855", "state": "New York", )"
               R"("state abbreviation": "NY", "latitude": "40.7580"}]})",
               5);
  const Place& p = parser.result();
  ASSERT_TRUE(p.valid);
  EXPECT_STREQ(p.name, "New York");
  EXPECT_NEAR(p.latitude, 40.7580, 1e-6);
  EXPECT_NEAR(p.longitude, -73.9855, 1e-6);
}

TEST(CosmosWeather, ParsesAnOpenMeteoGeocodingPlace) {
  PlaceParser parser;
  feedInPieces(parser,
               R"({"results":[{"id":2643743,"name":"London","latitude":51.50853,"longitude":-0.12574,)"
               R"("elevation":25.0,"country_code":"GB","country":"United Kingdom"},)"
               R"({"id":6058560,"name":"London","latitude":42.98339,"longitude":-81.23304}],)"
               R"("generationtime_ms":0.6})",
               11);
  const Place& p = parser.result();
  ASSERT_TRUE(p.valid);
  EXPECT_STREQ(p.name, "London");
  EXPECT_NEAR(p.latitude, 51.50853, 1e-6);
  EXPECT_NEAR(p.longitude, -0.12574, 1e-6);
}

TEST(CosmosWeather, NoPlaceFound) {
  PlaceParser parser;
  feedInPieces(parser, R"({"generationtime_ms":0.3})", 64);
  EXPECT_FALSE(parser.result().valid);
}

TEST(CosmosWeather, ReadsTheUtcOffset) {
  for (size_t piece : {size_t{1}, size_t{11}, sizeof(kFullForecast)}) {
    ForecastParser parser;
    feedInPieces(parser, kFullForecast, piece);
    int32_t seconds = 0;
    ASSERT_TRUE(parser.utcOffsetSeconds(seconds));
    EXPECT_EQ(seconds, -18000);
  }
  ForecastParser none;
  feedInPieces(none, R"({"current":{"temperature_2m":1,"utc_offset_seconds":3600}})", 64);
  int32_t seconds = 0;
  EXPECT_FALSE(none.utcOffsetSeconds(seconds));  // only the top-level key counts
}

TEST(CosmosWeather, ReadsTheZoneName) {
  const char* body = R"({"latitude":40.7,"utc_offset_seconds":-18000,"timezone":"America/New_York",)"
                     R"("timezone_abbreviation":"GMT-5","current":{"time":"2026-12-03T19:00","timezone":"X/Y"}})";
  for (size_t piece : {size_t{1}, size_t{7}, size_t{400}}) {
    ForecastParser parser;
    feedInPieces(parser, body, piece);
    EXPECT_STREQ(parser.zoneName(), "America/New_York");  // only the top-level key counts
  }
  ForecastParser none;
  feedInPieces(none, R"({"utc_offset_seconds":0})", 64);
  EXPECT_STREQ(none.zoneName(), "");
}

TEST(CosmosWeather, UtcOffsetToClockQuarterHours) {
  uint8_t q = 0;
  ASSERT_TRUE(utcOffsetQuarterHours(-18000, q));  // New York, standard time
  EXPECT_EQ(q, 48 - 20);
  ASSERT_TRUE(utcOffsetQuarterHours(-14400, q));  // New York, daylight saving
  EXPECT_EQ(q, 48 - 16);
  ASSERT_TRUE(utcOffsetQuarterHours(20700, q));  // Kathmandu +5:45
  EXPECT_EQ(q, 48 + 23);
  ASSERT_TRUE(utcOffsetQuarterHours(0, q));
  EXPECT_EQ(q, 48);
  ASSERT_TRUE(utcOffsetQuarterHours(50400, q));  // Kiritimati +14
  EXPECT_EQ(q, 104);
  EXPECT_FALSE(utcOffsetQuarterHours(-46800, q));  // below -12
  EXPECT_FALSE(utcOffsetQuarterHours(1234, q));    // not a quarter hour
}
