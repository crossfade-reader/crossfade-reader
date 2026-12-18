#pragma once

#include <StreamingJsonParser.h>

#include <cstddef>
#include <cstdint>

// Parsers for the Cosmos weather (Open-Meteo, no key) and place look-ups, ported from WriteInk
// (lib/Cosmos there). Each is fed the response body in chunks as it arrives, so nothing
// holds the whole body; StreamingJsonParser keeps a 2 KB token buffer.
namespace cosmos::weather {

// Open-Meteo WMO weather interpretation codes, grouped as the screen shows them.
enum class Kind : uint8_t {
  Unknown,
  Clear,
  MostlyClear,
  PartlyCloudy,
  Cloudy,
  Fog,
  Drizzle,
  Rain,
  HeavyRain,
  FreezingRain,
  Snow,
  Showers,
  SnowShowers,
  Thunder,
};

Kind kindForCode(int wmoCode);

// True when a local time of day (minutes after midnight) is after sunset or
// before sunrise. False when either time is unknown (-1), so the day look stays.
bool isNight(int minuteOfDay, int sunrise, int sunset);

// A forecast's parts, the same whatever number of days it holds (ForecastOf below).
struct ForecastHour {
  int8_t hour = -1;  // Local hour of day, 0-23; -1 when absent.
  int16_t temperature = 0;
  uint8_t code = 0;
  int8_t rainChance = -1;
};
struct ForecastDay {
  int8_t weekday = -1;  // 0 Sunday ... 6 Saturday; -1 when absent.
  int16_t high = 0;
  int16_t low = 0;
  uint8_t code = 0;
};
// Today's hours, local midnight to 11 pm: the day's curve, its summary
// and the UV on the weather pages.
struct ForecastDayHour {
  int16_t temperature = 0;
  int8_t rainChance = -1;  // Percent; -1 when absent.
  uint8_t code = 0;
  int16_t wind = -1;        // As the units; -1 when absent.
  uint8_t uvTenths = 0xFF;  // UV index x10; 0xFF when absent.
  bool valid = false;       // A temperature was read for this hour.
};

// DayCount: the days after today. The firmware's forecast is Forecast (nine: CrossFade 7b3's 10-day page);
// ForecastOf<5> is the layout before it, kept only so a saved file from then can still be read (CosmosModel.h).
template <int DayCount>
struct ForecastOf {
  // 3, 6, 9, 12, 15 and 18 hours from the fetch (WriteInk kept the first four; CrossFade's Home tiles want five
  // or more points).
  static constexpr int kHours = 6;
  static constexpr int kDays = DayCount;
  static constexpr int kNext = 6;  // The next six hours, one by one (CrossFade's weather tile and page).

  using Hour = ForecastHour;
  using Day = ForecastDay;
  using DayHour = ForecastDayHour;
  static constexpr int kDayHours = 24;

  bool valid = false;  // A current temperature was read.
  int16_t temperature = 0;
  int16_t high = 0;
  int16_t low = 0;
  int8_t rainChance = -1;  // Percent; -1 when the response had none.
  uint8_t code = 0;        // WMO code.
  int16_t feelsLike = 0;
  int8_t humidity = -1;    // Percent; -1 when absent.
  int16_t windSpeed = -1;  // mph or km/h, as the units; -1 when absent.
  int16_t windFrom = -1;   // Degrees the wind blows from; -1 when absent.
  int16_t sunrise = -1;    // Local minutes after midnight; -1 when absent.
  int16_t sunset = -1;
  Hour hours[kHours];
  Hour next[kNext];  // 1, 2, ... 6 hours from the fetch's hour
  Day days[kDays];
  DayHour today[kDayHours];
};

// Tomorrow and the eight days after (today is the forecast's own high, low and rain chance): ten days in all.
using Forecast = ForecastOf<9>;

// A forecast of fewer days in the larger one: everything it has, the days it lacks absent (weekday -1).
template <int Fewer>
void widen(const ForecastOf<Fewer>& in, Forecast& out) {
  static_assert(Fewer <= Forecast::kDays, "only to more days");
  out.valid = in.valid;
  out.temperature = in.temperature;
  out.high = in.high;
  out.low = in.low;
  out.rainChance = in.rainChance;
  out.code = in.code;
  out.feelsLike = in.feelsLike;
  out.humidity = in.humidity;
  out.windSpeed = in.windSpeed;
  out.windFrom = in.windFrom;
  out.sunrise = in.sunrise;
  out.sunset = in.sunset;
  for (int i = 0; i < Forecast::kHours; ++i) out.hours[i] = in.hours[i];
  for (int i = 0; i < Forecast::kNext; ++i) out.next[i] = in.next[i];
  for (int i = 0; i < Forecast::kDays; ++i) out.days[i] = i < Fewer ? in.days[i] : ForecastDay{};
  for (int i = 0; i < Forecast::kDayHours; ++i) out.today[i] = in.today[i];
}

// The day's one-line summary from today's hours ("Sunny and warm, breezy
// after 2 pm, clear tonight."), in English; empty when the hours are absent.
// units: 'F' or 'C' (for the temperature words and the wind); clock12: 12-hour times.
void daySummary(const Forecast& forecast, char units, bool clock12, char* out, size_t outSize);

// Day length in minutes at a latitude on a day of the year (1-366), from the
// Sun's declination (NOAA's approximation, refraction included).
int dayLengthMinutes(double latitude, int dayOfYear);

// Air quality now (Open-Meteo air quality, no key): the US AQI and its two
// usual drivers.
struct Air {
  bool valid = false;       // An AQI was read.
  int16_t aqi = -1;         // US AQI, 0-500.
  int16_t pm25Tenths = -1;  // PM2.5 in ug/m3 x10.
  int16_t ozone = -1;       // Ozone in ug/m3.
};

// The US AQI's band: 0 Good, 1 Moderate, 2 Unhealthy for sensitive groups,
// 3 Unhealthy, 4 Very unhealthy, 5 Hazardous.
int aqiBand(int aqi);

bool airUrl(double latitude, double longitude, char* out, size_t outSize);

class AirParser {
 public:
  AirParser();
  void feed(const char* data, size_t length) { json_.feed(data, length); }
  bool hasError() const { return json_.hasError(); }
  const Air& result() const { return air_; }

 private:
  static void onKey(void* ctx, const char* key, size_t length);
  static void onNumber(void* ctx, const char* value, size_t length);
  static void onObjectStart(void* ctx);
  static void onObjectEnd(void* ctx);

  StreamingJsonParser json_;
  Air air_;
  char key_[24] = {};
  char section_[12] = {};
  uint8_t depth_ = 0;
};

// The forecast URL's query for one place. units: 'F' or 'C'.
// Writes into out (always NUL-terminated); false when it does not fit.
bool forecastUrl(double latitude, double longitude, char units, char* out, size_t outSize);

// The reader's clock offset (quarter hours biased by 48: 0 = UTC-12:00,
// 104 = UTC+14:00) for a UTC offset in seconds. False when it is not a whole
// quarter hour or out of that range.
bool utcOffsetQuarterHours(int32_t seconds, uint8_t& biasedQuarterHours);

class ForecastParser {
 public:
  ForecastParser();
  void feed(const char* data, size_t length) { json_.feed(data, length); }
  bool hasError() const { return json_.hasError(); }
  const Forecast& result() const { return forecast_; }
  // The place's UTC offset now ("utc_offset_seconds" with timezone=auto:
  // daylight saving included). False when the answer had none.
  bool utcOffsetSeconds(int32_t& seconds) const {
    seconds = utcOffset_;
    return hasUtcOffset_;
  }
  // The place's time zone by name ("timezone" with timezone=auto: an IANA name such as "America/New_York"); ""
  // when the answer had none.
  const char* zoneName() const { return zoneName_; }

 private:
  static void onKey(void* ctx, const char* key, size_t length);
  static void onNumber(void* ctx, const char* value, size_t length);
  static void onString(void* ctx, const char* value, size_t length);
  static void onNull(void* ctx);
  static void onObjectStart(void* ctx);
  static void onObjectEnd(void* ctx);
  static void onArrayStart(void* ctx);
  static void onArrayEnd(void* ctx);

  // The array item a value belongs to, then moves on to the next.
  int nextItem() { return inArray_ ? arrayItems_++ : -1; }

  StreamingJsonParser json_;
  Forecast forecast_;
  char key_[32] = {};
  char section_[12] = {};
  uint8_t depth_ = 0;
  bool inArray_ = false;
  uint8_t arrayItems_ = 0;
  int8_t currentHour_ = -1;  // Local hour of "current.time"; the hourly items count from today's midnight.
  int32_t utcOffset_ = 0;
  bool hasUtcOffset_ = false;
  char zoneName_[48] = {};
};

// The compass point for a wind direction in degrees: "N", "NE"... "NW".
const char* compassPoint(int degrees);

struct Place {
  bool valid = false;  // Name and coordinates were read.
  double latitude = 0;
  double longitude = 0;
  char name[32] = {};
};

// True for a five-digit US ZIP code (looked up at api.zippopotam.us).
bool isUsZip(const char* query);
// The look-up URL for a ZIP code or a place name (Open-Meteo geocoding).
bool placeUrl(const char* query, char* out, size_t outSize);

// Reads the first place from either api.zippopotam.us ("place name",
// "latitude" and "longitude" as strings) or Open-Meteo geocoding ("results":
// [{"name", "latitude", "longitude"}]).
class PlaceParser {
 public:
  PlaceParser();
  void feed(const char* data, size_t length) { json_.feed(data, length); }
  bool hasError() const { return json_.hasError(); }
  const Place& result() const { return place_; }

 private:
  static void onKey(void* ctx, const char* key, size_t length);
  static void onValue(void* ctx, const char* value, size_t length);
  static void onObjectEnd(void* ctx);

  void finishIfComplete();

  StreamingJsonParser json_;
  Place place_;
  char key_[24] = {};
  bool haveName_ = false;
  bool haveLatitude_ = false;
  bool haveLongitude_ = false;
  bool done_ = false;
};

}  // namespace cosmos::weather
