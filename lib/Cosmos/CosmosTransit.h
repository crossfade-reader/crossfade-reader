#pragma once

#include <StreamingJsonParser.h>

#include <cstddef>
#include <cstdint>

// Next arrivals at one stop for the Cosmos home screen. Each parser is fed the
// response in chunks as it arrives and keeps only the soonest few arrivals
// that match the stop, so a large response never has to fit in memory.
namespace cosmos::transit {

// The systems of TransitSystems.h's table. 1 and 3 are as WriteInk wrote them (2 was its NYC bus, MTA Bus Time,
// which needs a key and is left out); London is the Underground, the other TfL modes have their own numbers. The
// numbers are saved nowhere new (settings.txt names a system by its key; the arrivals cache keys a stop by its
// number), so keep them stable: a removed system's number is not given to another (30 was VR, Finland, removed in
// 6c: its server only answers compressed).
enum class System : uint8_t {
  None = 0,
  NycSubway = 1,
  London = 3,
  StatenIsland = 4,
  Lirr = 5,
  MetroNorth = 6,
  Bart = 7,
  Link = 8,
  Marc = 9,
  Vre = 10,
  Brightline = 11,
  Pittsburgh = 12,
  CharlotteLynx = 13,
  SeptaRail = 14,
  Mbta = 15,
  MetroTransit = 16,
  PortlandStreetcar = 17,
  Dlr = 18,
  Overground = 19,
  Elizabeth = 20,
  LondonTrams = 21,
  IrishRail = 22,
  Luas = 23,
  WienerLinien = 24,
  Sncf = 25,
  Fgc = 26,
  MetroBilbao = 27,
  Krakow = 28,
  Hsl = 29,
  Sl = 31,
  Entur = 32,
  Mtr = 33,
  MtrLightRail = 34,
  QueenslandRail = 35,
  Adelaide = 36,
  Rtd = 37,
  SeptaMetro = 38,
  ClevelandRta = 39,
  CapMetro = 40,
  TtcStreetcars = 41,
  CTrain = 42,
  NjTransit = 43,
};

// Soonest arrivals, as UTC epoch seconds, sorted, each with its line.
struct Arrivals {
  static constexpr int kMax = 5;
  int64_t times[kMax] = {};
  char routes[kMax][12] = {};  // Each arrival's line, as the feed names it ("F", "B67", "Victoria").
  uint8_t count = 0;
  // The server's clock when it answered (0 if the response had none): the
  // screen counts minutes from it when the device has no clock of its own.
  int64_t serverTime = 0;

  void add(int64_t epoch, const char* routeName = nullptr);
};

// What a parser did with the feed's entries, for the log when a stop ends with no arrivals: how many it read and
// why the rest were left out.
struct Tally {
  uint16_t seen = 0;           // TfL: predictions in the answer. Subway: stop times at the stop's two platforms.
  uint16_t kept = 0;           // matched the stop's line and platform (the list keeps the soonest kMax of them)
  uint16_t keptOther = 0;      // matched the line at the other platform (the other direction)
  uint16_t otherLine = 0;      // another line
  uint16_t otherPlatform = 0;  // TfL: the stop's line at a platform that is neither
  uint16_t noTime = 0;         // no arrival time, or one that does not parse
  uint16_t past = 0;           // subway: before the feed's own clock
  uint16_t ending = 0;         // GTFS-realtime: the trip ends at this stop (nobody boards it)
  uint16_t otherEnd = 0;       // the trip ends somewhere the stop's direction does not lead (another line or way)
};

// The tally as the tail of a log line: "30 read: 4 kept, 8 the other way, 18 on other lines". Parts that are zero
// are left out ("0 read" when the answer was empty).
void describe(const Tally& tally, char* out, size_t outSize);

// "2026-11-06T12:42:05Z", "...05.123-05:00", "...05+00:00" -> UTC epoch seconds.
// A time without a zone is taken as UTC. False when it does not parse.
bool parseIsoTime(const char* text, size_t length, int64_t& epoch);

// ASCII case-insensitive "haystack contains needle" (an empty needle matches).
bool containsNoCase(const char* haystack, const char* needle);

// --- London: TfL Unified API, GET /StopPoint/<naptan id>/Arrivals (no key) ---
// A JSON array of predictions. line matches lineId or lineName ("victoria",
// "Victoria"); platform is a substring of platformName ("Northbound"), or the
// prediction's "direction" ("inbound", "outbound": the Overground, the Elizabeth
// line and the DLR name no bound on their platforms).
// Either may be empty to take every arrival. otherPlatform ("Southbound"), when given, collects the same line's
// arrivals at that platform in the same pass (the other direction), as the subway parser does.
bool tflUrl(const char* stopId, char* out, size_t outSize);

class TflParser {
 public:
  TflParser(const char* line, const char* platform, const char* otherPlatform = nullptr);
  // The platform words to go by ("Northbound", "Southbound") for a prediction that names no direction, when the
  // stop's own is a direction ("inbound"). The texts must outlive the parser.
  void setPlatformWords(const char* word, const char* otherWord) {
    word_ = word ? word : "";
    otherWord_ = otherWord ? otherWord : "";
  }
  void feed(const char* data, size_t length) { json_.feed(data, length); }
  bool hasError() const { return json_.hasError(); }
  const Arrivals& result() const { return arrivals_; }
  const Arrivals& other() const { return other_; }  // At otherPlatform.
  const Tally& tally() const { return tally_; }

 private:
  static void onKey(void* ctx, const char* key, size_t length);
  static void onString(void* ctx, const char* value, size_t length);
  static void onObjectStart(void* ctx);
  static void onObjectEnd(void* ctx);

  StreamingJsonParser json_;
  Arrivals arrivals_;
  Arrivals other_;
  Tally tally_;
  const char* line_;
  const char* platform_;
  const char* otherPlatform_;
  const char* word_ = "";
  const char* otherWord_ = "";
  char key_[24] = {};
  uint8_t depth_ = 0;
  // The prediction being read (the array's depth-1 objects).
  char lineId_[24] = {};
  char lineName_[24] = {};
  char platformName_[40] = {};
  char direction_[12] = {};
  int64_t expected_ = 0;
};

// --- NYC subway: GTFS-realtime protobuf, one feed per line group (no key) ---
// The feed URL for a route ("F" -> .../nyct%2Fgtfs-bdfm). False for an
// unknown route.
bool subwayFeedUrl(const char* route, char* out, size_t outSize);
// The feed's suffix alone ("F" -> "-bdfm", "6" -> ""), as a stop keeps it. False for an unknown route.
bool subwayFeedSuffix(const char* route, char* out, size_t outSize);

// Streams a FeedMessage and keeps the soonest arrivals at one direction's
// stops, and optionally at the other direction's in the same pass. Every list
// is comma separated:
//   stopIds   the stop_ids of the station for this direction ("R16N"; a station
//             with a stop per platform may have several)
//   routes    the route_ids to take ("7"; "7X" then counts too); empty for every
//             route. A trip the feed gives no route_id passes.
//   ends      when not empty, a trip counts only when its last stop_time_update
//             is at one of these stop_ids (where the direction leads: the way to
//             tell directions apart when both use the same stop_id, and lines
//             apart in a feed without route_ids)
// A trip that ends at the stop itself does not count (nobody boards it), unless
// ends names the stop too (BART and Metro Bilbao leave the terminal out of a
// trip, so the last station before it is the trip's last listed stop).
// Holds about 1 KB of state and never buffers the message, so a whole network's
// feed (Cleveland's and Calgary's are 1.6 MB) parses in place.
class GtfsRtParser {
 public:
  GtfsRtParser(const char* stopIds, const char* routes, const char* otherStopIds = nullptr,
               const char* ends = nullptr, const char* otherEnds = nullptr);
  void feed(const uint8_t* data, size_t length);
  bool hasError() const { return error_; }
  const Arrivals& result() const { return arrivals_; }
  const Arrivals& other() const { return other_; }  // At otherStopId.
  const Tally& tally() const { return tally_; }

 private:
  // Messages on the path FeedMessage > entity > trip_update > ...
  enum class Msg : uint8_t {
    Feed,
    Header,
    Entity,
    TripUpdate,
    Trip,
    StopTimeUpdate,
    StopTimeEvent,
    Other,
  };
  enum class Step : uint8_t { Tag, Varint, Length, Bytes, Fixed };
  static constexpr int kMaxDepth = 8;

  struct Frame {
    Msg msg;
    uint64_t end;  // Absolute offset where the message ends.
  };

  void onVarint(uint64_t value);
  void onBytesStart(uint64_t length);
  void onByte(uint8_t byte);
  void onBytesEnd();
  void pushMessage(Msg msg, uint64_t length);
  void popFinished();
  void endMessage(Msg msg);
  Msg parent() const { return frames_[depth_ - 1].msg; }

  Arrivals arrivals_;
  Arrivals other_;
  Tally tally_;
  char wantStop_[120] = {};
  char wantOther_[120] = {};
  char wantRoute_[40] = {};
  char wantEnds_[160] = {};
  char wantOtherEnds_[160] = {};
  Frame frames_[kMaxDepth] = {};
  uint8_t depth_ = 0;
  bool error_ = false;

  Step step_ = Step::Tag;
  uint64_t offset_ = 0;
  uint64_t varint_ = 0;
  uint8_t shift_ = 0;
  uint32_t field_ = 0;
  uint8_t wire_ = 0;
  uint64_t remaining_ = 0;  // Bytes left in a skipped or copied field.

  // The field being copied (route_id or stop_id), or skipped.
  char* copyTo_ = nullptr;
  uint8_t copyCap_ = 0;
  uint8_t copyLen_ = 0;

  // Current trip and stop_time_update.
  char route_[40] = {};
  char stop_[48] = {};
  char lastStop_[48] = {};    // the trip's last stop_time_update's stop
  int64_t pending_[2] = {};   // the trip's soonest time at this direction's stops [0] and the other's [1]
  int64_t arrival_ = 0;
  int64_t departure_ = 0;
  bool inDeparture_ = false;
};

}  // namespace cosmos::transit
