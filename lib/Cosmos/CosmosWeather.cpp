#include "CosmosWeather.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace cosmos::weather {
namespace {

void copyToken(char* out, const size_t outSize, const char* value, size_t length) {
  if (length >= outSize) length = outSize - 1;
  std::memcpy(out, value, length);
  out[length] = '\0';
}

bool parseNumber(const char* value, const size_t length, double& out) {
  char buffer[32];
  if (length == 0 || length >= sizeof(buffer)) return false;
  std::memcpy(buffer, value, length);
  buffer[length] = '\0';
  char* end = nullptr;
  out = std::strtod(buffer, &end);
  return end != buffer;
}

int16_t rounded(const double value) { return static_cast<int16_t>(std::lround(value)); }

// Percent-encodes a place name for a query string.
bool appendEncoded(const char* text, char*& out, const char* end) {
  static const char kHex[] = "0123456789ABCDEF";
  for (const unsigned char* p = reinterpret_cast<const unsigned char*>(text); *p; ++p) {
    const bool plain = (*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '-' ||
                       *p == '.' || *p == '_';
    if (plain) {
      if (out + 1 >= end) return false;
      *out++ = static_cast<char>(*p);
    } else {
      if (out + 3 >= end) return false;
      *out++ = '%';
      *out++ = kHex[*p >> 4];
      *out++ = kHex[*p & 0x0F];
    }
  }
  *out = '\0';
  return true;
}

}  // namespace

Kind kindForCode(const int code) {
  switch (code) {
    case 0:
      return Kind::Clear;
    case 1:
      return Kind::MostlyClear;
    case 2:
      return Kind::PartlyCloudy;
    case 3:
      return Kind::Cloudy;
    case 45:
    case 48:
      return Kind::Fog;
    case 51:
    case 53:
    case 55:
      return Kind::Drizzle;
    case 56:
    case 57:
    case 66:
    case 67:
      return Kind::FreezingRain;
    case 61:
    case 63:
      return Kind::Rain;
    case 65:
      return Kind::HeavyRain;
    case 71:
    case 73:
    case 75:
    case 77:
      return Kind::Snow;
    case 80:
    case 81:
    case 82:
      return Kind::Showers;
    case 85:
    case 86:
      return Kind::SnowShowers;
    case 95:
    case 96:
    case 99:
      return Kind::Thunder;
    default:
      return Kind::Unknown;
  }
}

bool isNight(const int minuteOfDay, const int sunrise, const int sunset) {
  if (sunrise < 0 || sunset < 0 || minuteOfDay < 0) return false;
  return minuteOfDay < sunrise || minuteOfDay >= sunset;
}

bool forecastUrl(const double latitude, const double longitude, const char units, char* out, const size_t outSize) {
  const bool celsius = units == 'C';
  const int written = std::snprintf(
      out, outSize,
      "https://api.open-meteo.com/v1/forecast?latitude=%.4f&longitude=%.4f"
      "&current=temperature_2m,apparent_temperature,relative_humidity_2m,weather_code,wind_speed_10m,"
      "wind_direction_10m"
      "&hourly=temperature_2m,weather_code,precipitation_probability,wind_speed_10m,uv_index"
      "&daily=weather_code,temperature_2m_max,temperature_2m_min,precipitation_probability_max,sunrise,sunset"
      "&temperature_unit=%s&wind_speed_unit=%s&timezone=auto&forecast_days=10",
      latitude, longitude, celsius ? "celsius" : "fahrenheit", celsius ? "kmh" : "mph");
  return written > 0 && static_cast<size_t>(written) < outSize;
}

bool utcOffsetQuarterHours(const int32_t seconds, uint8_t& biasedQuarterHours) {
  constexpr int32_t kQuarter = 15 * 60;
  if (seconds % kQuarter != 0) return false;
  const int32_t quarters = seconds / kQuarter + 48;
  if (quarters < 0 || quarters > 104) return false;
  biasedQuarterHours = static_cast<uint8_t>(quarters);
  return true;
}

const char* compassPoint(int degrees) {
  static const char* const kPoints[8] = {"N", "NE", "E", "SE", "S", "SW", "W", "NW"};
  degrees %= 360;
  if (degrees < 0) degrees += 360;
  return kPoints[((degrees * 2 + 45) / 90) % 8];
}

ForecastParser::ForecastParser()
    : json_(JsonCallbacks{this, &ForecastParser::onKey, &ForecastParser::onString, &ForecastParser::onNumber, nullptr,
                          &ForecastParser::onNull, &ForecastParser::onObjectStart, &ForecastParser::onObjectEnd,
                          &ForecastParser::onArrayStart, &ForecastParser::onArrayEnd}) {}

void ForecastParser::onKey(void* ctx, const char* key, const size_t length) {
  auto* self = static_cast<ForecastParser*>(ctx);
  copyToken(self->key_, sizeof(self->key_), key, length);
}

void ForecastParser::onObjectStart(void* ctx) {
  auto* self = static_cast<ForecastParser*>(ctx);
  ++self->depth_;
  // Depth 2 is a top-level section ("current", "daily", "daily_units"...).
  if (self->depth_ == 2) std::strncpy(self->section_, self->key_, sizeof(self->section_) - 1);
}

void ForecastParser::onObjectEnd(void* ctx) {
  auto* self = static_cast<ForecastParser*>(ctx);
  if (self->depth_ == 2) self->section_[0] = '\0';
  if (self->depth_ > 0) --self->depth_;
}

void ForecastParser::onArrayStart(void* ctx) {
  auto* self = static_cast<ForecastParser*>(ctx);
  self->inArray_ = true;
  self->arrayItems_ = 0;
}

void ForecastParser::onArrayEnd(void* ctx) { static_cast<ForecastParser*>(ctx)->inArray_ = false; }

void ForecastParser::onNull(void* ctx) { static_cast<ForecastParser*>(ctx)->nextItem(); }

namespace {

// Hourly items count from today's local midnight; the current hour's item
// plus 3, 6, ... 3 * kHours -> slots 0 .. kHours - 1.
int hourSlot(const int item, const int currentHour) {
  if (currentHour < 0) return -1;
  const int ahead = item - currentHour;
  return ahead > 0 && ahead % 3 == 0 && ahead / 3 <= Forecast::kHours ? ahead / 3 - 1 : -1;
}
// The current hour's item plus 1, 2, ... kNext -> slots 0 .. kNext - 1 (they run into tomorrow's items).
int nextSlot(const int item, const int currentHour) {
  if (currentHour < 0) return -1;
  const int ahead = item - currentHour;
  return ahead >= 1 && ahead <= Forecast::kNext ? ahead - 1 : -1;
}
// Daily items 1-9 (item 0 is today) -> slots 0-8 (Forecast::kDays).
int daySlot(const int item) { return item >= 1 && item <= Forecast::kDays ? item - 1 : -1; }
int8_t percent(const double value) { return static_cast<int8_t>(value < 0 ? 0 : (value > 100 ? 100 : value)); }

}  // namespace

void ForecastParser::onNumber(void* ctx, const char* value, const size_t length) {
  auto* self = static_cast<ForecastParser*>(ctx);
  const int item = self->nextItem();
  double number = 0;
  if (!parseNumber(value, length, number)) return;
  if (self->depth_ == 1 && item < 0 && std::strcmp(self->key_, "utc_offset_seconds") == 0) {
    self->utcOffset_ = static_cast<int32_t>(std::lround(number));
    self->hasUtcOffset_ = true;
    return;
  }
  if (self->depth_ != 2) return;
  Forecast& f = self->forecast_;
  const char* key = self->key_;
  if (std::strcmp(self->section_, "current") == 0 && item < 0) {
    if (std::strcmp(key, "temperature_2m") == 0) {
      f.temperature = rounded(number);
      f.valid = true;
    } else if (std::strcmp(key, "weather_code") == 0) {
      f.code = static_cast<uint8_t>(number);
    } else if (std::strcmp(key, "apparent_temperature") == 0) {
      f.feelsLike = rounded(number);
    } else if (std::strcmp(key, "relative_humidity_2m") == 0) {
      f.humidity = percent(number);
    } else if (std::strcmp(key, "wind_speed_10m") == 0) {
      f.windSpeed = rounded(number);
    } else if (std::strcmp(key, "wind_direction_10m") == 0) {
      f.windFrom = rounded(number);
    }
  } else if (std::strcmp(self->section_, "hourly") == 0 && item >= 0) {
    if (item < Forecast::kDayHours) {
      Forecast::DayHour& d = f.today[item];
      if (std::strcmp(key, "temperature_2m") == 0) {
        d.temperature = rounded(number);
        d.valid = true;
      } else if (std::strcmp(key, "weather_code") == 0) {
        d.code = static_cast<uint8_t>(number);
      } else if (std::strcmp(key, "precipitation_probability") == 0) {
        d.rainChance = percent(number);
      } else if (std::strcmp(key, "wind_speed_10m") == 0) {
        d.wind = rounded(number);
      } else if (std::strcmp(key, "uv_index") == 0) {
        d.uvTenths = static_cast<uint8_t>(number < 0 ? 0 : (number > 25 ? 250 : std::lround(number * 10)));
      }
    }
    const int slot = hourSlot(item, self->currentHour_);
    if (slot >= 0) {
      Forecast::Hour& h = f.hours[slot];
      if (std::strcmp(key, "temperature_2m") == 0) {
        h.temperature = rounded(number);
      } else if (std::strcmp(key, "weather_code") == 0) {
        h.code = static_cast<uint8_t>(number);
      } else if (std::strcmp(key, "precipitation_probability") == 0) {
        h.rainChance = percent(number);
      }
    }
    const int next = nextSlot(item, self->currentHour_);
    if (next >= 0) {
      Forecast::Hour& h = f.next[next];
      if (std::strcmp(key, "temperature_2m") == 0) {
        h.temperature = rounded(number);
      } else if (std::strcmp(key, "weather_code") == 0) {
        h.code = static_cast<uint8_t>(number);
      } else if (std::strcmp(key, "precipitation_probability") == 0) {
        h.rainChance = percent(number);
      }
    }
  } else if (std::strcmp(self->section_, "daily") == 0 && item == 0) {
    if (std::strcmp(key, "temperature_2m_max") == 0) {
      f.high = rounded(number);
    } else if (std::strcmp(key, "temperature_2m_min") == 0) {
      f.low = rounded(number);
    } else if (std::strcmp(key, "precipitation_probability_max") == 0) {
      f.rainChance = percent(number);
    }
  } else if (std::strcmp(self->section_, "daily") == 0 && daySlot(item) >= 0) {
    Forecast::Day& d = f.days[daySlot(item)];
    if (std::strcmp(key, "temperature_2m_max") == 0) {
      d.high = rounded(number);
    } else if (std::strcmp(key, "temperature_2m_min") == 0) {
      d.low = rounded(number);
    } else if (std::strcmp(key, "weather_code") == 0) {
      d.code = static_cast<uint8_t>(number);
    }
  }
}

// Times: hourly "2026-11-07T18:00", daily "2026-11-08", sunrise "2026-11-07T06:41".
void ForecastParser::onString(void* ctx, const char* value, const size_t length) {
  auto* self = static_cast<ForecastParser*>(ctx);
  const int item = self->nextItem();
  if (self->depth_ == 1 && item < 0 && std::strcmp(self->key_, "timezone") == 0) {
    const size_t n = length < sizeof(self->zoneName_) ? length : 0;  // a name that does not fit is no name
    std::memcpy(self->zoneName_, value, n);
    self->zoneName_[n] = '\0';
    return;
  }
  if (self->depth_ != 2 || std::strcmp(self->key_, "time") != 0) {
    if (self->depth_ == 2 && item == 0 && length >= 16 && std::strcmp(self->section_, "daily") == 0) {
      const int minutes =
          ((value[11] - '0') * 10 + (value[12] - '0')) * 60 + (value[14] - '0') * 10 + (value[15] - '0');
      if (std::strcmp(self->key_, "sunrise") == 0) self->forecast_.sunrise = static_cast<int16_t>(minutes);
      if (std::strcmp(self->key_, "sunset") == 0) self->forecast_.sunset = static_cast<int16_t>(minutes);
    }
    return;
  }
  if (std::strcmp(self->section_, "current") == 0 && item < 0 && length >= 13) {
    self->currentHour_ = static_cast<int8_t>((value[11] - '0') * 10 + (value[12] - '0'));
  } else if (std::strcmp(self->section_, "hourly") == 0 && length >= 13) {
    const int8_t hour = static_cast<int8_t>((value[11] - '0') * 10 + (value[12] - '0'));
    if (hourSlot(item, self->currentHour_) >= 0) self->forecast_.hours[hourSlot(item, self->currentHour_)].hour = hour;
    if (nextSlot(item, self->currentHour_) >= 0) self->forecast_.next[nextSlot(item, self->currentHour_)].hour = hour;
  } else if (std::strcmp(self->section_, "daily") == 0 && daySlot(item) >= 0 && length >= 10) {
    const int year = (value[0] - '0') * 1000 + (value[1] - '0') * 100 + (value[2] - '0') * 10 + (value[3] - '0');
    const unsigned month = static_cast<unsigned>((value[5] - '0') * 10 + (value[6] - '0'));
    const unsigned day = static_cast<unsigned>((value[8] - '0') * 10 + (value[9] - '0'));
    // Days since 1970-01-01 (a Thursday), H. Hinnant's days_from_civil.
    const int y = year - (month <= 2 ? 1 : 0);
    const int era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);
    const unsigned doy = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
    const long days = era * 146097L + static_cast<long>(yoe * 365 + yoe / 4 - yoe / 100 + doy) - 719468L;
    self->forecast_.days[daySlot(item)].weekday = static_cast<int8_t>(((days % 7) + 11) % 7);
  }
}

bool isUsZip(const char* query) {
  if (!query) return false;
  for (int i = 0; i < 5; ++i) {
    if (query[i] < '0' || query[i] > '9') return false;
  }
  return query[5] == '\0';
}

bool placeUrl(const char* query, char* out, const size_t outSize) {
  if (!query || !*query || !out || outSize == 0) return false;
  if (isUsZip(query)) {
    const int written = std::snprintf(out, outSize, "https://api.zippopotam.us/us/%s", query);
    return written > 0 && static_cast<size_t>(written) < outSize;
  }
  const char* prefix = "https://geocoding-api.open-meteo.com/v1/search?count=1&language=en&format=json&name=";
  const size_t prefixLength = std::strlen(prefix);
  if (prefixLength >= outSize) return false;
  std::memcpy(out, prefix, prefixLength + 1);
  char* cursor = out + prefixLength;
  return appendEncoded(query, cursor, out + outSize);
}

PlaceParser::PlaceParser()
    : json_(JsonCallbacks{this, &PlaceParser::onKey, &PlaceParser::onValue, &PlaceParser::onValue, nullptr, nullptr,
                          nullptr, &PlaceParser::onObjectEnd, nullptr, nullptr}) {}

void PlaceParser::onKey(void* ctx, const char* key, const size_t length) {
  auto* self = static_cast<PlaceParser*>(ctx);
  copyToken(self->key_, sizeof(self->key_), key, length);
}

void PlaceParser::onValue(void* ctx, const char* value, const size_t length) {
  auto* self = static_cast<PlaceParser*>(ctx);
  if (self->done_) return;
  Place& p = self->place_;
  double number = 0;
  if ((std::strcmp(self->key_, "place name") == 0 || std::strcmp(self->key_, "name") == 0) && !self->haveName_) {
    copyToken(p.name, sizeof(p.name), value, length);
    self->haveName_ = true;
  } else if (std::strcmp(self->key_, "latitude") == 0 && !self->haveLatitude_ && parseNumber(value, length, number)) {
    p.latitude = number;
    self->haveLatitude_ = true;
  } else if (std::strcmp(self->key_, "longitude") == 0 && !self->haveLongitude_ && parseNumber(value, length, number)) {
    p.longitude = number;
    self->haveLongitude_ = true;
  }
  self->key_[0] = '\0';
}

void PlaceParser::onObjectEnd(void* ctx) { static_cast<PlaceParser*>(ctx)->finishIfComplete(); }

void PlaceParser::finishIfComplete() {
  if (haveName_ && haveLatitude_ && haveLongitude_) {
    place_.valid = true;
    done_ = true;
  }
}

// --- The day's summary ------------------------------------------------------

namespace {

bool isWet(const Kind kind) {
  switch (kind) {
    case Kind::Drizzle:
    case Kind::Rain:
    case Kind::HeavyRain:
    case Kind::FreezingRain:
    case Kind::Snow:
    case Kind::Showers:
    case Kind::SnowShowers:
    case Kind::Thunder:
      return true;
    default:
      return false;
  }
}

// "2 pm" / "14:00".
void hourText(const int hour, const bool clock12, char* out, const size_t size) {
  if (clock12) {
    std::snprintf(out, size, "%d %s", hour % 12 == 0 ? 12 : hour % 12, hour >= 12 ? "pm" : "am");
  } else {
    std::snprintf(out, size, "%02d:00", hour);
  }
}

// The sky's word for a stretch of hours: what most of them show.
const char* skyWord(const Forecast& f, const int from, const int to, const bool night) {
  int clear = 0, cloudy = 0, fog = 0, total = 0;
  for (int h = from; h < to; ++h) {
    if (!f.today[h].valid) continue;
    ++total;
    switch (kindForCode(f.today[h].code)) {
      case Kind::Clear:
      case Kind::MostlyClear:
        ++clear;
        break;
      case Kind::PartlyCloudy:
        break;  // partly: neither majority word
      case Kind::Fog:
        ++fog;
        break;
      default:
        ++cloudy;
        break;
    }
  }
  if (total == 0) return nullptr;
  if (fog * 2 > total) return "foggy";
  if (clear * 2 > total) return night ? "clear" : "sunny";
  if (cloudy * 2 > total) return "cloudy";
  return night ? "partly cloudy" : "partly sunny";
}

}  // namespace

void daySummary(const Forecast& f, const char units, const bool clock12, char* out, const size_t outSize) {
  if (outSize == 0) return;
  out[0] = '\0';
  int valid = 0;
  for (const auto& h : f.today) valid += h.valid ? 1 : 0;
  if (valid < 12) return;
  const bool celsius = units == 'C';
  // Daytime: sunrise (or 7 am) to sunset (or 6 pm); tonight: sunset to midnight.
  const int dayFrom = f.sunrise >= 0 ? std::max(6, f.sunrise / 60) : 7;
  const int dayTo = f.sunset >= 0 ? std::min(23, f.sunset / 60 + 1) : 18;
  const char* day = skyWord(f, dayFrom, dayTo, false);
  const char* night = skyWord(f, dayTo, Forecast::kDayHours, true);
  // The temperature's word from the high.
  const int high = celsius ? f.high : (f.high - 32) * 5 / 9;
  const char* warmth = high >= 32 ? "hot" : high >= 26 ? "warm" : high >= 18 ? "mild" : high >= 10 ? "cool" : "cold";
  // Rain: the first daytime hour at 50% or more, else a dry day.
  int rainAt = -1;
  bool wetKind = false;
  for (int h = dayFrom; h < Forecast::kDayHours; ++h) {
    if (f.today[h].valid && f.today[h].rainChance >= 50) {
      rainAt = h;
      wetKind = isWet(kindForCode(f.today[h].code));
      break;
    }
  }
  // Wind: breezy from 15 mph (24 km/h), windy from 25 mph (40 km/h).
  const int breezy = celsius ? 24 : 15;
  const int windy = celsius ? 40 : 25;
  int windAt = -1;
  int windMax = 0;
  for (int h = dayFrom; h < Forecast::kDayHours; ++h) {
    if (!f.today[h].valid || f.today[h].wind < 0) continue;
    if (f.today[h].wind >= breezy && windAt < 0) windAt = h;
    windMax = std::max<int>(windMax, f.today[h].wind);
  }
  char when[16];
  char text[160];
  // "Sunny and warm"
  std::snprintf(text, sizeof(text), "%s and %s", day ? day : "mild", warmth);
  if (text[0] >= 'a' && text[0] <= 'z') text[0] = static_cast<char>(text[0] - 'a' + 'A');
  if (rainAt >= 0) {
    hourText(rainAt, clock12, when, sizeof(when));
    const size_t n = std::strlen(text);
    std::snprintf(text + n, sizeof(text) - n, ", %s likely from %s", wetKind ? "rain" : "showers", when);
  }
  if (windAt >= 0) {
    const size_t n = std::strlen(text);
    if (windAt <= dayFrom) {
      std::snprintf(text + n, sizeof(text) - n, ", %s", windMax >= windy ? "windy" : "breezy");
    } else {
      hourText(windAt, clock12, when, sizeof(when));
      std::snprintf(text + n, sizeof(text) - n, ", %s after %s", windMax >= windy ? "windy" : "breezy", when);
    }
  }
  if (night && (rainAt < 0 || rainAt < dayTo)) {
    const size_t n = std::strlen(text);
    std::snprintf(text + n, sizeof(text) - n, ", %s tonight", night);
  }
  std::snprintf(out, outSize, "%s.", text);
}

int dayLengthMinutes(const double latitude, const int dayOfYear) {
  constexpr double kPi = 3.14159265358979;
  const double gamma = 2.0 * kPi / 365.0 * (dayOfYear - 1);
  const double decl = 0.006918 - 0.399912 * std::cos(gamma) + 0.070257 * std::sin(gamma) -
                      0.006758 * std::cos(2 * gamma) + 0.000907 * std::sin(2 * gamma) - 0.002697 * std::cos(3 * gamma) +
                      0.00148 * std::sin(3 * gamma);
  const double lat = latitude * kPi / 180.0;
  // Sunrise and sunset at a zenith of 90.833 degrees.
  const double cosH =
      std::cos(90.833 * kPi / 180.0) / (std::cos(lat) * std::cos(decl)) - std::tan(lat) * std::tan(decl);
  if (cosH <= -1) return 24 * 60;
  if (cosH >= 1) return 0;
  const double hourAngle = std::acos(cosH) * 180.0 / kPi;
  return static_cast<int>(std::lround(8.0 * hourAngle));  // 2 x (ha / 15) hours, in minutes.
}

// --- Air quality ------------------------------------------------------------

int aqiBand(const int aqi) {
  if (aqi <= 50) return 0;
  if (aqi <= 100) return 1;
  if (aqi <= 150) return 2;
  if (aqi <= 200) return 3;
  if (aqi <= 300) return 4;
  return 5;
}

bool airUrl(const double latitude, const double longitude, char* out, const size_t outSize) {
  const int written = std::snprintf(out, outSize,
                                    "https://air-quality-api.open-meteo.com/v1/air-quality?latitude=%.4f&longitude=%.4f"
                                    "&current=us_aqi,pm2_5,ozone&timezone=auto",
                                    latitude, longitude);
  return written > 0 && static_cast<size_t>(written) < outSize;
}

AirParser::AirParser()
    : json_(JsonCallbacks{this, &AirParser::onKey, nullptr, &AirParser::onNumber, nullptr, nullptr,
                          &AirParser::onObjectStart, &AirParser::onObjectEnd, nullptr, nullptr}) {}

void AirParser::onKey(void* ctx, const char* key, const size_t length) {
  auto* self = static_cast<AirParser*>(ctx);
  copyToken(self->key_, sizeof(self->key_), key, length);
}

void AirParser::onObjectStart(void* ctx) {
  auto* self = static_cast<AirParser*>(ctx);
  ++self->depth_;
  if (self->depth_ == 2) std::strncpy(self->section_, self->key_, sizeof(self->section_) - 1);
}

void AirParser::onObjectEnd(void* ctx) {
  auto* self = static_cast<AirParser*>(ctx);
  if (self->depth_ == 2) self->section_[0] = '\0';
  if (self->depth_ > 0) --self->depth_;
}

void AirParser::onNumber(void* ctx, const char* value, const size_t length) {
  auto* self = static_cast<AirParser*>(ctx);
  double number = 0;
  if (self->depth_ != 2 || std::strcmp(self->section_, "current") != 0 || !parseNumber(value, length, number)) return;
  if (std::strcmp(self->key_, "us_aqi") == 0) {
    self->air_.aqi = rounded(number);
    self->air_.valid = true;
  } else if (std::strcmp(self->key_, "pm2_5") == 0) {
    self->air_.pm25Tenths = rounded(number * 10);
  } else if (std::strcmp(self->key_, "ozone") == 0) {
    self->air_.ozone = rounded(number);
  }
}

}  // namespace cosmos::weather
