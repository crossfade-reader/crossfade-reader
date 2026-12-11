// The transit readers against saved real answers (test/cosmos/transit: one request to each system's official
// endpoint, 4 Dec 2026, the eight whole-network feeds at 21:24 UTC; scripts/transit/make_reader_cases.py wrote the
// fixtures and cases.tsv). Each case is a stop
// taken from the system's station list and the arrivals a correct reader keeps from the answer, worked out in
// Python, separately from this code.

#include <gtest/gtest.h>

#include <TransitReaders.h>
#include <TransitSystems.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

using namespace cosmos::transit;

namespace {

std::string slurp(const std::string& path) {
  std::ifstream in(path, std::ios::binary);
  std::stringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

std::vector<std::string> split(const std::string& text, const char sep) {
  std::vector<std::string> out;
  size_t at = 0;
  for (;;) {
    const size_t end = text.find(sep, at);
    out.push_back(text.substr(at, end == std::string::npos ? std::string::npos : end - at));
    if (end == std::string::npos) break;
    at = end + 1;
  }
  return out;
}

struct Case {
  std::string key, fixture, id, line, feed, direction, match, ends, otherDirection, otherMatch, otherEnds, note;
  std::vector<int64_t> expect, expectOther;
};

std::vector<int64_t> times(const std::string& text) {
  std::vector<int64_t> out;
  if (text.empty()) return out;
  for (const std::string& t : split(text, ',')) out.push_back(std::atoll(t.c_str()));
  return out;
}

std::vector<Case> cases() {
  std::vector<Case> out;
  std::ifstream in(std::string(COSMOS_TEST_DIR) + "/transit/cases.tsv");
  std::string line;
  while (std::getline(in, line)) {
    const auto p = split(line, '\t');
    if (p.size() < 14) continue;
    Case c;
    c.key = p[0];
    c.fixture = p[1];
    c.id = p[2];
    c.line = p[3];
    c.feed = p[4];
    c.direction = p[5];
    c.match = p[6];
    c.ends = p[7];
    c.otherDirection = p[8];
    c.otherMatch = p[9];
    c.otherEnds = p[10];
    c.expect = times(p[11]);
    c.expectOther = times(p[12]);
    c.note = p[13];
    out.push_back(c);
  }
  return out;
}

struct Read {
  Arrivals here, other;
  Tally tally;
  bool error = true;
};

// The answer fed to the system's reader in pieces of `piece` bytes, as a fetch delivers it.
Read readCase(const Case& c, const std::string& body, const size_t piece) {
  Read out;
  const SystemInfo* info = findSystem(c.key.c_str());
  if (!info) return out;
  StopSpec spec;
  spec.id = c.id.c_str();
  spec.line = c.line.c_str();
  spec.feed = c.feed.c_str();
  spec.direction = c.direction.c_str();
  spec.match = c.match.c_str();
  spec.ends = c.ends.c_str();
  spec.otherDirection = c.otherDirection.c_str();
  spec.otherMatch = c.otherMatch.c_str();
  spec.otherEnds = c.otherEnds.c_str();
  std::vector<char> memory(readerBytes(info->reader));
  StopReader* reader = makeReader(*info, spec, memory.data());
  if (!reader) return out;
  for (size_t at = 0; at < body.size(); at += piece) {
    reader->feed(reinterpret_cast<const uint8_t*>(body.data()) + at, std::min(piece, body.size() - at));
  }
  reader->finish();
  out.error = reader->hasError();
  out.here = reader->result();
  out.other = reader->other();
  out.tally = reader->tally();
  destroyReader(reader);
  return out;
}

void expectTimes(const Arrivals& got, const std::vector<int64_t>& want, const std::string& what) {
  EXPECT_EQ(static_cast<size_t>(got.count), std::min<size_t>(want.size(), Arrivals::kMax)) << what;
  for (int i = 0; i < got.count && static_cast<size_t>(i) < want.size(); ++i) {
    EXPECT_EQ(got.times[i], want[static_cast<size_t>(i)]) << what << ", arrival " << i;
  }
}

}  // namespace

// Every case of cases.tsv: the reader keeps exactly the arrivals worked out in Python, however the answer is cut
// into pieces.
TEST(TransitReaders, RealAnswersGiveTheExpectedArrivals) {
  const auto all = cases();
  ASSERT_GE(all.size(), 70u);
  std::map<std::string, int> perSystem;
  for (const Case& c : all) {
    const std::string body = slurp(std::string(COSMOS_TEST_DIR) + "/transit/fixtures/" + c.fixture);
    ASSERT_FALSE(body.empty()) << c.fixture;
    const std::string what = c.key + " / " + c.note + " (" + c.fixture + ")";
    for (const size_t piece : {size_t{1}, size_t{7}, size_t{1460}, body.size()}) {
      const Read r = readCase(c, body, piece);
      EXPECT_FALSE(r.error) << what;
      expectTimes(r.here, c.expect, what + ", piece " + std::to_string(piece));
      expectTimes(r.other, c.expectOther, what + ", the other way, piece " + std::to_string(piece));
      if (piece == 1) {
        char why[160];
        describe(r.tally, why, sizeof(why));
        printf("  tally: %-18s %s\n", c.key.c_str(), why);
      }
    }
    ++perSystem[c.key];
    printf("  case: %-18s %-34.34s %zu and %zu arrivals\n", c.key.c_str(), c.note.c_str(), c.expect.size(), c.expectOther.size());
  }
  // The systems whose real answer held trains for a listed stop when it was saved: every system in the table but
  // NJ Transit, whose answer gives no date (it needs the device's clock: NjTransitPlacesTheBoardsTimesByTheClock).
  printf("  systems with a real answer read: %zu\n", perSystem.size());
  EXPECT_EQ(perSystem.size(), static_cast<size_t>(systemCount() - 1));
  EXPECT_EQ(perSystem.count("njt"), 0u);
}

// A reader is a few KB at most, whatever the size of the answer it reads.
TEST(TransitReaders, ReadersStaySmall) {
  for (int i = 0; i < systemCount(); ++i) {
    const SystemInfo& s = systemAt(i);
    EXPECT_GT(readerBytes(s.reader), 0u) << s.key;
    EXPECT_LE(readerBytes(s.reader), 6u * 1024) << s.key;
  }
}

// A whole network's feed is read as it streams in, however large: nearly the limit's worth of other trips before
// a real answer leave its stop's arrivals as they were.
TEST(TransitReaders, AWholeNetworkFeedStreamsThrough) {
  const auto all = cases();
  const auto it = std::find_if(all.begin(), all.end(), [](const Case& c) { return c.key == "gcrta"; });
  ASSERT_NE(it, all.end());
  const auto varint = [](uint64_t v) {
    std::string out;
    for (; v >= 0x80; v >>= 7) out += static_cast<char>((v & 0x7F) | 0x80);
    return out + static_cast<char>(v);
  };
  const auto field = [&](const int number, const std::string& bytes) {
    return varint(static_cast<uint64_t>(number) << 3 | 2) + varint(bytes.size()) + bytes;
  };
  // entity { id, trip_update { trip { route_id }, stop_time_update { stop_id, arrival { time } } } }
  const std::string time = std::string(1, '\x10') + varint(1796419500);
  const std::string other =
      field(2, field(1, "f") + field(3, field(1, field(5, "66")) + field(2, field(4, "elsewhere") + field(2, time))));
  std::string body;
  while (body.size() < kFeedLimitBytes - 64 * 1024) body += other;
  body += slurp(std::string(COSMOS_TEST_DIR) + "/transit/fixtures/" + it->fixture);
  ASSERT_GT(body.size(), size_t{2} * 1024 * 1024);
  ASSERT_LE(body.size(), kFeedLimitBytes);
  for (const size_t piece : {size_t{1460}, size_t{64} * 1024}) {
    const Read r = readCase(*it, body, piece);
    EXPECT_FALSE(r.error);
    expectTimes(r.here, it->expect, "after " + std::to_string(body.size()) + " bytes");
    expectTimes(r.other, it->expectOther, "the other way");
  }
}

// --- Made-up answers in the real ones' shape, for what a saved night-time answer cannot show --------------------

namespace {

Read readText(const char* key, const StopSpec& spec, const std::string& body, const size_t piece = 5,
              const int64_t now = 0) {
  Read out;
  const SystemInfo* info = findSystem(key);
  if (!info) return out;
  std::vector<char> memory(readerBytes(info->reader));
  StopReader* reader = makeReader(*info, spec, memory.data());
  if (now > 0) reader->setNow(now);
  for (size_t at = 0; at < body.size(); at += piece) {
    reader->feed(reinterpret_cast<const uint8_t*>(body.data()) + at, std::min(piece, body.size() - at));
  }
  reader->finish();
  out.error = reader->hasError();
  out.here = reader->result();
  out.other = reader->other();
  out.tally = reader->tally();
  destroyReader(reader);
  return out;
}

}  // namespace

// Luas: minutes from the answer's own clock (Dublin time, no zone written); "DUE" is now; an empty dueMins is the
// "No trams forecast" line.
TEST(TransitReaders, LuasCountsFromItsOwnClock) {
  const std::string body =
      "<stopInfo created=\"2026-07-01T12:00:00\" stop=\"Ranelagh\" stopAbv=\"RAN\"><message>Green Line services "
      "operating normally</message><direction name=\"Inbound\"><tram dueMins=\"DUE\" destination=\"Broombridge\" />"
      "<tram dueMins=\"7\" destination=\"Parnell\" /></direction><direction name=\"Outbound\">"
      "<tram destination=\"Bride&apos;s Glen\" dueMins=\"4\" /><tram destination=\"No trams forecast\" dueMins=\"\" />"
      "</direction></stopInfo>";
  StopSpec stop;
  stop.id = "ran";
  stop.line = "green";
  stop.direction = "Inbound";
  stop.otherDirection = "Outbound";
  const Read r = readText("luas", stop, body);
  const int64_t noon = 1782903600;  // 12:00 in Dublin on 1 July is 11:00 UTC
  ASSERT_EQ(r.here.count, 2);
  EXPECT_EQ(r.here.times[0], noon);
  EXPECT_EQ(r.here.times[1], noon + 7 * 60);
  EXPECT_EQ(r.here.serverTime, noon);
  ASSERT_EQ(r.other.count, 1);
  EXPECT_EQ(r.other.times[0], noon + 4 * 60);
  EXPECT_EQ(r.tally.noTime, 1);
}

// Irish Rail: one element per train; a train that ends at the station is not one to board.
TEST(TransitReaders, IrishRailTrainsByDirectionAndKind) {
  const auto train = [](const char* due, const char* direction, const char* type, const char* location) {
    return std::string("<objStationData><Servertime>2026-12-04T08:00:10.123</Servertime><Traincode>E100</Traincode>"
                       "<Stationfullname>Dublin Pearse</Stationfullname><Duein>") +
           due + "</Duein><Late>1</Late><Direction>" + direction + "</Direction><Traintype>" + type +
           "</Traintype><Locationtype>" + location + "</Locationtype></objStationData>\r\n";
  };
  const std::string body = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\r\n<ArrayOfObjStationData xmlns=\"http://api.irishrail.ie/realtime/\">" +
                           train("3", "Northbound", "DART", "S") + train("9", "Southbound", "DART", "S") +
                           train("12", "Northbound", "Train", "S") + train("5", "Northbound", "DART", "D") +
                           train("20", "Northbound", "DART", "O") + "</ArrayOfObjStationData>";
  StopSpec stop;
  stop.id = "PERSE";
  stop.line = "DART";
  stop.direction = "Northbound";
  stop.otherDirection = "Southbound";
  Read r = readText("irish-rail", stop, body, 3);
  const int64_t clock = 1796371210;  // 08:00:10 in Dublin in December is UTC
  ASSERT_EQ(r.here.count, 2);
  EXPECT_EQ(r.here.times[0], clock + 3 * 60);
  EXPECT_EQ(r.here.times[1], clock + 20 * 60);
  ASSERT_EQ(r.other.count, 1);
  EXPECT_EQ(r.other.times[0], clock + 9 * 60);
  EXPECT_EQ(r.tally.otherLine, 1);  // the Commuter train
  EXPECT_EQ(r.tally.ending, 1);     // the DART that ends here
  // Every train, whichever way: no line, no direction.
  StopSpec all;
  all.id = "PERSE";
  r = readText("irish-rail", all, body);
  EXPECT_EQ(r.here.count, 4);
  EXPECT_EQ(r.other.count, 0);
}

// TfL: a stop set up by direction (inbound) also takes the predictions that name none, by the platform's word.
TEST(TransitReaders, TflFallsBackToThePlatformsWord) {
  const std::string body =
      R"([{"lineId":"victoria","lineName":"Victoria","platformName":"Northbound - Platform 6","direction":"outbound",)"
      R"("timestamp":"2026-12-04T06:00:00Z","expectedArrival":"2026-12-04T06:02:00Z"},)"
      R"({"lineId":"victoria","lineName":"Victoria","platformName":"Northbound - Platform 6",)"
      R"("timestamp":"2026-12-04T06:00:00Z","expectedArrival":"2026-12-04T06:05:00Z"},)"
      R"({"lineId":"victoria","lineName":"Victoria","platformName":"Southbound - Platform 5","direction":"",)"
      R"("timestamp":"2026-12-04T06:00:00Z","expectedArrival":"2026-12-04T06:03:00Z"},)"
      R"({"lineId":"victoria","lineName":"Victoria","platformName":"Southbound - Platform 5","direction":"inbound",)"
      R"("timestamp":"2026-12-04T06:00:00Z","expectedArrival":"2026-12-04T06:07:00Z"}])";
  StopSpec stop;
  stop.id = "940GZZLUOXC";
  stop.line = "victoria";
  stop.direction = "outbound";
  stop.otherDirection = "inbound";
  // Without the words, the two predictions with no direction belong to neither way.
  Read r = readText("tube", stop, body);
  EXPECT_EQ(r.here.count, 1);
  EXPECT_EQ(r.other.count, 1);
  EXPECT_EQ(r.tally.otherPlatform, 2);
  stop.match = "Northbound";
  stop.otherMatch = "Southbound";
  r = readText("tube", stop, body);
  ASSERT_EQ(r.here.count, 2);
  ASSERT_EQ(r.other.count, 2);
  EXPECT_EQ(r.here.times[1] - r.here.times[0], 180);
  EXPECT_EQ(r.other.times[1] - r.other.times[0], 240);
}

// SEPTA: the timetable's departure plus the delay its status names.
TEST(TransitReaders, SeptaAddsTheDelay) {
  const std::string body =
      R"({"Suburban Station Departures: July 1, 2026, 4:00 pm":[{"Northbound":[)"
      R"({"direction":"N","line":"Warminster","status":"On Time","depart_time":"2026-07-01 12:05:00.000"},)"
      R"({"direction":"N","line":"Paoli\/Thorndale","status":"7 min","depart_time":"2026-07-01 12:10:00.000"}]},)"
      R"({"Southbound":[{"direction":"S","line":"Warminster","status":"2 min","depart_time":"2026-07-01 12:01:00.000"}]}]})";
  StopSpec stop;
  stop.id = "Suburban Station";
  stop.direction = "N";
  stop.otherDirection = "S";
  Read r = readText("septa", stop, body);
  const int64_t noon = 1782921600;  // 12:00 in Philadelphia on 1 July is 16:00 UTC
  ASSERT_EQ(r.here.count, 2);
  EXPECT_EQ(r.here.times[0], noon + 5 * 60);
  EXPECT_EQ(r.here.times[1], noon + 17 * 60);  // 12:10 and 7 minutes late
  EXPECT_STREQ(r.here.routes[1], "Paoli/Thorn");  // an arrival's line keeps 11 bytes
  ASSERT_EQ(r.other.count, 1);
  EXPECT_EQ(r.other.times[0], noon + 3 * 60);
  stop.line = "Warminster";
  r = readText("septa", stop, body, 1);
  EXPECT_EQ(r.here.count, 1);
  EXPECT_EQ(r.tally.otherLine, 1);
}

// NJ Transit's departure board (unofficial; test/cosmos/transit/fixtures/njt.json is an invented answer in its
// shape, 6 Dec 2026): times of the day in New York's clock placed by the device's, the board's "in N Min" counted
// from that clock, a cancelled train left out, directions told by words of the destination.
TEST(TransitReaders, NjTransitPlacesTheBoardsTimesByTheClock) {
  const std::string body = slurp(std::string(COSMOS_TEST_DIR) + "/transit/fixtures/njt.json");
  ASSERT_FALSE(body.empty());
  StopSpec stop;
  stop.id = "HB";
  stop.line = "Coastline";
  stop.match = "Harbour Point";
  stop.otherMatch = "Riverton";
  const int64_t now = 1796090700;  // 21:05 in New York on 30 November 2026 (02:05 UTC on 1 December)
  for (const size_t piece : {size_t{1}, size_t{7}, size_t{4096}}) {
    const Read r = readText("njt", stop, body, piece, now);
    EXPECT_FALSE(r.error);
    ASSERT_EQ(r.here.count, 3);
    EXPECT_EQ(r.here.times[0], 1796091060);  // 9:11 PM ("All Aboard": the timetable's time)
    EXPECT_EQ(r.here.times[1], 1796094600);  // 10:10 PM
    EXPECT_EQ(r.here.times[2], 1796102400);  // 12:20 AM: after midnight, the next day
    EXPECT_STREQ(r.here.routes[0], "Coastline");
    ASSERT_EQ(r.other.count, 2);
    EXPECT_EQ(r.other.times[0], now + 7 * 60);  // "in 7 Min"
    EXPECT_EQ(r.other.times[1], 1796092140);    // 9:29 PM
    EXPECT_EQ(r.here.serverTime, now);
    EXPECT_EQ(r.tally.seen, 8);
    EXPECT_EQ(r.tally.kept, 3);
    EXPECT_EQ(r.tally.keptOther, 2);
    EXPECT_EQ(r.tally.otherLine, 1);      // the Valley Line
    EXPECT_EQ(r.tally.noTime, 1);         // cancelled
    EXPECT_EQ(r.tally.otherPlatform, 1);  // Millbrook: neither direction
  }
  // No direction words: every train of the line, soonest five.
  StopSpec any;
  any.id = "HB";
  any.line = "Coastline";
  Read r = readText("njt", any, body, 13, now);
  EXPECT_EQ(r.here.count, Arrivals::kMax);
  EXPECT_EQ(r.tally.kept, 6);
  // Without the device's clock the board's times cannot be dated: nothing is kept, nothing crashes.
  r = readText("njt", stop, body, 13);
  EXPECT_EQ(r.here.count, 0);
  EXPECT_EQ(r.here.serverTime, 0);
  EXPECT_EQ(r.tally.noTime, 6);
  // Summer time: 9:30 PM on 30 June is 01:30 UTC on 1 July; a 24-hour time reads the same.
  const std::string summer =
      R"({"data":{"getTrainDepartureScreens":{"items":[{"trainID":"1","destination":"Harbour Point","status":"",)"
      R"("track":"","line":"Coastline","departureDate":"9:30 PM"},{"trainID":"2","destination":"Harbour Point",)"
      R"("status":"","track":"","line":"Coastline","departureDate":"21:40"}]}}})";
  r = readText("njt", stop, summer, 5, 1782867600);  // 21:00 in New York on 30 June 2026
  ASSERT_EQ(r.here.count, 2);
  EXPECT_EQ(r.here.times[0], 1782869400);
  EXPECT_EQ(r.here.times[1], 1782869400 + 600);
}

// Broken answers (cut short, or not the format at all) end with no arrivals or an error, never with a crash:
// the suite runs under the address and undefined-behaviour sanitizers.
TEST(TransitReaders, BrokenAnswersDoNoHarm) {
  for (const Case& c : cases()) {
    const std::string body = slurp(std::string(COSMOS_TEST_DIR) + "/transit/fixtures/" + c.fixture);
    for (const size_t cut : {body.size() / 3, body.size() / 2, body.size() - 1}) {
      const Read r = readCase(c, body.substr(0, cut), 97);
      EXPECT_LE(r.here.count, Arrivals::kMax);
    }
    std::string junk = body;
    for (size_t i = 0; i < junk.size(); i += 7) junk[i] = static_cast<char>(junk[i] ^ 0x5A);
    const Read r = readCase(c, junk, 64);
    EXPECT_LE(r.here.count, Arrivals::kMax);
    EXPECT_LE(r.other.count, Arrivals::kMax);
  }
  // NJ Transit's (it has no case in cases.tsv: its answer gives no date of its own).
  {
    const std::string body = slurp(std::string(COSMOS_TEST_DIR) + "/transit/fixtures/njt.json");
    StopSpec stop;
    stop.id = "HB";
    stop.match = "Harbour Point";
    for (const size_t cut : {body.size() / 3, body.size() / 2, body.size() - 1}) {
      const Read r = readText("njt", stop, body.substr(0, cut), 97, 1796090700);
      EXPECT_LE(r.here.count, Arrivals::kMax);
    }
    std::string junk = body;
    for (size_t i = 0; i < junk.size(); i += 7) junk[i] = static_cast<char>(junk[i] ^ 0x5A);
    EXPECT_LE(readText("njt", stop, junk, 64, 1796090700).here.count, Arrivals::kMax);
  }
  // Each reader against another system's answer.
  const auto all = cases();
  for (size_t i = 0; i + 1 < all.size(); i += 3) {
    const std::string body = slurp(std::string(COSMOS_TEST_DIR) + "/transit/fixtures/" + all[all.size() - 1 - i].fixture);
    const Read r = readCase(all[i], body, 211);
    EXPECT_LE(r.here.count, Arrivals::kMax);
  }
}
