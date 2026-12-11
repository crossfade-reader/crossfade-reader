#include <gtest/gtest.h>

#include <cstring>
#include <string>
#include <vector>

#include "CosmosTransit.h"

using namespace cosmos::transit;

namespace {

// --- A tiny protobuf writer for GTFS-realtime fixtures ---
using Bytes = std::vector<uint8_t>;

void varint(Bytes& out, uint64_t value) {
  while (value >= 0x80) {
    out.push_back(static_cast<uint8_t>(value | 0x80));
    value >>= 7;
  }
  out.push_back(static_cast<uint8_t>(value));
}
void tag(Bytes& out, uint32_t field, uint8_t wire) { varint(out, (field << 3) | wire); }
void fieldVarint(Bytes& out, uint32_t field, uint64_t value) {
  tag(out, field, 0);
  varint(out, value);
}
void fieldBytes(Bytes& out, uint32_t field, const Bytes& body) {
  tag(out, field, 2);
  varint(out, body.size());
  out.insert(out.end(), body.begin(), body.end());
}
void fieldString(Bytes& out, uint32_t field, const std::string& text) {
  fieldBytes(out, field, Bytes(text.begin(), text.end()));
}

Bytes stopTimeUpdate(const std::string& stopId, int64_t arrival, int64_t departure = 0) {
  Bytes stu;
  fieldVarint(stu, 1, 7);  // stop_sequence
  if (arrival) {
    Bytes event;
    fieldVarint(event, 1, 0);  // delay
    fieldVarint(event, 2, static_cast<uint64_t>(arrival));
    fieldBytes(stu, 2, event);
  }
  if (departure) {
    Bytes event;
    fieldVarint(event, 2, static_cast<uint64_t>(departure));
    fieldBytes(stu, 3, event);
  }
  fieldString(stu, 4, stopId);
  // An NYCT extension (field 1001) the parser must skip.
  Bytes extension;
  fieldString(extension, 1, "A2");
  fieldBytes(stu, 1001, extension);
  return stu;
}

Bytes tripEntity(const std::string& id, const std::string& route, const std::vector<Bytes>& updates) {
  Bytes trip;
  fieldString(trip, 1, "075350_F..N");
  fieldString(trip, 3, "20261106");
  fieldString(trip, 5, route);
  Bytes tripUpdate;
  fieldBytes(tripUpdate, 1, trip);
  for (const auto& u : updates) fieldBytes(tripUpdate, 2, u);
  Bytes entity;
  fieldString(entity, 1, id);
  fieldBytes(entity, 3, tripUpdate);
  return entity;
}

Bytes vehicleEntity() {
  Bytes position;
  tag(position, 1, 5);  // latitude, fixed32
  position.insert(position.end(), {0, 0, 0x20, 0x42});
  Bytes vehicle;
  fieldBytes(vehicle, 2, position);
  Bytes entity;
  fieldString(entity, 1, "v1");
  fieldBytes(entity, 4, vehicle);
  return entity;
}

constexpr int64_t kNow = 1793968920;  // 2026-11-06 12:42 UTC

Bytes feedHeader() {
  Bytes header;
  fieldString(header, 1, "1.0");
  fieldVarint(header, 2, 0);
  fieldVarint(header, 3, kNow);
  return header;
}

Bytes subwayFeed() {
  Bytes feed;
  fieldBytes(feed, 1, feedHeader());
  fieldBytes(feed, 2,
             tripEntity("1", "7",
                        {stopTimeUpdate("726N", kNow + 60), stopTimeUpdate("725N", kNow + 720),
                         stopTimeUpdate("724N", kNow + 900)}));
  fieldBytes(feed, 2, vehicleEntity());
  // Each train goes on past the stop: one that ends there is not counted (GtfsRealtimeLeavesOutTrainsEndingHere).
  fieldBytes(feed, 2, tripEntity("2", "7", {stopTimeUpdate("725N", kNow + 240), stopTimeUpdate("724N", kNow + 400)}));
  fieldBytes(feed, 2, tripEntity("3", "N", {stopTimeUpdate("725N", kNow + 120), stopTimeUpdate("724N", kNow + 300)}));
  fieldBytes(feed, 2,
             tripEntity("4", "7X", {stopTimeUpdate("725N", 0, kNow + 1500), stopTimeUpdate("724N", kNow + 1700)}));
  fieldBytes(feed, 2, tripEntity("5", "7", {stopTimeUpdate("725S", kNow + 30), stopTimeUpdate("726S", kNow + 200)}));
  fieldBytes(feed, 2,
             tripEntity("6", "7", {stopTimeUpdate("725N", kNow - 600), stopTimeUpdate("724N", kNow - 400)}));  // gone
  return feed;
}

template <typename Parser>
void feedText(Parser& parser, const char* text, size_t piece) {
  const size_t length = std::strlen(text);
  for (size_t at = 0; at < length; at += piece) parser.feed(text + at, std::min(piece, length - at));
}

}  // namespace

TEST(CosmosTransit, ParsesIsoTimes) {
  int64_t t = 0;
  ASSERT_TRUE(parseIsoTime("2026-11-06T12:42:00Z", 20, t));
  EXPECT_EQ(t, kNow);
  ASSERT_TRUE(parseIsoTime("2026-11-06T07:42:00.123-05:00", 29, t));
  EXPECT_EQ(t, kNow);
  ASSERT_TRUE(parseIsoTime("2026-11-06T12:42", 16, t));
  EXPECT_EQ(t, kNow);
  EXPECT_FALSE(parseIsoTime("not a time", 10, t));
}

TEST(CosmosTransit, ArrivalsKeepTheSoonest) {
  Arrivals a;
  a.add(500, "7");
  a.add(100, "N");
  a.add(300);
  a.add(200);
  a.add(0);
  a.add(400, "C");
  a.add(600, "E");
  a.add(50, "B");
  ASSERT_EQ(a.count, Arrivals::kMax);
  EXPECT_EQ(a.times[0], 50);
  EXPECT_EQ(a.times[1], 100);
  EXPECT_EQ(a.times[2], 200);
  EXPECT_EQ(a.times[3], 300);
  EXPECT_EQ(a.times[4], 400);  // 500 and 600 fell off the end.
  EXPECT_STREQ(a.routes[0], "B");
  EXPECT_STREQ(a.routes[1], "N");
  EXPECT_STREQ(a.routes[2], "");
  EXPECT_STREQ(a.routes[4], "C");
}

TEST(CosmosTransit, GtfsRealtimeKeepsOnePlatform) {
  const Bytes feed = subwayFeed();
  for (size_t piece : {size_t{1}, size_t{3}, size_t{64}, feed.size()}) {
    GtfsRtParser parser("725N", "7");
    for (size_t at = 0; at < feed.size(); at += piece) {
      parser.feed(feed.data() + at, std::min(piece, feed.size() - at));
    }
    ASSERT_FALSE(parser.hasError());
    const Arrivals& a = parser.result();
    EXPECT_EQ(a.serverTime, kNow);
    ASSERT_EQ(a.count, 3);
    EXPECT_EQ(a.times[0], kNow + 240);
    EXPECT_EQ(a.times[1], kNow + 720);
    EXPECT_EQ(a.times[2], kNow + 1500);  // 7X counts as 7; departure-only stop.
    EXPECT_STREQ(a.routes[0], "7");
    EXPECT_STREQ(a.routes[2], "7X");
    EXPECT_EQ(parser.other().count, 0);  // No second platform asked for.
  }
}

TEST(CosmosTransit, GtfsRealtimeKeepsBothDirections) {
  const Bytes feed = subwayFeed();
  for (size_t piece : {size_t{1}, size_t{7}, feed.size()}) {
    GtfsRtParser parser("725N", "7", "725S");
    for (size_t at = 0; at < feed.size(); at += piece) {
      parser.feed(feed.data() + at, std::min(piece, feed.size() - at));
    }
    ASSERT_FALSE(parser.hasError());
    EXPECT_EQ(parser.result().count, 3);
    const Arrivals& south = parser.other();
    ASSERT_EQ(south.count, 1);
    EXPECT_EQ(south.times[0], kNow + 30);
    EXPECT_STREQ(south.routes[0], "7");
    EXPECT_EQ(south.serverTime, kNow);
  }
}

TEST(CosmosTransit, GtfsRealtimeAnyRoute) {
  const Bytes feed = subwayFeed();
  GtfsRtParser parser("725N", "");
  parser.feed(feed.data(), feed.size());
  ASSERT_EQ(parser.result().count, 4);  // N, 7, 7 (726N is another stop), 7X.
  EXPECT_EQ(parser.result().times[0], kNow + 120);
  EXPECT_STREQ(parser.result().routes[0], "N");
}

TEST(CosmosTransit, GtfsRealtimeLeavesOutTrainsEndingHere) {
  Bytes feed;
  fieldBytes(feed, 1, feedHeader());
  fieldBytes(feed, 2, tripEntity("1", "7", {stopTimeUpdate("726N", kNow + 60), stopTimeUpdate("725N", kNow + 300)}));
  fieldBytes(feed, 2, tripEntity("2", "7", {stopTimeUpdate("725N", kNow + 500), stopTimeUpdate("724N", kNow + 700)}));
  GtfsRtParser parser("725N", "7");
  parser.feed(feed.data(), feed.size());
  ASSERT_EQ(parser.result().count, 1);  // nobody boards the train that ends at the stop
  EXPECT_EQ(parser.result().times[0], kNow + 500);
  EXPECT_EQ(parser.tally().ending, 1);
}

// A railroad's station has one stop_id for both ways: where a train ends tells its direction. A feed without
// route_ids (BART) tells lines apart the same way.
TEST(CosmosTransit, GtfsRealtimeTellsDirectionsByWhereTrainsEnd) {
  Bytes feed;
  fieldBytes(feed, 1, feedHeader());
  // Station 20 on a line from 1 (the city) to 40 and, on a branch, 50.
  fieldBytes(feed, 2, tripEntity("in", "", {stopTimeUpdate("20", kNow + 300), stopTimeUpdate("1", kNow + 900)}));
  fieldBytes(feed, 2, tripEntity("out", "", {stopTimeUpdate("20", kNow + 420), stopTimeUpdate("40", kNow + 800)}));
  fieldBytes(feed, 2, tripEntity("branch", "", {stopTimeUpdate("20", kNow + 480), stopTimeUpdate("50", kNow + 800)}));
  fieldBytes(feed, 2, tripEntity("short", "", {stopTimeUpdate("10", kNow + 100), stopTimeUpdate("20", kNow + 240)}));
  fieldBytes(feed, 2, tripEntity("far", "", {stopTimeUpdate("20", kNow + 600), stopTimeUpdate("77", kNow + 990)}));
  GtfsRtParser parser("20", "5,6", "20", "1", "40,50");
  for (size_t at = 0; at < feed.size(); at += 5) parser.feed(feed.data() + at, std::min<size_t>(5, feed.size() - at));
  ASSERT_FALSE(parser.hasError());
  ASSERT_EQ(parser.result().count, 1);  // a trip with no route_id passes the route filter
  EXPECT_EQ(parser.result().times[0], kNow + 300);
  ASSERT_EQ(parser.other().count, 2);
  EXPECT_EQ(parser.other().times[0], kNow + 420);
  EXPECT_EQ(parser.other().times[1], kNow + 480);
  EXPECT_EQ(parser.tally().ending, 1);    // "short" ends at the station
  EXPECT_EQ(parser.tally().otherEnd, 1);  // "far" ends where neither direction leads
  char why[160];
  describe(parser.tally(), why, sizeof(why));
  EXPECT_STREQ(why, "5 read: 1 kept, 2 the other way, 1 ending here, 1 bound elsewhere");
}

TEST(CosmosTransit, GtfsRealtimeTakesListsOfStopsAndRoutes) {
  Bytes feed;
  fieldBytes(feed, 1, feedHeader());
  fieldBytes(feed, 2, tripEntity("1", "BAB", {stopTimeUpdate("P2", kNow + 300), stopTimeUpdate("X", kNow + 900)}));
  fieldBytes(feed, 2, tripEntity("2", "MON", {stopTimeUpdate("P1", kNow + 200), stopTimeUpdate("X", kNow + 900)}));
  fieldBytes(feed, 2, tripEntity("3", "PW", {stopTimeUpdate("P1", kNow + 100), stopTimeUpdate("X", kNow + 900)}));
  fieldBytes(feed, 2, tripEntity("4", "BA", {stopTimeUpdate("P11", kNow + 50), stopTimeUpdate("X", kNow + 900)}));
  GtfsRtParser parser("P1,P2", "BAB,MON");
  parser.feed(feed.data(), feed.size());
  ASSERT_EQ(parser.result().count, 2);  // "P11" is not "P1", "BA" is not "BAB", "PW" is another line
  EXPECT_EQ(parser.result().times[0], kNow + 200);
  EXPECT_STREQ(parser.result().routes[0], "MON");
  EXPECT_EQ(parser.result().times[1], kNow + 300);
  EXPECT_EQ(parser.tally().otherLine, 1);
}

TEST(CosmosTransit, GtfsRealtimeRejectsGarbage) {
  const uint8_t junk[] = {0x0B, 0x01, 0x02};  // wire type 3 (group)
  GtfsRtParser parser("725N", "7");
  parser.feed(junk, sizeof(junk));
  EXPECT_TRUE(parser.hasError());

  const uint8_t overrun[] = {0x12, 0x05, 0x1A, 0x10, 0x00};  // child longer than parent
  GtfsRtParser second("725N", "7");
  second.feed(overrun, sizeof(overrun));
  EXPECT_TRUE(second.hasError());
}

TEST(CosmosTransit, SubwayFeedUrls) {
  char url[128];
  ASSERT_TRUE(subwayFeedUrl("F", url, sizeof(url)));
  EXPECT_STREQ(url, "https://api-endpoint.mta.info/Dataservice/mtagtfsfeeds/nyct%2Fgtfs-bdfm");
  ASSERT_TRUE(subwayFeedUrl("6", url, sizeof(url)));
  EXPECT_STREQ(url, "https://api-endpoint.mta.info/Dataservice/mtagtfsfeeds/nyct%2Fgtfs");
  ASSERT_TRUE(subwayFeedUrl("L", url, sizeof(url)));
  EXPECT_STREQ(url, "https://api-endpoint.mta.info/Dataservice/mtagtfsfeeds/nyct%2Fgtfs-l");
  EXPECT_FALSE(subwayFeedUrl("Q9", url, sizeof(url)));
  EXPECT_FALSE(subwayFeedUrl("", url, sizeof(url)));
}

TEST(CosmosTransit, ParsesTflArrivals) {
  const char* body =
      R"([{"$type":"Tfl.Api.Presentation.Entities.Prediction, Tfl.Api.Presentation.Entities","id":"-1","naptanId":)"
      R"("940GZZLUOXC","stationName":"Oxford Circus Underground Station","lineId":"victoria","lineName":"Victoria",)"
      R"("platformName":"Northbound - Platform 5","direction":"inbound","timestamp":"2026-11-06T12:42:00Z",)"
      R"("timeToStation":300,"expectedArrival":"2026-11-06T12:47:00Z","timing":{"countdownServerAdjustment":)"
      R"("00:00:00","source":"0001-01-01T00:00:00","platformName":"ignored"}},)"
      R"({"lineId":"victoria","lineName":"Victoria","platformName":"Southbound - Platform 6",)"
      R"("expectedArrival":"2026-11-06T12:43:00Z"},)"
      R"({"lineId":"central","lineName":"Central","platformName":"Eastbound - Platform 1",)"
      R"("expectedArrival":"2026-11-06T12:44:00Z"},)"
      R"({"lineId":"victoria","lineName":"Victoria","platformName":"Northbound - Platform 5",)"
      R"("expectedArrival":"2026-11-06T12:45:00Z"}])";
  TflParser parser("victoria", "northbound");
  feedText(parser, body, 13);
  ASSERT_FALSE(parser.hasError());
  const Arrivals& a = parser.result();
  ASSERT_EQ(a.count, 2);
  EXPECT_EQ(a.times[0], kNow + 180);
  EXPECT_EQ(a.times[1], kNow + 300);
  EXPECT_EQ(a.serverTime, kNow);
  EXPECT_STREQ(a.routes[0], "Victoria");

  TflParser any("", "");
  feedText(any, body, 4096);
  EXPECT_EQ(any.result().count, 4);
  EXPECT_EQ(any.result().times[0], kNow + 60);
}

TEST(CosmosTransit, Urls) {
  char url[256];
  ASSERT_TRUE(tflUrl("940GZZLUOXC", url, sizeof(url)));
  EXPECT_STREQ(url, "https://api.tfl.gov.uk/StopPoint/940GZZLUOXC/Arrivals");
  EXPECT_TRUE(containsNoCase("Northbound - Platform 5", "NORTH"));
  EXPECT_FALSE(containsNoCase("Southbound", "north"));
}
