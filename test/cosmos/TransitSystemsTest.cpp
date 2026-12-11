// The table of transit systems (lib/Cosmos/TransitSystems.h), the addresses built from it, the zone rules, the
// station lists' search (TransitStations.h, on real lists from scripts/transit/build_stations.py) and the pure
// parts of the set-up screens (src/crossfade/cosmos/TransitSetupPlan.h).

#include <gtest/gtest.h>

#include <TransitReaders.h>
#include <TransitStations.h>
#include <TransitSystems.h>

#include <cstring>
#include <fstream>
#include <set>
#include <sstream>
#include <string>

#include "crossfade/cosmos/CosmosStations.h"
#include "crossfade/cosmos/CosmosText.h"
#include "crossfade/cosmos/TransitSetupPlan.h"

using namespace cosmos::transit;
namespace cfc = cf::cosmos;

namespace {

std::string slurp(const std::string& path) {
  std::ifstream in(path, std::ios::binary);
  std::stringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

// A station list in memory, read as the device reads the card: in pieces, by offset. Counts what it is asked for.
struct Memory {
  std::string bytes;
  int reads = 0;
  int largest = 0;
  ByteSource source() {
    ByteSource s;
    s.context = this;
    s.read = [](void* context, const uint32_t offset, char* out, const int cap) {
      auto* self = static_cast<Memory*>(context);
      ++self->reads;
      if (cap > self->largest) self->largest = cap;
      if (offset >= self->bytes.size()) return 0;
      const size_t n = std::min<size_t>(static_cast<size_t>(cap), self->bytes.size() - offset);
      memcpy(out, self->bytes.data() + offset, n);
      return static_cast<int>(n);
    };
    return s;
  }
};

Memory listFile(const char* name) {
  Memory m;
  m.bytes = slurp(std::string(COSMOS_TEST_DIR) + "/transit/stations/" + name);
  return m;
}

int countOf(const Family family) {
  int n = 0;
  for (int i = 0; i < systemCount(); ++i) n += systemAt(i).family == family ? 1 : 0;
  return n;
}

}  // namespace

TEST(TransitSystems, TheTableHasThe41Systems) {
  ASSERT_EQ(systemCount(), 41);
  // KEYLESS.md (g): 18 GTFS-realtime systems, 17 answered per stop; 6c added six whole-network GTFS-realtime feeds
  // and dropped VR (per stop); 6l added NJ Transit (per stop, unofficial).
  EXPECT_EQ(countOf(Family::GtfsRt), 24);
  EXPECT_EQ(countOf(Family::PerStop), 17);
  int perRegion[static_cast<int>(Region::Count)] = {};
  std::set<std::string> keys;
  std::set<int> numbers;
  for (int i = 0; i < systemCount(); ++i) {
    const SystemInfo& s = systemAt(i);
    ++perRegion[static_cast<int>(s.region)];
    EXPECT_TRUE(keys.insert(s.key).second) << s.key;
    EXPECT_TRUE(numbers.insert(static_cast<int>(s.system)).second) << s.key;
    EXPECT_EQ(findSystem(s.key), &s);
    EXPECT_EQ(findSystem(s.system), &s);
    EXPECT_TRUE(s.name[0] && s.credit[0]) << s.key;
    EXPECT_EQ(strncmp(s.endpoint, "https://", 8), 0) << s.key;
    EXPECT_EQ(s.family == Family::GtfsRt, s.reader == Reader::GtfsRt) << s.key;
    EXPECT_NE(s.mark, MarkStyle::None) << s.key;  // every system's tile has a mark
    char path[64];
    ASSERT_TRUE(stationListPath(s, path, sizeof(path)));
    EXPECT_EQ(std::string(path), std::string("/transit/") + s.key + ".stn");
    // Every system listed can be set up (none shows as not supported), and stays under the device's limit at its
    // largest measured answer, with room to grow.
    EXPECT_EQ(s.support, Support::Ready) << s.key;
    EXPECT_LE(s.measuredBytes, answerLimit(s)) << s.key;
    if (s.family == Family::GtfsRt) EXPECT_LE(s.measuredBytes * 3 / 2, kFeedLimitBytes) << s.key;
    // In the table's order: by region, then by name.
    if (i > 0 && systemAt(i - 1).region == s.region) EXPECT_LT(strcasecmp(systemAt(i - 1).name, s.name), 0) << s.key;
    if (i > 0) EXPECT_LE(static_cast<int>(systemAt(i - 1).region), static_cast<int>(s.region));
  }
  EXPECT_EQ(perRegion[static_cast<int>(Region::NorthAmerica)], 22);
  EXPECT_EQ(perRegion[static_cast<int>(Region::UkIreland)], 7);
  EXPECT_EQ(perRegion[static_cast<int>(Region::Europe)], 8);
  EXPECT_EQ(perRegion[static_cast<int>(Region::AsiaPacific)], 4);
  // The numbers WriteInk and the builds before 5m saved.
  EXPECT_EQ(static_cast<int>(findSystem("nyc-subway")->system), 1);
  EXPECT_EQ(static_cast<int>(findSystem("tube")->system), 3);
  EXPECT_EQ(findSystem(System::None), nullptr);
  EXPECT_EQ(findSystem("nowhere"), nullptr);
  EXPECT_EQ(findSystem(static_cast<System>(2)), nullptr);  // WriteInk's NYC bus
  // The numbers the arrivals cache keeps a stop by stay as 5m gave them: the systems before 6c kept theirs, VR's
  // (30) is given to no other, and the six 6c added come after the last (36).
  EXPECT_EQ(static_cast<int>(findSystem("hsl")->system), 29);
  EXPECT_EQ(static_cast<int>(findSystem("sl")->system), 31);
  EXPECT_EQ(static_cast<int>(findSystem("adelaide")->system), 36);
  EXPECT_EQ(findSystem(static_cast<System>(30)), nullptr);
  EXPECT_EQ(findSystem("vr"), nullptr);
  for (const char* key : {"rtd", "septa-metro", "gcrta", "capmetro", "ttc", "ctrain"}) {
    ASSERT_NE(findSystem(key), nullptr) << key;
    EXPECT_GT(static_cast<int>(findSystem(key)->system), 36) << key;
  }
  // Read whole since 6c: the two the survey had left out for size.
  EXPECT_EQ(findSystem("hsl")->support, Support::Ready);
  EXPECT_EQ(findSystem("sncf")->support, Support::Ready);
}

TEST(TransitSystems, AddressesComeFromTheStop) {
  char url[400];
  StopSpec stop;
  stop.id = "127";
  stop.line = "N";
  stop.feed = "-nqrw";
  stop.match = "R16N";
  ASSERT_TRUE(arrivalsUrl(*findSystem("nyc-subway"), stop, url, sizeof(url)));
  EXPECT_STREQ(url, "https://api-endpoint.mta.info/Dataservice/mtagtfsfeeds/nyct%2Fgtfs-nqrw");
  stop.feed = "";
  stop.line = "6";
  ASSERT_TRUE(arrivalsUrl(*findSystem("nyc-subway"), stop, url, sizeof(url)));
  EXPECT_STREQ(url, "https://api-endpoint.mta.info/Dataservice/mtagtfsfeeds/nyct%2Fgtfs");
  ASSERT_TRUE(arrivalsUrl(*findSystem("lirr"), stop, url, sizeof(url)));
  EXPECT_STREQ(url, "https://api-endpoint.mta.info/Dataservice/mtagtfsfeeds/lirr%2Fgtfs-lirr");

  StopSpec tube;
  tube.id = "940GZZLUOXC";
  ASSERT_TRUE(arrivalsUrl(*findSystem("tube"), tube, url, sizeof(url)));
  EXPECT_STREQ(url, "https://api.tfl.gov.uk/StopPoint/940GZZLUOXC/Arrivals");
  EXPECT_FALSE(arrivalsUrl(*findSystem("tube"), StopSpec{}, url, sizeof(url)));  // no station: no address
  EXPECT_FALSE(arrivalsUrl(*findSystem("tube"), tube, url, 20));                  // does not fit

  StopSpec septa;
  septa.id = "Suburban Station";
  ASSERT_TRUE(arrivalsUrl(*findSystem("septa"), septa, url, sizeof(url)));
  EXPECT_STREQ(url, "https://www3.septa.org/api/Arrivals/index.php?station=Suburban%20Station&results=10");

  StopSpec nextrip;
  nextrip.id = "38HI";
  nextrip.line = "901";
  nextrip.direction = "0";
  ASSERT_TRUE(arrivalsUrl(*findSystem("metro-transit"), nextrip, url, sizeof(url)));
  EXPECT_STREQ(url, "https://svc.metrotransit.org/nextrip/901/0/38HI");

  StopSpec vienna;
  vienna.match = "4116";
  vienna.otherMatch = "4117,4118";
  ASSERT_TRUE(arrivalsUrl(*findSystem("wiener-linien"), vienna, url, sizeof(url)));
  EXPECT_STREQ(url, "https://www.wienerlinien.at/ogd_realtime/monitor?stopId=4116&stopId=4117&stopId=4118");

  StopSpec mtr;
  mtr.id = "CEN";
  mtr.line = "TWL";
  ASSERT_TRUE(arrivalsUrl(*findSystem("mtr"), mtr, url, sizeof(url)));
  EXPECT_STREQ(url, "https://rt.data.gov.hk/v1/transport/mtr/getSchedule.php?line=TWL&sta=CEN");

  // Only Entur is asked with a body: a GraphQL query for the stop place.
  char body[420];
  ASSERT_TRUE(arrivalsBody(*findSystem("mtr"), mtr, body, sizeof(body)));
  EXPECT_STREQ(body, "");
  StopSpec oslo;
  oslo.id = "NSR:StopPlace:337";
  ASSERT_TRUE(arrivalsBody(*findSystem("entur"), oslo, body, sizeof(body)));
  EXPECT_NE(strstr(body, "stopPlace(id:\\\"NSR:StopPlace:337\\\")"), nullptr);
  EXPECT_NE(strstr(body, "expectedDepartureTime"), nullptr);
  oslo.id = "x\"){evil}";
  EXPECT_FALSE(arrivalsBody(*findSystem("entur"), oslo, body, sizeof(body)));  // not an id: not put in a query
  // NJ Transit: its website's departure board query for the station's code; nothing else goes in it.
  const SystemInfo* njt = findSystem("njt");
  ASSERT_NE(njt, nullptr);
  EXPECT_TRUE(njt->unofficial);
  EXPECT_NE(strstr(njt->credit, "unofficial"), nullptr);
  EXPECT_EQ(njt->system, System::NjTransit);
  StopSpec station;
  station.id = "HB";
  ASSERT_TRUE(arrivalsUrl(*njt, station, url, sizeof(url)));
  EXPECT_STREQ(url, "https://www.njtransit.com/api/graphql/graphql");
  ASSERT_TRUE(arrivalsBody(*njt, station, body, sizeof(body)));
  EXPECT_STREQ(body,
               "{\"query\":\"{getTrainDepartureScreens(station:\\\"HB\\\"){items{trainID destination status track "
               "line departureDate}}}\"}");
  station.id = "H\"B";
  EXPECT_FALSE(arrivalsBody(*njt, station, body, sizeof(body)));
  station.id = "";
  EXPECT_FALSE(arrivalsBody(*njt, station, body, sizeof(body)));
  station.id = "TOOLONGCODE";
  EXPECT_FALSE(arrivalsBody(*njt, station, body, sizeof(body)));
  EXPECT_EQ(answerLimit(*njt), kStopAnswerLimitBytes);
  for (int i = 0; i < systemCount(); ++i) EXPECT_EQ(systemAt(i).unofficial, &systemAt(i) == njt) << systemAt(i).key;
  EXPECT_EQ(answerLimit(*findSystem("lirr")), kFeedLimitBytes);
  EXPECT_EQ(answerLimit(*findSystem("mbta")), kStopAnswerLimitBytes);
}

TEST(TransitSystems, LocalTimesBecomeUtc) {
  int64_t t = 0;
  // Hong Kong has no daylight time.
  ASSERT_TRUE(parseLocalTime(Zone::HongKong, "2026-12-04 12:27:10", 19, t));
  EXPECT_EQ(t, 1796358430);
  // Philadelphia: winter is UTC-5, summer UTC-4; the change is at 2:00 on March's second Sunday (8 Mar 2026) and
  // November's first (1 Nov 2026).
  ASSERT_TRUE(parseLocalTime(Zone::UsEastern, "2026-12-03 23:35:00.000", 23, t));
  EXPECT_EQ(t, 1796358900);  // 04:35 UTC on the 4th
  EXPECT_EQ(localToUtc(Zone::UsEastern, 2026, 7, 1, 12, 0, 0), 1782921600);    // 16:00 UTC
  EXPECT_EQ(localToUtc(Zone::UsEastern, 2026, 3, 8, 1, 59, 0), 1772953140);    // still winter: 06:59 UTC
  EXPECT_EQ(localToUtc(Zone::UsEastern, 2026, 3, 8, 3, 0, 0), 1772953200);     // summer: 07:00 UTC
  EXPECT_EQ(localToUtc(Zone::UsEastern, 2026, 11, 1, 3, 0, 0), 1793520000);    // winter again: 08:00 UTC
  // Stockholm: UTC+1, UTC+2 from 01:00 UTC on March's last Sunday (29 Mar 2026) to October's last (25 Oct 2026).
  ASSERT_TRUE(parseLocalTime(Zone::CentralEurope, "2026-12-04T05:26:10", 19, t));
  EXPECT_EQ(t, 1796358370);
  EXPECT_EQ(localToUtc(Zone::CentralEurope, 2026, 7, 1, 12, 0, 0), 1782900000);  // 10:00 UTC
  EXPECT_EQ(localToUtc(Zone::CentralEurope, 2026, 3, 29, 1, 30, 0), 1774744200);  // 00:30 UTC, winter
  EXPECT_EQ(localToUtc(Zone::CentralEurope, 2026, 3, 29, 3, 30, 0), 1774747800);  // 01:30 UTC, summer
  EXPECT_EQ(localToUtc(Zone::CentralEurope, 2026, 10, 25, 3, 30, 0), 1792895400);  // 02:30 UTC, winter
  // Dublin: UTC, UTC+1 in summer.
  EXPECT_EQ(localToUtc(Zone::Dublin, 2026, 12, 4, 4, 26, 15), 1796358375);
  EXPECT_EQ(localToUtc(Zone::Dublin, 2026, 7, 1, 12, 0, 0), 1782903600);  // 11:00 UTC
  EXPECT_FALSE(parseLocalTime(Zone::Dublin, "soon", 4, t));
}

TEST(TransitSystems, NearSystemsComeFirst) {
  const SystemInfo* near[6];
  // Times Square: the subway it is inside of, then the railroads that reach it (NJ Transit's reaches furthest),
  // then Staten Island's.
  int n = nearSystems(40.7580f, -73.9855f, near, 6);
  ASSERT_EQ(n, 5);
  EXPECT_STREQ(near[0]->key, "nyc-subway");
  EXPECT_STREQ(near[1]->key, "lirr");
  EXPECT_STREQ(near[2]->key, "mnr");
  EXPECT_STREQ(near[3]->key, "njt");
  EXPECT_STREQ(near[4]->key, "sir");
  // London: its five TfL systems.
  n = nearSystems(51.515f, -0.142f, near, 6);
  ASSERT_EQ(n, 5);
  std::set<std::string> keys;
  for (int i = 0; i < n; ++i) keys.insert(near[i]->key);
  EXPECT_EQ(keys, (std::set<std::string>{"tube", "dlr", "overground", "elizabeth", "london-trams"}));
  // The middle of the Atlantic: none.
  EXPECT_EQ(nearSystems(40.0f, -40.0f, near, 6), 0);
  EXPECT_NEAR(distanceKm(40.7128f, -74.0060f, 51.5074f, -0.1278f), 5570, 30);  // New York to London
}

TEST(TransitSetup, SystemsAreLaidOutOnPages) {
  cfc::setup::SystemItem items[cfc::setup::kMaxSystemItems];
  int pages = 0;
  // As on the Picco: 625 px under the title, rows of 52 px, labels of 38 px. Near Times Square.
  int n = cfc::setup::planSystems(true, 40.7580f, -73.9855f, 625, 52, 38, items, cfc::setup::kMaxSystemItems, pages);
  int systems = 0;
  std::set<const SystemInfo*> seen;
  for (int i = 0; i < n; ++i) {
    if (!items[i].info) continue;
    ++systems;
    EXPECT_TRUE(seen.insert(items[i].info).second) << items[i].info->key;  // each system once
  }
  EXPECT_EQ(systems, 41);
  EXPECT_EQ(pages, 5);  // 6p: the regions follow on (6 while each region opened a page of its own)
  // Page 1: the near label, the five systems around New York, then the United States & Canada under them.
  EXPECT_TRUE(items[0].info == nullptr && items[0].near);
  EXPECT_STREQ(items[1].info->key, "nyc-subway");
  EXPECT_STREQ(items[4].info->key, "njt");
  EXPECT_STREQ(items[5].info->key, "sir");
  ASSERT_TRUE(items[6].info == nullptr && !items[6].near && items[6].region == Region::NorthAmerica);
  EXPECT_EQ(items[6].page, 0);
  EXPECT_STREQ(items[7].info->key, "bart");
  // Every page's used height fits, starts with a label, and no page ends with one.
  for (int p = 0; p < pages; ++p) {
    int used = 0;
    int first = -1;
    int last = -1;
    for (int i = 0; i < n; ++i) {
      if (items[i].page != p) continue;
      if (first < 0) first = i;
      last = i;
      used += items[i].info ? 52 : 38;
    }
    ASSERT_GE(first, 0);
    EXPECT_EQ(items[first].info, nullptr) << "page " << p;
    EXPECT_NE(items[last].info, nullptr) << "page " << p;
    EXPECT_LE(used, 625) << "page " << p;
  }
  // 6p: a region follows the one before it on the same page: the UK & Ireland under the last North American
  // system, Asia-Pacific under Europe.
  for (const Region region : {Region::UkIreland, Region::AsiaPacific}) {
    int label = 0;
    while (label < n && (items[label].info || items[label].near || items[label].region != region)) ++label;
    ASSERT_LT(label, n);
    ASSERT_GE(label, 1);
    EXPECT_NE(items[label - 1].info, nullptr);  // the region before it ends just above its label
    EXPECT_EQ(items[label].page, items[label - 1].page) << static_cast<int>(region);
  }
  // A label has two of its rows under it on its page (all of them when it has fewer), and a group that runs on to
  // the next page has its label again at that page's top.
  const auto sameGroup = [](const cfc::setup::SystemItem& a, const cfc::setup::SystemItem& b) {
    return a.near == b.near && (a.near || a.region == b.region);
  };
  for (int i = 0; i < n; ++i) {
    if (items[i].info) continue;
    int under = 0;
    int left = 0;
    for (int k = i + 1; k < n && items[k].info && sameGroup(items[k], items[i]); ++k) {
      ++left;
      if (items[k].page == items[i].page) ++under;
    }
    EXPECT_GE(under, std::min(2, left)) << "label at " << i;
    if (i > 0 && items[i].page != items[i - 1].page && items[i - 1].info && sameGroup(items[i - 1], items[i])) {
      EXPECT_EQ(items[i + 1].page, items[i].page);  // the repeated label leads its rows
    }
  }
  // No place: no near group, every system still there once.
  n = cfc::setup::planSystems(false, 0, 0, 625, 52, 38, items, cfc::setup::kMaxSystemItems, pages);
  systems = 0;
  for (int i = 0; i < n; ++i) systems += items[i].info ? 1 : 0;
  EXPECT_EQ(systems, 41);
  EXPECT_FALSE(items[0].near);
  EXPECT_STREQ(items[1].info->key, "bart");
  // A short screen: more pages, nothing lost.
  n = cfc::setup::planSystems(true, 51.5f, -0.1f, 300, 52, 38, items, cfc::setup::kMaxSystemItems, pages);
  systems = 0;
  for (int i = 0; i < n; ++i) systems += items[i].info ? 1 : 0;
  EXPECT_EQ(systems, 41);
  EXPECT_GT(pages, 5);
}

TEST(TransitStations, ReadsARealListLineByLine) {
  Memory sir = listFile("sir.stn");
  ASSERT_FALSE(sir.bytes.empty());
  ListHeader header;
  ASSERT_TRUE(readListHeader(sir.source(), header));
  EXPECT_STREQ(header.key, "sir");
  EXPECT_EQ(header.stations, 21u);
  StationRow rows[30];
  int total = 0;
  // Nothing typed: every station, in the file's order.
  ASSERT_EQ(searchStations(sir.source(), "", 0, rows, 30, &total), 21);
  EXPECT_EQ(total, 21);
  EXPECT_STREQ(rows[0].name, "Annadale");
  EXPECT_STREQ(rows[0].marks, "SI");
  EXPECT_STREQ(rows[20].name, "Tottenville");
  // A page of it.
  ASSERT_EQ(searchStations(sir.source(), "", 18, rows, 5, &total), 3);
  EXPECT_STREQ(rows[2].name, "Tottenville");
  // The station, its line and its directions, from where the row says it is.
  ASSERT_EQ(searchStations(sir.source(), "st george", 0, rows, 5, &total), 1);
  StationInfo station;
  ASSERT_TRUE(readStation(sir.source(), rows[0].offset, station));
  EXPECT_STREQ(station.name, "St George");
  EXPECT_STREQ(station.id, "S31");
  ASSERT_EQ(station.lines, 1);
  LineInfo line;
  ASSERT_TRUE(readLine(sir.source(), rows[0].offset, 0, line));
  EXPECT_STREQ(line.id, "SI");
  EXPECT_STREQ(line.mark, "SI");
  EXPECT_STREQ(line.feed, "-si");
  EXPECT_FALSE(readLine(sir.source(), rows[0].offset, 1, line));
  ASSERT_EQ(searchStations(sir.source(), "great", 0, rows, 5, &total), 1);  // Great Kills: both ways
  ASSERT_TRUE(readLine(sir.source(), rows[0].offset, 0, line));
  ASSERT_EQ(line.directions, 2);
  DirectionInfo north, south;
  ASSERT_TRUE(readDirection(sir.source(), rows[0].offset, 0, 0, north));
  ASSERT_TRUE(readDirection(sir.source(), rows[0].offset, 0, 1, south));
  EXPECT_STREQ(north.code, "N");
  EXPECT_STREQ(north.label, "St George");
  EXPECT_STREQ(north.match, "S19N");
  EXPECT_STREQ(south.match, "S19S");
  EXPECT_STREQ(south.label, "Tottenville");
  EXPECT_FALSE(readDirection(sir.source(), rows[0].offset, 0, 2, north));
  // The file is read through a 1 KB buffer, never whole.
  EXPECT_LE(sir.largest, 1024);
  // Not a list: refused.
  Memory junk;
  junk.bytes = "hello\nS\tx\n";
  EXPECT_FALSE(readListHeader(junk.source(), header));
  EXPECT_EQ(searchStations(junk.source(), "", 0, rows, 5, &total), -1);
  Memory empty;
  EXPECT_EQ(searchStations(empty.source(), "", 0, rows, 5, &total), -1);
}

TEST(TransitStations, SearchesAsItIsTyped) {
  Memory ny = listFile("nyc-subway-part.stn");  // 54 stations of the New York list
  StationRow rows[12];
  int total = 0;
  char query[32];
  foldQuery("B", query, sizeof(query));
  EXPECT_STREQ(query, "b");
  // Transit-Station-Search: "b". The names that start with it first, then those with a word that does.
  ASSERT_EQ(searchStations(ny.source(), query, 0, rows, 12, &total), 9);
  EXPECT_EQ(total, 9);
  EXPECT_STREQ(rows[0].name, "Bedford Av");
  EXPECT_STREQ(rows[0].marks, "L");
  EXPECT_STREQ(rows[1].name, "Bedford-Nostrand Avs");
  EXPECT_STREQ(rows[2].name, "Bedford Park Blvd");
  EXPECT_STREQ(rows[6].name, "Borough Hall");
  EXPECT_STREQ(rows[6].marks, "2 3 4 5");
  EXPECT_STREQ(rows[7].name, "Atlantic Av-Barclays Ctr");
  EXPECT_STREQ(rows[8].name, "Vernon Blvd-Jackson Av");
  // The second page of six.
  ASSERT_EQ(searchStations(ny.source(), query, 6, rows, 6, &total), 3);
  EXPECT_STREQ(rows[0].name, "Borough Hall");
  EXPECT_STREQ(rows[1].name, "Atlantic Av-Barclays Ctr");
  // A word inside the name ("14 St-Union Sq"), capitals and punctuation as typed, several words in any order.
  foldQuery("Union", query, sizeof(query));
  ASSERT_EQ(searchStations(ny.source(), query, 0, rows, 12, &total), 2);
  EXPECT_STREQ(rows[0].name, "Union St");
  EXPECT_STREQ(rows[1].name, "14 St-Union Sq");
  foldQuery("  Times Sq-42 ", query, sizeof(query));
  EXPECT_STREQ(query, "times sq 42");
  ASSERT_EQ(searchStations(ny.source(), query, 0, rows, 12, &total), 1);
  EXPECT_STREQ(rows[0].name, "Times Sq-42 St");
  foldQuery("sq times", query, sizeof(query));
  ASSERT_EQ(searchStations(ny.source(), query, 0, rows, 12, &total), 1);
  EXPECT_STREQ(rows[0].name, "Times Sq-42 St");
  foldQuery("zz", query, sizeof(query));
  EXPECT_EQ(searchStations(ny.source(), query, 0, rows, 12, &total), 0);
  EXPECT_EQ(total, 0);
  // Transit-Station-Nearby: nothing typed, the nearest to the weather place (Times Square) first.
  ASSERT_EQ(nearestStations(ny.source(), 40.7580f, -73.9855f, rows, 8), 8);
  EXPECT_STREQ(rows[0].name, "Times Sq-42 St");
  EXPECT_STREQ(rows[1].name, "Grand Central-42 St");
  EXPECT_STREQ(rows[1].marks, "S");  // the shuttle's platforms (901) lie west of the Lexington Av line's (631)
  EXPECT_STREQ(rows[2].name, "Grand Central-42 St");
  EXPECT_STREQ(rows[2].marks, "4 5 6 7");
  EXPECT_NEAR(rows[0].km, 0.315f, 0.005f);
  for (int i = 1; i < 8; ++i) EXPECT_LE(rows[i - 1].km, rows[i].km);
  // Times Sq-42 St: its lines in the list's order, each with its feed and platforms.
  foldQuery("times", query, sizeof(query));
  ASSERT_EQ(searchStations(ny.source(), query, 0, rows, 12, &total), 1);
  StationInfo station;
  ASSERT_TRUE(readStation(ny.source(), rows[0].offset, station));
  EXPECT_STREQ(station.id, "127");
  EXPECT_EQ(station.lines, 9);
  LineInfo n;
  ASSERT_TRUE(readLine(ny.source(), rows[0].offset, 4, n));
  EXPECT_STREQ(n.id, "N");
  EXPECT_STREQ(n.feed, "-nqrw");
  DirectionInfo north;
  ASSERT_TRUE(readDirection(ny.source(), rows[0].offset, 4, 0, north));
  EXPECT_STREQ(north.match, "R16N");  // the N's own platforms
  LineInfo seven;
  ASSERT_TRUE(readLine(ny.source(), rows[0].offset, 3, seven));
  EXPECT_STREQ(seven.id, "7");
  ASSERT_TRUE(readDirection(ny.source(), rows[0].offset, 3, 1, north));
  EXPECT_STREQ(north.match, "725S");  // the 7's own platforms
}

// The stop the set-up saves, and that it comes back from settings.txt as it went.
TEST(TransitSetup, AChosenStationBecomesAStop) {
  Memory ny = listFile("nyc-subway-part.stn");
  StationRow rows[4];
  ASSERT_EQ(searchStations(ny.source(), "times", 0, rows, 4), 1);
  StationInfo station;
  LineInfo line;
  DirectionInfo north, south;
  ASSERT_TRUE(readStation(ny.source(), rows[0].offset, station));
  ASSERT_TRUE(readLine(ny.source(), rows[0].offset, 4, line));  // the N
  ASSERT_TRUE(readDirection(ny.source(), rows[0].offset, 4, 0, north));
  ASSERT_TRUE(readDirection(ny.source(), rows[0].offset, 4, 1, south));
  cfc::Settings s;
  cfc::setup::makeStop(*findSystem("nyc-subway"), station, line, north, &south, s.stops[0]);
  const cfc::Stop& stop = s.stops[0];
  EXPECT_EQ(stop.system, System::NycSubway);
  EXPECT_STREQ(stop.name, "Times Sq-42 St");
  EXPECT_STREQ(stop.line, "N");
  EXPECT_STREQ(stop.mark, "N");
  EXPECT_STREQ(stop.feed, "-nqrw");
  EXPECT_STREQ(stop.match, "R16N");
  EXPECT_STREQ(stop.otherMatch, "R16S");
  EXPECT_STREQ(stop.otherDirection, "S");
  char title[96];
  char detail[80];
  cfc::setup::slotTitle(stop, title, sizeof(title));
  cfc::setup::slotDetail(stop, detail, sizeof(detail));
  EXPECT_STREQ(title, "New York Subway \xC2\xB7 Times Sq-42 St");
  EXPECT_EQ(std::string(detail), std::string("N \xC2\xB7 ") + north.label);
  char url[400];
  ASSERT_TRUE(arrivalsUrl(*findSystem(stop.system), stop.spec(), url, sizeof(url)));
  EXPECT_STREQ(url, "https://api-endpoint.mta.info/Dataservice/mtagtfsfeeds/nyct%2Fgtfs-nqrw");
  EXPECT_TRUE(readsOtherDirection(*findSystem(stop.system), stop.spec()));

  char text[4096];
  const size_t n = cfc::text::formatSettings(s, text, sizeof(text));
  ASSERT_GT(n, 0u);
  EXPECT_NE(strstr(text, "stop.sys=nyc-subway\n"), nullptr);
  EXPECT_NE(strstr(text, "stop.system=1\n"), nullptr);  // an older build still reads the stop
  EXPECT_NE(strstr(text, "stop.match=R16N\n"), nullptr);
  EXPECT_NE(strstr(text, "second.sys=\n"), nullptr);
  cfc::Settings back;
  cfc::text::parseSettings(text, n, back);
  EXPECT_EQ(memcmp(&back.stops[0], &s.stops[0], sizeof(cfc::Stop)), 0);
  EXPECT_FALSE(back.stops[1].configured());
}

// Every field of both stops at its longest still fits the settings file's buffer.
TEST(TransitSetup, TheLongestStopsFitTheSettingsFile) {
  cfc::Settings s;
  for (cfc::Stop& stop : s.stops) {
    stop.system = System::Entur;
    const auto fill = [](char* out, const size_t cap) {
      memset(out, 'x', cap - 1);
      out[cap - 1] = '\0';
    };
    fill(stop.id, sizeof(stop.id));
    fill(stop.name, sizeof(stop.name));
    fill(stop.line, sizeof(stop.line));
    fill(stop.lineName, sizeof(stop.lineName));
    fill(stop.mark, sizeof(stop.mark));
    fill(stop.feed, sizeof(stop.feed));
    fill(stop.direction, sizeof(stop.direction));
    fill(stop.towards, sizeof(stop.towards));
    fill(stop.match, sizeof(stop.match));
    fill(stop.ends, sizeof(stop.ends));
    fill(stop.otherDirection, sizeof(stop.otherDirection));
    fill(stop.otherTowards, sizeof(stop.otherTowards));
    fill(stop.otherMatch, sizeof(stop.otherMatch));
    fill(stop.otherEnds, sizeof(stop.otherEnds));
  }
  char text[4096];  // CosmosStore.cpp's kSettingsMax
  const size_t n = cfc::text::formatSettings(s, text, sizeof(text));
  ASSERT_GT(n, 0u);
  EXPECT_LT(n, 3000u);
  cfc::Settings back;
  cfc::text::parseSettings(text, n, back);
  EXPECT_EQ(memcmp(&back.stops[1], &s.stops[1], sizeof(cfc::Stop)), 0);
  // A key too long for the cache's 40 bytes is a hash: two such stops still differ.
  char a[40];
  char b[40];
  cfc::text::stopKey(s.stops[0], a, sizeof(a));
  s.stops[1].direction[0] = 'y';
  cfc::text::stopKey(s.stops[1], b, sizeof(b));
  EXPECT_LT(strlen(a), sizeof(a));
  EXPECT_STRNE(a, b);
}

// --- Settings saved before 5m ------------------------------------------------------------------------------------

namespace {
// settings.txt as the builds before 5m wrote it (Times Sq and Oxford Circus, from the bundled list of the time).
const char kOldSettings[] =
    "sign=4\nlocation=10036\nunits=F\n"
    "stop.system=1\nstop.id=R16\nstop.name=Times Sq\nstop.line=N\nstop.direction=N\nstop.towards=Queens\n"
    "second.system=3\nsecond.id=940GZZLUOXC\nsecond.name=Oxford Circus\nsecond.line=victoria\n"
    "second.direction=Northbound\nsecond.towards=Northbound\n"
    "birth.year=1985\nbirth.month=3\nbirth.day=14\nbirth.hour=12\nbirth.minute=0\nbirth.city=New York\n";
}  // namespace

TEST(TransitMigration, AnOldSettingsFileKeepsWorking) {
  cfc::Settings s;
  cfc::text::parseSettings(kOldSettings, sizeof(kOldSettings) - 1, s);
  // New York: the system, the platform ids of both directions, the line group's feed and the line's mark.
  const cfc::Stop& ny = s.stops[0];
  EXPECT_EQ(ny.system, System::NycSubway);
  EXPECT_STREQ(ny.id, "R16");
  EXPECT_STREQ(ny.name, "Times Sq");
  EXPECT_STREQ(ny.line, "N");
  EXPECT_STREQ(ny.direction, "N");
  EXPECT_STREQ(ny.towards, "Queens");
  EXPECT_STREQ(ny.match, "R16N");
  EXPECT_STREQ(ny.otherMatch, "R16S");
  EXPECT_STREQ(ny.otherDirection, "S");
  EXPECT_STREQ(ny.otherTowards, "Downtown");  // the old bundled list's other direction
  EXPECT_STREQ(ny.feed, "-nqrw");
  EXPECT_STREQ(ny.mark, "N");
  // London: the Underground, with the line's other bound beside it.
  const cfc::Stop& tube = s.stops[1];
  EXPECT_EQ(tube.system, System::London);
  EXPECT_STREQ(tube.line, "victoria");
  EXPECT_STREQ(tube.direction, "Northbound");
  EXPECT_STREQ(tube.otherDirection, "Southbound");
  EXPECT_STREQ(tube.otherTowards, "Southbound");
  // The rest of the file is read as before (its sign= line is skipped since 6c: the built-in sign line is gone).
  EXPECT_STREQ(s.location, "10036");
  EXPECT_EQ(s.birth.year, 1985);

  // The same requests as before 5m.
  char url[400];
  ASSERT_TRUE(arrivalsUrl(*findSystem(ny.system), ny.spec(), url, sizeof(url)));
  EXPECT_STREQ(url, "https://api-endpoint.mta.info/Dataservice/mtagtfsfeeds/nyct%2Fgtfs-nqrw");
  ASSERT_TRUE(arrivalsUrl(*findSystem(tube.system), tube.spec(), url, sizeof(url)));
  EXPECT_STREQ(url, "https://api.tfl.gov.uk/StopPoint/940GZZLUOXC/Arrivals");
  // And the same cache key: arrivals fetched by the old build still count as this stop's.
  char key[40];
  cfc::text::stopKey(ny, key, sizeof(key));
  EXPECT_STREQ(key, "1|R16|N|N");
  cfc::text::stopKey(tube, key, sizeof(key));
  EXPECT_STREQ(key, "3|940GZZLUOXC|victoria|Northbound");

  // Saved again, the file is in the 5m form, and reads back the same; an older build still finds its two systems.
  char text[4096];
  const size_t n = cfc::text::formatSettings(s, text, sizeof(text));
  ASSERT_GT(n, 0u);
  EXPECT_NE(strstr(text, "stop.sys=nyc-subway\n"), nullptr);
  EXPECT_NE(strstr(text, "stop.system=1\n"), nullptr);
  EXPECT_NE(strstr(text, "second.sys=tube\n"), nullptr);
  EXPECT_NE(strstr(text, "second.system=3\n"), nullptr);
  cfc::Settings again;
  cfc::text::parseSettings(text, n, again);
  EXPECT_EQ(memcmp(&again.stops[0], &s.stops[0], sizeof(cfc::Stop)), 0);
  EXPECT_EQ(memcmp(&again.stops[1], &s.stops[1], sizeof(cfc::Stop)), 0);
}

TEST(TransitMigration, OldStopsFindTheirSystem) {
  const auto old = [](const int system, const char* id, const char* line, const char* direction) {
    char text[200];
    const int n = snprintf(text, sizeof(text), "stop.system=%d\nstop.id=%s\nstop.line=%s\nstop.direction=%s\n", system, id,
                           line, direction);
    cfc::Settings s;
    cfc::text::parseSettings(text, static_cast<size_t>(n), s);
    return s.stops[0];
  };
  // The Staten Island Railway was a subway route before 5m.
  cfc::Stop stop = old(1, "S31", "SI", "S");
  EXPECT_EQ(stop.system, System::StatenIsland);
  EXPECT_STREQ(stop.match, "S31S");
  EXPECT_STREQ(stop.otherMatch, "S31N");
  EXPECT_STREQ(stop.mark, "SI");
  // A typed subway stop with no line cannot be fetched (its feed is per line group), as before.
  stop = old(1, "127", "", "N");
  EXPECT_STREQ(stop.feed, "");
  // A shuttle's feed.
  stop = old(1, "S01", "FS", "N");
  EXPECT_STREQ(stop.feed, "-bdfm");
  // "London" covered every TfL mode: the id and the line say which.
  EXPECT_EQ(old(3, "940GZZLUKSX", "piccadilly", "Eastbound").system, System::London);
  EXPECT_STREQ(old(3, "940GZZLUKSX", "piccadilly", "Eastbound").otherDirection, "Westbound");
  EXPECT_EQ(old(3, "940GZZDLBNK", "dlr", "").system, System::Dlr);
  EXPECT_EQ(old(3, "940GZZCRECR", "tram", "").system, System::LondonTrams);
  EXPECT_EQ(old(3, "910GHGHI", "mildmay", "").system, System::Overground);
  EXPECT_EQ(old(3, "910GTOTCTRD", "elizabeth", "").system, System::Elizabeth);
  // A stop taking every platform has no other direction.
  EXPECT_STREQ(old(3, "940GZZLUOXC", "", "").otherDirection, "");
  // WriteInk's NYC bus (2) is still left out; nothing set stays nothing.
  EXPECT_EQ(old(2, "MTA_308214", "B67", "").system, System::None);
  EXPECT_FALSE(old(0, "", "", "").configured());
  // A 5m file wins over a stray old number.
  const char mixed[] = "stop.system=1\nstop.sys=lirr\nstop.id=8\nstop.match=8\n";
  cfc::Settings s;
  cfc::text::parseSettings(mixed, sizeof(mixed) - 1, s);
  EXPECT_EQ(s.stops[0].system, System::Lirr);
  EXPECT_STREQ(s.stops[0].match, "8");
  // An unknown key (a system a later build adds): not set up here, the rest of the file still read.
  const char later[] = "stop.sys=mars-metro\nstop.id=1\nlocation=Paris\n";
  cfc::Settings t;
  cfc::text::parseSettings(later, sizeof(later) - 1, t);
  EXPECT_EQ(t.stops[0].system, System::None);
  EXPECT_STREQ(t.location, "Paris");
  // 6c: a stop of a system read whole since then (HSL) keeps its system and its cache key; a VR stop (it could
  // not be set up: VR was listed as not supported) reads as none.
  const char helsinki[] = "stop.sys=hsl\nstop.system=0\nstop.id=1020453\nstop.line=31M1,31M1B\nstop.direction=1\n"
                          "second.sys=vr\nsecond.system=0\nsecond.id=PSL\n";
  cfc::Settings u;
  cfc::text::parseSettings(helsinki, sizeof(helsinki) - 1, u);
  EXPECT_EQ(u.stops[0].system, System::Hsl);
  char key[40];
  cfc::text::stopKey(u.stops[0], key, sizeof(key));
  EXPECT_STREQ(key, "29|1020453|31M1,31M1B|1");
  EXPECT_EQ(u.stops[1].system, System::None);
}
