#include "TransitReaders.h"

#include <StreamingJsonParser.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>

namespace cosmos::transit {
namespace {

void copy(char* out, const size_t cap, const char* text, size_t length) {
  if (cap == 0) return;
  if (length >= cap) length = cap - 1;
  std::memcpy(out, text, length);
  out[length] = '\0';
}
void copy(char* out, const size_t cap, const char* text) { copy(out, cap, text ? text : "", text ? std::strlen(text) : 0); }

char lower(const char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }

bool same(const char* a, const char* b) {
  while (*a && *b) {
    if (lower(*a++) != lower(*b++)) return false;
  }
  return *a == *b;
}

bool inList(const char* list, const char* token) {
  if (!*token) return false;
  const size_t length = std::strlen(token);
  for (const char* p = list; *p;) {
    const char* end = std::strchr(p, ',');
    const size_t n = end ? static_cast<size_t>(end - p) : std::strlen(p);
    if (n == length && std::memcmp(p, token, n) == 0) return true;
    if (!end) break;
    p = end + 1;
  }
  return false;
}

// The stop's fields, kept by the reader (ends are the GTFS-realtime parser's own, which keeps them itself).
struct Want {
  char id[48] = {};
  char line[40] = {};
  char direction[16] = {};
  char match[120] = {};
  char otherDirection[16] = {};
  char otherMatch[120] = {};

  explicit Want(const StopSpec& s) {
    copy(id, sizeof(id), s.id);
    copy(line, sizeof(line), s.line);
    copy(direction, sizeof(direction), s.direction);
    copy(match, sizeof(match), s.match);
    copy(otherDirection, sizeof(otherDirection), s.otherDirection);
    copy(otherMatch, sizeof(otherMatch), s.otherMatch);
  }
  bool lineOk(const char* value) const { return !line[0] || same(value, line); }
  // 0: the stop's direction; 1: the other one; -1: neither. A stop with no direction takes every one.
  int side(const char* value) const {
    if (!direction[0] || same(value, direction)) return 0;
    if (otherDirection[0] && same(value, otherDirection)) return 1;
    return -1;
  }
};

// --- GTFS-realtime and TfL: the parsers of CosmosTransit.h ------------------------------------------------------

class GtfsRtReader final : public StopReader {
 public:
  explicit GtfsRtReader(const StopSpec& s) : parser_(s.match, s.line, s.otherMatch, s.ends, s.otherEnds) {}
  void feed(const uint8_t* data, const size_t length) override { parser_.feed(data, length); }
  void finish() override {
    arrivals_ = parser_.result();
    other_ = parser_.other();
    tally_ = parser_.tally();
  }
  bool hasError() const override { return parser_.hasError(); }

 private:
  GtfsRtParser parser_;
};

class TflReader final : public StopReader {
 public:
  explicit TflReader(const StopSpec& s) : want_(s), parser_(want_.line, want_.direction, want_.otherDirection) {
    parser_.setPlatformWords(want_.match, want_.otherMatch);
  }
  void feed(const uint8_t* data, const size_t length) override {
    parser_.feed(reinterpret_cast<const char*>(data), length);
  }
  void finish() override {
    arrivals_ = parser_.result();
    other_ = parser_.other();
    tally_ = parser_.tally();
  }
  bool hasError() const override { return parser_.hasError(); }

 private:
  Want want_;
  TflParser parser_;
};

// --- JSON answers ------------------------------------------------------------------------------------------------

// Tracks where in the document the parser is: each open object or array is a level (the root is level 1), named
// by the key it is the value of; an object inside an array has the array's name.
class JsonReader : public StopReader {
 public:
  void feed(const uint8_t* data, const size_t length) override {
    json_.feed(reinterpret_cast<const char*>(data), length);
  }
  bool hasError() const override { return json_.hasError(); }

 protected:
  explicit JsonReader(const StopSpec& s)
      : want_(s),
        json_(JsonCallbacks{this, &JsonReader::keyCb, &JsonReader::stringCb, &JsonReader::numberCb,
                            &JsonReader::boolCb, &JsonReader::nullCb, &JsonReader::objectStartCb,
                            &JsonReader::objectEndCb, &JsonReader::arrayStartCb, &JsonReader::arrayEndCb}) {}

  // A string, number ("12"), or bool ("true" / "false") value of `key` in the object at depth(). Array elements
  // that are not objects come with the array's name.
  virtual void onValue(const char* key, const char* value, size_t length) = 0;
  virtual void onObjectStart() {}
  // depth() is still the ending object's.
  virtual void onObjectEnd() {}

  int depth() const { return depth_; }
  // The name of the level (1 .. depth()); "" for the root and beyond.
  const char* name(const int level) const { return level >= 1 && level <= depth_ && level <= kLevels ? names_[level - 1] : ""; }
  bool named(const int level, const char* text) const { return std::strcmp(name(level), text) == 0; }

  Want want_;

 private:
  static constexpr int kLevels = 14;
  static JsonReader* self(void* ctx) { return static_cast<JsonReader*>(ctx); }
  static void keyCb(void* ctx, const char* key, const size_t length) { copy(self(ctx)->key_, sizeof(self(ctx)->key_), key, length); }
  static void stringCb(void* ctx, const char* value, const size_t length) { self(ctx)->value(value, length); }
  static void numberCb(void* ctx, const char* value, const size_t length) { self(ctx)->value(value, length); }
  static void boolCb(void* ctx, const bool value) { self(ctx)->value(value ? "true" : "false", value ? 4 : 5); }
  static void nullCb(void* ctx) { self(ctx)->key_[0] = '\0'; }
  static void objectStartCb(void* ctx) {
    self(ctx)->open(false);
    self(ctx)->onObjectStart();
  }
  static void objectEndCb(void* ctx) {
    self(ctx)->onObjectEnd();
    self(ctx)->close();
  }
  static void arrayStartCb(void* ctx) { self(ctx)->open(true); }
  static void arrayEndCb(void* ctx) { self(ctx)->close(); }

  void value(const char* text, const size_t length) {
    const bool inArray = depth_ >= 1 && depth_ <= kLevels && array_[depth_ - 1];
    onValue(inArray ? name(depth_) : key_, text, length);
    if (!inArray) key_[0] = '\0';
  }
  void open(const bool array) {
    const bool parentArray = depth_ >= 1 && depth_ <= kLevels && array_[depth_ - 1];
    ++depth_;
    if (depth_ <= kLevels) {
      copy(names_[depth_ - 1], sizeof(names_[0]), parentArray ? names_[depth_ - 2] : key_);
      array_[depth_ - 1] = array;
    }
    key_[0] = '\0';
  }
  void close() {
    if (depth_ > 0) --depth_;
    key_[0] = '\0';
  }

  StreamingJsonParser json_;
  char key_[28] = {};
  char names_[kLevels][28] = {};
  bool array_[kLevels] = {};
  int depth_ = 0;
};

bool is(const char* key, const char* name) { return std::strcmp(key, name) == 0; }

// SEPTA Regional Rail, /api/Arrivals: {"<title>":[{"Northbound":[{...}]},{"Southbound":[{...}]}]}. Each train:
// "direction" N / S, "line", "depart_time" (the timetable's, local, no zone) and "status" ("On Time", "7 min").
class SeptaReader final : public JsonReader {
 public:
  explicit SeptaReader(const StopSpec& s) : JsonReader(s) {}

 protected:
  void onObjectStart() override {
    if (depth() == 5) direction_[0] = line_[0] = status_[0] = depart_[0] = '\0';
  }
  void onValue(const char* key, const char* value, const size_t length) override {
    if (depth() != 5) return;
    if (is(key, "direction")) copy(direction_, sizeof(direction_), value, length);
    else if (is(key, "line")) copy(line_, sizeof(line_), value, length);
    else if (is(key, "status")) copy(status_, sizeof(status_), value, length);
    else if (is(key, "depart_time")) copy(depart_, sizeof(depart_), value, length);
  }
  void onObjectEnd() override {
    if (depth() != 5) return;
    if (tally_.seen < UINT16_MAX) ++tally_.seen;
    int64_t when = 0;
    const int side = want_.side(direction_);
    if (!want_.lineOk(line_)) {
      ++tally_.otherLine;
    } else if (side < 0) {
      ++tally_.otherPlatform;
    } else if (!parseLocalTime(Zone::UsEastern, depart_, std::strlen(depart_), when)) {
      ++tally_.noTime;
    } else {
      // "7 min": late by that much. Anything else ("On Time") adds nothing.
      const int late = std::atoi(status_);
      if (late > 0 && late < 600) when += late * 60;
      ++(side == 0 ? tally_.kept : tally_.keptOther);
      (side == 0 ? arrivals_ : other_).add(when, line_);
    }
  }

 private:
  char direction_[4] = {};
  char line_[28] = {};
  char status_[16] = {};
  char depart_[28] = {};
};

// MBTA V3, /predictions: {"data":[{"attributes":{"arrival_time","departure_time","direction_id"},
// "relationships":{"route":{"data":{"id":"Red"}}}}]}. A train is boarded at its departure_time: a prediction
// without one (a train ending here, or one not yet timed) is left out.
class MbtaReader final : public JsonReader {
 public:
  explicit MbtaReader(const StopSpec& s) : JsonReader(s) {}

 protected:
  void onObjectStart() override {
    if (depth() == 3 && named(3, "data")) {
      route_[0] = direction_[0] = '\0';
      departure_ = 0;
    }
  }
  void onValue(const char* key, const char* value, const size_t length) override {
    if (!named(2, "data")) return;
    if (depth() == 4 && named(4, "attributes")) {
      if (is(key, "departure_time")) parseIsoTime(value, length, departure_);
      else if (is(key, "direction_id")) copy(direction_, sizeof(direction_), value, length);
    } else if (depth() == 6 && named(5, "route") && is(key, "id")) {
      copy(route_, sizeof(route_), value, length);
    }
  }
  void onObjectEnd() override {
    if (depth() != 3 || !named(3, "data")) return;
    if (tally_.seen < UINT16_MAX) ++tally_.seen;
    const int side = want_.side(direction_);
    if (!want_.lineOk(route_)) ++tally_.otherLine;
    else if (side < 0) ++tally_.otherPlatform;
    else if (departure_ <= 0) ++tally_.noTime;
    else {
      ++(side == 0 ? tally_.kept : tally_.keptOther);
      (side == 0 ? arrivals_ : other_).add(departure_, route_);
    }
  }

 private:
  char route_[28] = {};
  char direction_[4] = {};
  int64_t departure_ = 0;
};

// Metro Transit NexTrip v2: {"departures":[{"departure_time":1796358780,"route_id":"901","direction_id":0,
// "route_short_name":"Blue","schedule_relationship":"Scheduled"}]}.
class NexTripReader final : public JsonReader {
 public:
  explicit NexTripReader(const StopSpec& s) : JsonReader(s) {}

 protected:
  void onObjectStart() override {
    if (depth() == 3 && named(3, "departures")) {
      route_[0] = direction_[0] = name_[0] = relation_[0] = '\0';
      when_ = 0;
    }
  }
  void onValue(const char* key, const char* value, const size_t length) override {
    if (depth() != 3 || !named(3, "departures")) return;
    if (is(key, "departure_time")) when_ = std::strtoll(value, nullptr, 10);
    else if (is(key, "route_id")) copy(route_, sizeof(route_), value, length);
    else if (is(key, "route_short_name")) copy(name_, sizeof(name_), value, length);
    else if (is(key, "direction_id")) copy(direction_, sizeof(direction_), value, length);
    else if (is(key, "schedule_relationship")) copy(relation_, sizeof(relation_), value, length);
  }
  void onObjectEnd() override {
    if (depth() != 3 || !named(3, "departures")) return;
    if (tally_.seen < UINT16_MAX) ++tally_.seen;
    const int side = want_.side(direction_);
    if (!want_.lineOk(route_)) ++tally_.otherLine;
    else if (side < 0) ++tally_.otherPlatform;
    else if (when_ <= 0 || same(relation_, "Skipped") || same(relation_, "Canceled")) ++tally_.noTime;
    else {
      ++(side == 0 ? tally_.kept : tally_.keptOther);
      (side == 0 ? arrivals_ : other_).add(when_, name_[0] ? name_ : route_);
    }
  }

 private:
  char route_[16] = {};
  char name_[16] = {};
  char direction_[4] = {};
  char relation_[16] = {};
  int64_t when_ = 0;
};

// Wiener Linien, /ogd_realtime/monitor: data.monitors[].lines[] each with "name" (U1), "direction" (H / R) and
// departures.departure[].departureTime {"timePlanned","timeReal"}; message.serverTime.
class WienerLinienReader final : public JsonReader {
 public:
  explicit WienerLinienReader(const StopSpec& s) : JsonReader(s) {}

 protected:
  void onObjectStart() override {
    if (named(depth(), "lines") && depth() == linesDepth()) line_[0] = direction_[0] = '\0';
    if (named(depth(), "departureTime")) planned_ = real_ = 0;
  }
  void onValue(const char* key, const char* value, const size_t length) override {
    const int d = depth();
    if (d == linesDepth() && named(d, "lines")) {
      if (is(key, "name")) copy(line_, sizeof(line_), value, length);
      else if (is(key, "direction")) copy(direction_, sizeof(direction_), value, length);
    } else if (named(d, "departureTime")) {
      if (is(key, "timePlanned")) parseIsoTime(value, length, planned_);
      else if (is(key, "timeReal")) parseIsoTime(value, length, real_);
    } else if (named(d, "message") && is(key, "serverTime")) {
      parseIsoTime(value, length, arrivals_.serverTime);
      other_.serverTime = arrivals_.serverTime;
    }
  }
  void onObjectEnd() override {
    if (!named(depth(), "departureTime")) return;
    if (tally_.seen < UINT16_MAX) ++tally_.seen;
    const int64_t when = real_ > 0 ? real_ : planned_;
    const int side = want_.side(direction_);
    if (!want_.lineOk(line_)) ++tally_.otherLine;
    else if (side < 0) ++tally_.otherPlatform;
    else if (when <= 0) ++tally_.noTime;
    else {
      ++(side == 0 ? tally_.kept : tally_.keptOther);
      (side == 0 ? arrivals_ : other_).add(when, line_);
    }
  }

 private:
  // data > monitors[] > {} > lines[] > {}: the line objects are level 6.
  static int linesDepth() { return 6; }
  char line_[16] = {};
  char direction_[4] = {};
  int64_t planned_ = 0;
  int64_t real_ = 0;
};

// Stockholm SL, /v1/sites/<id>/departures: {"departures":[{"direction_code":1,"state":"EXPECTED",
// "expected":"2026-12-04T05:30:30" (local, no zone),"scheduled":...,"line":{"designation":"11"}}]}.
class SlReader final : public JsonReader {
 public:
  explicit SlReader(const StopSpec& s) : JsonReader(s) {}

 protected:
  void onObjectStart() override {
    if (depth() == 3 && named(3, "departures")) {
      line_[0] = direction_[0] = state_[0] = '\0';
      expected_ = scheduled_ = 0;
    }
  }
  void onValue(const char* key, const char* value, const size_t length) override {
    if (!named(2, "departures")) return;
    if (depth() == 3) {
      if (is(key, "expected")) parseLocalTime(Zone::CentralEurope, value, length, expected_);
      else if (is(key, "scheduled")) parseLocalTime(Zone::CentralEurope, value, length, scheduled_);
      else if (is(key, "direction_code")) copy(direction_, sizeof(direction_), value, length);
      else if (is(key, "state")) copy(state_, sizeof(state_), value, length);
    } else if (depth() == 4 && named(4, "line") && is(key, "designation")) {
      copy(line_, sizeof(line_), value, length);
    }
  }
  void onObjectEnd() override {
    if (depth() != 3 || !named(3, "departures")) return;
    if (tally_.seen < UINT16_MAX) ++tally_.seen;
    const int64_t when = expected_ > 0 ? expected_ : scheduled_;
    const int side = want_.side(direction_);
    if (!want_.lineOk(line_)) ++tally_.otherLine;
    else if (side < 0) ++tally_.otherPlatform;
    else if (when <= 0 || same(state_, "CANCELLED")) ++tally_.noTime;
    else {
      ++(side == 0 ? tally_.kept : tally_.keptOther);
      (side == 0 ? arrivals_ : other_).add(when, line_);
    }
  }

 private:
  char line_[12] = {};
  char direction_[4] = {};
  char state_[16] = {};
  int64_t expected_ = 0;
  int64_t scheduled_ = 0;
};

// Entur journey planner (GraphQL): ...estimatedCalls[] of {"expectedDepartureTime","aimedDepartureTime",
// "quay":{"id"},"serviceJourney":{"line":{"publicCode"}}}. The quay tells the direction.
class EnturReader final : public JsonReader {
 public:
  explicit EnturReader(const StopSpec& s) : JsonReader(s) {}

 protected:
  void onObjectStart() override {
    if (call_ == 0 && named(depth(), "estimatedCalls")) {
      call_ = depth();
      line_[0] = quay_[0] = '\0';
      expected_ = aimed_ = 0;
    }
  }
  void onValue(const char* key, const char* value, const size_t length) override {
    if (call_ == 0) return;
    const int d = depth();
    if (d == call_) {
      if (is(key, "expectedDepartureTime")) parseIsoTime(value, length, expected_);
      else if (is(key, "aimedDepartureTime")) parseIsoTime(value, length, aimed_);
    } else if (named(d, "quay") && is(key, "id")) {
      copy(quay_, sizeof(quay_), value, length);
    } else if (named(d, "line") && is(key, "publicCode")) {
      copy(line_, sizeof(line_), value, length);
    }
  }
  void onObjectEnd() override {
    if (call_ == 0 || depth() != call_) return;
    call_ = 0;
    if (tally_.seen < UINT16_MAX) ++tally_.seen;
    const int64_t when = expected_ > 0 ? expected_ : aimed_;
    int side = 0;
    if (want_.match[0] || want_.otherMatch[0]) {
      side = inList(want_.match, quay_) ? 0 : inList(want_.otherMatch, quay_) ? 1 : -1;
    }
    if (!want_.lineOk(line_)) ++tally_.otherLine;
    else if (side < 0) ++tally_.otherPlatform;
    else if (when <= 0) ++tally_.noTime;
    else {
      ++(side == 0 ? tally_.kept : tally_.keptOther);
      (side == 0 ? arrivals_ : other_).add(when, line_);
    }
  }

 private:
  int call_ = 0;  // the depth of the call being read; 0 outside one
  char line_[12] = {};
  char quay_[28] = {};
  int64_t expected_ = 0;
  int64_t aimed_ = 0;
};

// NJ Transit's website departure board (GraphQL, unofficial): {"data":{"getTrainDepartureScreens":{"items":[
// {"trainID":"7875","destination":"Trenton &#9992","status":"in 7 Min","track":"4","line":"Northeast Corrdr",
// "departureDate":"9:11 PM"}]}}}. The time is the timetable's, of the day, in New York's clock, with no date and no
// clock of the answer's own: it is placed on the day that puts it from two hours before the device's clock to 22
// after (setNow()); "in 7 Min" (the board's countdown) counts from that clock instead. A cancelled train is left
// out. The direction is where the trains go: match and otherMatch are words of their destinations, comma separated
// (a stop with neither takes every train).
class NjTransitReader final : public JsonReader {
 public:
  explicit NjTransitReader(const StopSpec& s) : JsonReader(s) {}
  void setNow(const int64_t utc) override { now_ = utc; }
  void finish() override { arrivals_.serverTime = other_.serverTime = now_ > 0 ? now_ : 0; }

 protected:
  void onObjectStart() override {
    if (item_ == 0 && named(depth(), "items")) {
      item_ = depth();
      line_[0] = destination_[0] = status_[0] = time_[0] = '\0';
    }
  }
  void onValue(const char* key, const char* value, const size_t length) override {
    if (item_ == 0 || depth() != item_) return;
    if (is(key, "line"))
      copy(line_, sizeof(line_), value, length);
    else if (is(key, "destination"))
      copy(destination_, sizeof(destination_), value, length);
    else if (is(key, "status"))
      copy(status_, sizeof(status_), value, length);
    else if (is(key, "departureDate"))
      copy(time_, sizeof(time_), value, length);
  }
  void onObjectEnd() override {
    if (item_ == 0 || depth() != item_) return;
    item_ = 0;
    if (tally_.seen < UINT16_MAX) ++tally_.seen;
    int side = 0;
    if (want_.match[0] || want_.otherMatch[0]) {
      side = anyWord(want_.match, destination_) ? 0 : anyWord(want_.otherMatch, destination_) ? 1 : -1;
    }
    int64_t when = 0;
    if (!want_.lineOk(line_)) {
      ++tally_.otherLine;
    } else if (side < 0) {
      ++tally_.otherPlatform;
    } else if (containsNoCase(status_, "cancel") || !departs(when)) {
      ++tally_.noTime;
    } else {
      ++(side == 0 ? tally_.kept : tally_.keptOther);
      (side == 0 ? arrivals_ : other_).add(when, line_);
    }
  }

 private:
  // Whether a comma separated word of list is in text (case aside).
  static bool anyWord(const char* list, const char* text) {
    char word[40];
    for (const char* p = list; *p;) {
      const char* end = std::strchr(p, ',');
      const size_t n = end ? static_cast<size_t>(end - p) : std::strlen(p);
      if (n > 0 && n < sizeof(word)) {
        copy(word, sizeof(word), p, n);
        if (containsNoCase(text, word)) return true;
      }
      if (!end) break;
      p = end + 1;
    }
    return false;
  }
  // "9:11 PM", "12:05 AM" or "21:11" as minutes of the day; -1 when it is none of those.
  static int minuteOfDay(const char* text) {
    const char* p = text;
    while (*p == ' ') ++p;
    int hour = 0;
    int digits = 0;
    while (*p >= '0' && *p <= '9' && digits < 2) {
      hour = hour * 10 + (*p++ - '0');
      ++digits;
    }
    if (digits == 0 || *p++ != ':') return -1;
    if (p[0] < '0' || p[0] > '9' || p[1] < '0' || p[1] > '9') return -1;
    const int minute = (p[0] - '0') * 10 + (p[1] - '0');
    p += 2;
    while (*p == ' ') ++p;
    const char c = lower(*p);
    if (c == 'a' || c == 'p') {
      if (hour < 1 || hour > 12) return -1;
      hour = hour % 12 + (c == 'p' ? 12 : 0);
    }
    if (hour > 23 || minute > 59) return -1;
    return hour * 60 + minute;
  }
  // The train's time as UTC epoch seconds; false without a clock or a time.
  bool departs(int64_t& when) const {
    if (now_ <= 0) return false;
    // "in 7 Min": the board's own countdown.
    const char* in = status_;
    while (*in == ' ') ++in;
    if (lower(in[0]) == 'i' && lower(in[1]) == 'n' && in[2] == ' ') {
      const int minutes = std::atoi(in + 3);
      if (minutes > 0 && minutes < 600) {
        when = now_ + minutes * 60;
        return true;
      }
    }
    const int m = minuteOfDay(time_);
    if (m < 0) return false;
    // The day in New York (five hours behind UTC is close enough to name it), then the time on it.
    const int64_t days = (now_ - 5 * 3600) / 86400;
    int year = 0;
    int month = 0;
    int day = 0;
    civil(days, year, month, day);
    when = localToUtc(Zone::UsEastern, year, month, day, m / 60, m % 60, 0);
    while (when < now_ - 2 * 3600) when += 86400;
    while (when >= now_ + 22 * 3600) when -= 86400;
    return true;
  }
  // Days since 1970-01-01 to the civil date (Howard Hinnant's algorithm).
  static void civil(int64_t z, int& year, int& month, int& day) {
    z += 719468;
    const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe = static_cast<unsigned>(z - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    day = static_cast<int>(doy - (153 * mp + 2) / 5 + 1);
    month = static_cast<int>(mp < 10 ? mp + 3 : mp - 9);
    year = static_cast<int>(static_cast<int64_t>(yoe) + era * 400 + (month <= 2 ? 1 : 0));
  }

  int item_ = 0;  // the depth of the train being read; 0 outside one
  int64_t now_ = 0;
  char line_[28] = {};
  char destination_[48] = {};
  char status_[20] = {};
  char time_[12] = {};
};

// Hong Kong MTR, getSchedule.php: {"sys_time":"2026-12-04 12:26:14","data":{"TWL-CEN":{"UP":[{"time":
// "2026-12-04 12:27:10","valid":"Y"}],"DOWN":[...]}}}. Times are Hong Kong's, no zone written.
class HkMtrReader final : public JsonReader {
 public:
  explicit HkMtrReader(const StopSpec& s) : JsonReader(s) {}

 protected:
  void onObjectStart() override {
    if (depth() == 5) {
      when_ = 0;
      valid_ = true;
    }
  }
  void onValue(const char* key, const char* value, const size_t length) override {
    if (depth() == 1 && is(key, "sys_time")) {
      parseLocalTime(Zone::HongKong, value, length, arrivals_.serverTime);
      other_.serverTime = arrivals_.serverTime;
    } else if (depth() == 5) {
      if (is(key, "time")) parseLocalTime(Zone::HongKong, value, length, when_);
      else if (is(key, "valid")) valid_ = value[0] == 'Y';
    }
  }
  void onObjectEnd() override {
    if (depth() != 5 || !named(2, "data")) return;
    if (tally_.seen < UINT16_MAX) ++tally_.seen;
    const int side = want_.side(name(5));  // "UP" / "DOWN"
    if (side < 0) ++tally_.otherPlatform;
    else if (when_ <= 0 || !valid_) ++tally_.noTime;
    else {
      ++(side == 0 ? tally_.kept : tally_.keptOther);
      (side == 0 ? arrivals_ : other_).add(when_, want_.line);
    }
  }

 private:
  int64_t when_ = 0;
  bool valid_ = true;
};

// Hong Kong MTR Light Rail, lrt/getSchedule: {"platform_list":[{"platform_id":2,"route_list":[{"route_no":"507",
// "time_en":"8 mins","stop":0}]}],"system_time":"2026-12-04 12:26:13"}. "stop":1 marks a tram that does not run.
// The clock comes last, so the minutes are kept and turned into times at the end.
class HkLightRailReader final : public JsonReader {
 public:
  explicit HkLightRailReader(const StopSpec& s) : JsonReader(s) {}
  void finish() override {
    if (clock_ <= 0) return;
    arrivals_.serverTime = other_.serverTime = clock_;
    for (int side = 0; side < 2; ++side) {
      for (int i = 0; i < count_[side]; ++i) {
        (side == 0 ? arrivals_ : other_).add(clock_ + minutes_[side][i] * 60, routes_[side][i]);
      }
    }
  }

 protected:
  void onObjectStart() override {
    if (depth() == 3) platform_[0] = '\0';
    if (depth() == 5) {
      route_[0] = '\0';
      minutesNow_ = -1;
      runs_ = true;
    }
  }
  void onValue(const char* key, const char* value, const size_t length) override {
    if (depth() == 1 && is(key, "system_time")) {
      parseLocalTime(Zone::HongKong, value, length, clock_);
    } else if (depth() == 3 && is(key, "platform_id")) {
      copy(platform_, sizeof(platform_), value, length);
    } else if (depth() == 5 && named(5, "route_list")) {
      if (is(key, "route_no")) copy(route_, sizeof(route_), value, length);
      else if (is(key, "stop")) runs_ = value[0] == '0';
      else if (is(key, "time_en")) {
        // "8 mins", "1 min"; "Arriving", "Departing" and "-" count as now.
        minutesNow_ = (value[0] >= '0' && value[0] <= '9') ? std::atoi(value) : 0;
      }
    }
  }
  void onObjectEnd() override {
    if (depth() != 5 || !named(5, "route_list")) return;
    if (tally_.seen < UINT16_MAX) ++tally_.seen;
    const int side = want_.side(platform_);
    if (!want_.lineOk(route_)) ++tally_.otherLine;
    else if (side < 0) ++tally_.otherPlatform;
    else if (minutesNow_ < 0 || !runs_) ++tally_.noTime;
    else {
      ++(side == 0 ? tally_.kept : tally_.keptOther);
      if (count_[side] < Arrivals::kMax) {
        minutes_[side][count_[side]] = minutesNow_;
        copy(routes_[side][count_[side]], sizeof(routes_[0][0]), route_);
        ++count_[side];
      }
    }
  }

 private:
  char platform_[8] = {};
  char route_[12] = {};
  int minutesNow_ = -1;
  bool runs_ = true;
  int64_t clock_ = 0;
  // Each platform lists its trams soonest first, so the first kMax of a side are its soonest unless two platforms
  // feed one side; Arrivals::add sorts what is kept.
  int minutes_[2][Arrivals::kMax] = {};
  char routes_[2][Arrivals::kMax][12] = {};
  int count_[2] = {};
};

// --- XML answers -------------------------------------------------------------------------------------------------

// A small streaming XML scanner: start tags with their attributes, text and end tags, enough for the three feeds
// below (no namespaces, CDATA or DTDs; the five named entities are decoded).
class XmlReader : public StopReader {
 public:
  void feed(const uint8_t* data, const size_t length) override {
    for (size_t i = 0; i < length; ++i) step(static_cast<char>(data[i]));
  }
  bool hasError() const override { return false; }

 protected:
  virtual void onOpen(const char* /*tag*/) {}
  virtual void onAttribute(const char* /*tag*/, const char* /*name*/, const char* /*value*/) {}
  // The text directly inside `tag`, trimmed, given as the tag closes.
  virtual void onClose(const char* /*tag*/, const char* /*text*/) {}

 private:
  enum class State : uint8_t { Text, TagStart, Name, InTag, AttrName, AttrEq, AttrValue, Skip, EndName };

  static void push(char* buf, size_t& n, const size_t cap, const char c) {
    if (n + 1 < cap) buf[n++] = c;
    buf[n] = '\0';
  }
  // Replaces a finished "&name;" at the end of buf by its character.
  static void entity(char* buf, size_t& n) {
    static const struct {
      const char* name;
      char c;
    } kNamed[] = {{"&amp;", '&'}, {"&lt;", '<'}, {"&gt;", '>'}, {"&quot;", '"'}, {"&apos;", '\''}};
    for (const auto& e : kNamed) {
      const size_t len = std::strlen(e.name);
      if (n >= len && std::memcmp(buf + n - len, e.name, len) == 0) {
        n -= len;
        buf[n++] = e.c;
        buf[n] = '\0';
        return;
      }
    }
  }
  void closeTag(const char* tag) {
    size_t n = textLen_;
    while (n > 0 && (text_[n - 1] == ' ' || text_[n - 1] == '\n' || text_[n - 1] == '\r' || text_[n - 1] == '\t')) --n;
    text_[n] = '\0';
    const char* t = text_;
    while (*t == ' ' || *t == '\n' || *t == '\r' || *t == '\t') ++t;
    onClose(tag, t);
    textLen_ = 0;
    text_[0] = '\0';
  }
  void step(const char c) {
    switch (state_) {
      case State::Text:
        if (c == '<') {
          state_ = State::TagStart;
        } else {
          push(text_, textLen_, sizeof(text_), c);
          if (c == ';') entity(text_, textLen_);
        }
        break;
      case State::TagStart:
        nameLen_ = 0;
        name_[0] = '\0';
        if (c == '/') {
          state_ = State::EndName;
        } else if (c == '?' || c == '!') {
          state_ = State::Skip;
        } else {
          textLen_ = 0;  // text before a child element is not the element's own
          text_[0] = '\0';
          push(name_, nameLen_, sizeof(name_), c);
          state_ = State::Name;
        }
        break;
      case State::Name:
        if (c == ' ' || c == '\n' || c == '\r' || c == '\t') {
          onOpen(name_);
          state_ = State::InTag;
        } else if (c == '>') {
          onOpen(name_);
          state_ = State::Text;
        } else if (c == '/') {
          onOpen(name_);
          selfClose_ = true;
          state_ = State::InTag;
        } else {
          push(name_, nameLen_, sizeof(name_), c);
        }
        break;
      case State::InTag:
        if (c == '>') {
          if (selfClose_) closeTag(name_);
          selfClose_ = false;
          state_ = State::Text;
        } else if (c == '/') {
          selfClose_ = true;
        } else if (c != ' ' && c != '\n' && c != '\r' && c != '\t') {
          attrLen_ = 0;
          push(attr_, attrLen_, sizeof(attr_), c);
          state_ = State::AttrName;
        }
        break;
      case State::AttrName:
        if (c == '=') {
          state_ = State::AttrEq;
        } else if (c == '>') {
          state_ = State::Text;
        } else if (c != ' ') {
          push(attr_, attrLen_, sizeof(attr_), c);
        }
        break;
      case State::AttrEq:
        if (c == '"' || c == '\'') {
          quote_ = c;
          valueLen_ = 0;
          value_[0] = '\0';
          state_ = State::AttrValue;
        }
        break;
      case State::AttrValue:
        if (c == quote_) {
          onAttribute(name_, attr_, value_);
          state_ = State::InTag;
        } else {
          push(value_, valueLen_, sizeof(value_), c);
          if (c == ';') entity(value_, valueLen_);
        }
        break;
      case State::Skip:
        if (c == '>') state_ = State::Text;
        break;
      case State::EndName:
        if (c == '>') {
          closeTag(name_);
          state_ = State::Text;
        } else if (c != ' ') {
          push(name_, nameLen_, sizeof(name_), c);
        }
        break;
    }
  }

  State state_ = State::Text;
  bool selfClose_ = false;
  char quote_ = '"';
  char name_[40] = {};
  char attr_[32] = {};
  char value_[96] = {};
  char text_[96] = {};
  size_t nameLen_ = 0;
  size_t attrLen_ = 0;
  size_t valueLen_ = 0;
  size_t textLen_ = 0;
};

// NextBus / Umo public XML feed, command=predictions for one route and stop:
// <prediction epochTime="1796358704205" .../> (milliseconds). The address names the direction's own stop.
class UmoReader final : public XmlReader {
 public:
  explicit UmoReader(const StopSpec& s) : want_(s) {}

 protected:
  void onAttribute(const char* tag, const char* name, const char* value) override {
    if (!is(tag, "prediction") || !is(name, "epochTime")) return;
    const int64_t when = std::strtoll(value, nullptr, 10) / 1000;
    if (tally_.seen < UINT16_MAX) ++tally_.seen;
    if (when <= 0) {
      ++tally_.noTime;
    } else {
      ++tally_.kept;
      arrivals_.add(when, want_.line);
    }
  }

 private:
  Want want_;
};

// Irish Rail, getStationDataByCodeXML: one <objStationData> per train with <Servertime> (local, no zone),
// <Duein> (minutes), <Direction>, <Traintype> and <Locationtype> (O origin, S stop, D destination).
class IrishRailReader final : public XmlReader {
 public:
  explicit IrishRailReader(const StopSpec& s) : want_(s) {}

 protected:
  void onOpen(const char* tag) override {
    if (!is(tag, "objStationData")) return;
    server_ = 0;
    due_ = -1;
    direction_[0] = type_[0] = '\0';
    ends_ = false;
  }
  void onClose(const char* tag, const char* text) override {
    if (is(tag, "Servertime")) parseLocalTime(Zone::Dublin, text, std::strlen(text), server_);
    else if (is(tag, "Duein")) due_ = (*text >= '0' && *text <= '9') ? std::atoi(text) : -1;
    else if (is(tag, "Direction")) copy(direction_, sizeof(direction_), text);
    else if (is(tag, "Traintype")) copy(type_, sizeof(type_), text);
    else if (is(tag, "Locationtype")) ends_ = text[0] == 'D';
    else if (is(tag, "objStationData")) train();
  }

 private:
  void train() {
    if (tally_.seen < UINT16_MAX) ++tally_.seen;
    if (server_ > 0) arrivals_.serverTime = other_.serverTime = server_;
    const int side = want_.side(direction_);
    if (!want_.lineOk(type_)) ++tally_.otherLine;
    else if (ends_) ++tally_.ending;
    else if (side < 0) ++tally_.otherPlatform;
    else if (server_ <= 0 || due_ < 0) ++tally_.noTime;
    else {
      ++(side == 0 ? tally_.kept : tally_.keptOther);
      (side == 0 ? arrivals_ : other_).add(server_ + due_ * 60, type_);
    }
  }
  Want want_;
  int64_t server_ = 0;
  int due_ = -1;
  char direction_[28] = {};
  char type_[12] = {};
  bool ends_ = false;
};

// Luas forecasts: <stopInfo created="2026-12-04T04:26:15" ...><direction name="Inbound"><tram dueMins="5"
// destination="Broombridge"/></direction>...; dueMins is "DUE" for a tram at the stop and empty when none is
// forecast. created is Dublin's time, no zone written.
class LuasReader final : public XmlReader {
 public:
  explicit LuasReader(const StopSpec& s) : want_(s) {}

 protected:
  void onOpen(const char* tag) override {
    if (is(tag, "tram")) due_ = -1;
  }
  void onAttribute(const char* tag, const char* name, const char* value) override {
    if (is(tag, "stopInfo") && is(name, "created")) {
      parseLocalTime(Zone::Dublin, value, std::strlen(value), created_);
      arrivals_.serverTime = other_.serverTime = created_;
    } else if (is(tag, "direction") && is(name, "name")) {
      copy(direction_, sizeof(direction_), value);
    } else if (is(tag, "tram") && is(name, "dueMins")) {
      due_ = same(value, "DUE") ? 0 : (*value >= '0' && *value <= '9') ? std::atoi(value) : -1;
    }
  }
  void onClose(const char* tag, const char*) override {
    if (!is(tag, "tram")) return;
    if (tally_.seen < UINT16_MAX) ++tally_.seen;
    const int side = want_.side(direction_);
    if (side < 0) ++tally_.otherPlatform;
    else if (due_ < 0 || created_ <= 0) ++tally_.noTime;
    else {
      ++(side == 0 ? tally_.kept : tally_.keptOther);
      (side == 0 ? arrivals_ : other_).add(created_ + due_ * 60, want_.line);
    }
  }

 private:
  Want want_;
  int64_t created_ = 0;
  int due_ = -1;
  char direction_[16] = {};
};

template <typename T>
StopReader* build(void* memory, const StopSpec& stop) {
  return new (memory) T(stop);
}

}  // namespace

size_t readerBytes(const Reader kind) {
  switch (kind) {
    case Reader::GtfsRt:
      return sizeof(GtfsRtReader);
    case Reader::Tfl:
      return sizeof(TflReader);
    case Reader::Septa:
      return sizeof(SeptaReader);
    case Reader::Mbta:
      return sizeof(MbtaReader);
    case Reader::NexTrip:
      return sizeof(NexTripReader);
    case Reader::Umo:
      return sizeof(UmoReader);
    case Reader::IrishRail:
      return sizeof(IrishRailReader);
    case Reader::Luas:
      return sizeof(LuasReader);
    case Reader::WienerLinien:
      return sizeof(WienerLinienReader);
    case Reader::Sl:
      return sizeof(SlReader);
    case Reader::Entur:
      return sizeof(EnturReader);
    case Reader::HkMtr:
      return sizeof(HkMtrReader);
    case Reader::HkLightRail:
      return sizeof(HkLightRailReader);
    case Reader::NjTransit:
      return sizeof(NjTransitReader);
  }
  return 0;
}

StopReader* makeReader(const SystemInfo& info, const StopSpec& stop, void* memory) {
  if (!memory) return nullptr;
  switch (info.reader) {
    case Reader::GtfsRt:
      return build<GtfsRtReader>(memory, stop);
    case Reader::Tfl:
      return build<TflReader>(memory, stop);
    case Reader::Septa:
      return build<SeptaReader>(memory, stop);
    case Reader::Mbta:
      return build<MbtaReader>(memory, stop);
    case Reader::NexTrip:
      return build<NexTripReader>(memory, stop);
    case Reader::Umo:
      return build<UmoReader>(memory, stop);
    case Reader::IrishRail:
      return build<IrishRailReader>(memory, stop);
    case Reader::Luas:
      return build<LuasReader>(memory, stop);
    case Reader::WienerLinien:
      return build<WienerLinienReader>(memory, stop);
    case Reader::Sl:
      return build<SlReader>(memory, stop);
    case Reader::Entur:
      return build<EnturReader>(memory, stop);
    case Reader::HkMtr:
      return build<HkMtrReader>(memory, stop);
    case Reader::HkLightRail:
      return build<HkLightRailReader>(memory, stop);
    case Reader::NjTransit:
      return build<NjTransitReader>(memory, stop);
  }
  return nullptr;
}

void destroyReader(StopReader* reader) {
  if (reader) reader->~StopReader();
}

bool readsOtherDirection(const SystemInfo& info, const StopSpec& stop) {
  switch (info.reader) {
    case Reader::GtfsRt:
    case Reader::Entur:
    case Reader::NjTransit:
      return stop.otherMatch && *stop.otherMatch;
    case Reader::NexTrip:  // one direction per address
    case Reader::Umo:
      return false;
    default:
      return stop.otherDirection && *stop.otherDirection;
  }
}

}  // namespace cosmos::transit
