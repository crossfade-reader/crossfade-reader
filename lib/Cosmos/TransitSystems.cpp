#include "TransitSystems.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <initializer_list>

namespace cosmos::transit {
namespace {

using F = Family;
using R = Reader;
using S = Support;
using M = MarkStyle;
using Z = Zone;
constexpr Region US = Region::NorthAmerica;
constexpr Region UK = Region::UkIreland;
constexpr Region EU = Region::Europe;
constexpr Region AP = Region::AsiaPacific;

#define MTA "https://api-endpoint.mta.info/Dataservice/mtagtfsfeeds/"
#define TFL "https://api.tfl.gov.uk/StopPoint/{id}/Arrivals"
#define TFL_CREDIT "Powered by TfL Open Data"
#define MTA_CREDIT "Data: Metropolitan Transportation Authority"

// By region, then by name. measuredBytes: the larger of the survey's figure (3 Dec 2026, KEYLESS.md) and the
// answers measured for the host tests (4 Dec 2026, 04:26 UTC; the six 6c added and HSL and SNCF, 21:24 and 21:48).
const SystemInfo kSystems[] = {
    // --- United States & Canada
    {System::Bart, "bart", "BART", "San Francisco Bay Area", US, F::GtfsRt, R::GtfsRt, S::Ready, M::Bar, Z::Utc, 37.80f,
     -122.20f, 45, 40725, "https://api.bart.gov/gtfsrt/tripupdate.aspx", "Data: Bay Area Rapid Transit"},
    {System::Brightline, "brightline", "Brightline", "Florida", US, F::GtfsRt, R::GtfsRt, S::Ready, M::Bar, Z::Utc,
     27.20f, -80.60f, 180, 1936, "https://feed.gobrightline.com/trip_updates.pb", "Data: Brightline"},
    // The Texas open-data portal's address, sent on to a signed download (two redirects).
    {System::CapMetro, "capmetro", "CapMetro Rail", "Austin", US, F::GtfsRt, R::GtfsRt, S::Ready, M::Bar, Z::Utc,
     30.42f, -97.79f, 25, 505214, "https://data.texas.gov/download/rmk2-acnw/application%2Foctet-stream",
     "Data: Capital Metropolitan Transportation Authority"},
    {System::CharlotteLynx, "lynx", "Charlotte LYNX", "", US, F::GtfsRt, R::GtfsRt, S::Ready, M::Bar, Z::Utc, 35.20f,
     -80.85f, 20, 352927, "https://gtfsrealtime.ridetransit.org/GTFSRealTime/TripUpdate/Tripupdates.pb",
     "Data: Charlotte Area Transit System"},
    // The City of Calgary's open-data portal, as Texas's.
    {System::CTrain, "ctrain", "CTrain", "Calgary", US, F::GtfsRt, R::GtfsRt, S::Ready, M::Bar, Z::Utc, 51.04f,
     -114.07f, 20, 1694468, "https://data.calgary.ca/download/gs4m-mdc2/application%2Foctet-stream",
     "Contains information licensed under the Open Government Licence - City of Calgary"},
    {System::Link, "link", "Link", "Seattle", US, F::GtfsRt, R::GtfsRt, S::Ready, M::Bar, Z::Utc, 47.55f, -122.30f, 40,
     22189, "https://feeds.soundtransit.org/trip_updates.pb", "Data: Sound Transit"},
    {System::Lirr, "lirr", "Long Island Rail Road", "", US, F::GtfsRt, R::GtfsRt, S::Ready, M::Bar, Z::Utc, 40.80f,
     -73.20f, 90, 84476, MTA "lirr%2Fgtfs-lirr", MTA_CREDIT},
    {System::Marc, "marc", "MARC", "Maryland", US, F::GtfsRt, R::GtfsRt, S::Ready, M::Bar, Z::Utc, 39.20f, -76.90f, 80,
     1262, "https://mdotmta-gtfs-rt.s3.amazonaws.com/MARC%20RT/marc-tu.pb", "Data: Maryland Transit Administration"},
    {System::Mbta, "mbta", "MBTA", "Boston", US, F::PerStop, R::Mbta, S::Ready, M::Bar, Z::Utc, 42.36f, -71.06f, 60,
     3867,
     "https://api-v3.mbta.com/predictions?filter%5Bstop%5D={id}&filter%5Broute%5D={line}&page%5Blimit%5D=30"
     "&fields%5Bprediction%5D=arrival_time,departure_time,direction_id&sort=departure_time",
     "Data: MassDOT"},
    {System::MetroTransit, "metro-transit", "Metro Transit", "Minneapolis", US, F::PerStop, R::NexTrip, S::Ready,
     M::Bar, Z::Utc, 44.96f, -93.20f, 30, 6453, "https://svc.metrotransit.org/nextrip/{line}/{dir}/{id}",
     "Data: Metro Transit"},
    {System::MetroNorth, "mnr", "Metro-North", "", US, F::GtfsRt, R::GtfsRt, S::Ready, M::Bar, Z::Utc, 41.20f, -73.60f,
     90, 175406, MTA "mnr%2Fgtfs-mnr", MTA_CREDIT},
    {System::NycSubway, "nyc-subway", "New York Subway", "", US, F::GtfsRt, R::GtfsRt, S::Ready, M::Disc, Z::Utc,
     40.73f, -73.94f, 22, 197723, MTA "nyct%2Fgtfs{feed}", MTA_CREDIT},
    // Unofficial: the departure board query of NJ Transit's own website (POST, no key, no sign-up), by the owner's
    // choice; its official feeds need a developer account. The answer is about 1.6 KB a station (6 Dec 2026).
    {System::NjTransit, "njt", "NJ Transit Rail", "New Jersey", US, F::PerStop, R::NjTransit, S::Ready, M::Bar,
     Z::UsEastern, 40.45f, -74.45f, 110, 1595, "https://www.njtransit.com/api/graphql/graphql",
     "Data: NJ TRANSIT (unofficial, may stop working)", true},
    {System::Pittsburgh, "prt", "Pittsburgh Light Rail", "", US, F::GtfsRt, R::GtfsRt, S::Ready, M::Bar, Z::Utc, 40.40f,
     -80.02f, 20, 5193, "https://truetime.rideprt.org/gtfsrt-train/trips", "Data: Pittsburgh Regional Transit"},
    {System::PortlandStreetcar, "portland-streetcar", "Portland Streetcar", "", US, F::PerStop, R::Umo, S::Ready,
     M::Bar, Z::Utc, 45.52f, -122.67f, 6, 1155,
     "https://webservices.umoiq.com/service/publicXMLFeed?command=predictions&a=portland-sc&r={line}&s={match}",
     "All data copyright Portland Streetcar"},
    // GCRTA's own GTFS-realtime service (its developer page links this host's alerts; its trip updates there go
    // through a keyed service instead).
    {System::ClevelandRta, "gcrta", "RTA Rapid Transit", "Cleveland", US, F::GtfsRt, R::GtfsRt, S::Ready, M::Bar,
     Z::Utc, 41.47f, -81.66f, 20, 1776437,
     "https://gtfs-rt.gcrta.vontascloud.com/TMGTFSRealTimeWebService/TripUpdate/TripUpdates.pb",
     "Data: Greater Cleveland Regional Transit Authority"},
    {System::Rtd, "rtd", "RTD", "Denver", US, F::GtfsRt, R::GtfsRt, S::Ready, M::Bar, Z::Utc, 39.76f, -104.92f, 35,
     627601, "https://open-data.rtd-denver.com/files/gtfs-rt/rtd/TripUpdate.pb",
     "Data: Regional Transportation District"},
    // The subway and trolleys, in SEPTA's feed for its buses (no per-stop answer has them).
    {System::SeptaMetro, "septa-metro", "SEPTA Metro", "Philadelphia", US, F::GtfsRt, R::GtfsRt, S::Ready, M::Bar,
     Z::Utc, 39.97f, -75.17f, 22, 1300099, "https://www3.septa.org/gtfsrt/septa-pa-us/Trip/rtTripUpdates.pb",
     "Data: SEPTA"},
    {System::SeptaRail, "septa", "SEPTA Regional Rail", "Philadelphia", US, F::PerStop, R::Septa, S::Ready, M::Bar,
     Z::UsEastern, 40.00f, -75.20f, 60, 3492, "https://www3.septa.org/api/Arrivals/index.php?station={id}&results=10",
     "Data: SEPTA"},
    {System::StatenIsland, "sir", "Staten Island Railway", "", US, F::GtfsRt, R::GtfsRt, S::Ready, M::Disc, Z::Utc,
     40.58f, -74.13f, 10, 7821, MTA "nyct%2Fgtfs-si", MTA_CREDIT},
    // The surface network's feed (TTC BusTime): the subway is not in it.
    {System::TtcStreetcars, "ttc", "TTC streetcars", "Toronto", US, F::GtfsRt, R::GtfsRt, S::Ready, M::Bar, Z::Utc,
     43.66f, -79.39f, 14, 750722, "https://bustime.ttc.ca/gtfsrt/trips",
     "Contains information licensed under the Open Government Licence - Toronto"},
    {System::Vre, "vre", "VRE", "Virginia", US, F::GtfsRt, R::GtfsRt, S::Ready, M::Bar, Z::Utc, 38.60f, -77.35f, 70,
     1914, "https://gtfs.vre.org/containercdngtfsupload/TripUpdateFeed", "Data: Virginia Railway Express"},
    // --- United Kingdom & Ireland
    {System::Dlr, "dlr", "DLR", "London", UK, F::PerStop, R::Tfl, S::Ready, M::London, Z::Utc, 51.505f, -0.01f, 8, 5106,
     TFL, TFL_CREDIT},
    {System::Elizabeth, "elizabeth", "Elizabeth line", "London", UK, F::PerStop, R::Tfl, S::Ready, M::London, Z::Utc,
     51.52f, -0.30f, 60, 55847, TFL, TFL_CREDIT},
    {System::IrishRail, "irish-rail", "Irish Rail", "Ireland", UK, F::PerStop, R::IrishRail, S::Ready, M::Bar,
     Z::Dublin, 53.20f, -7.60f, 220, 18120,
     "https://api.irishrail.ie/realtime/realtime.asmx/getStationDataByCodeXML?StationCode={id}", "Data: Irish Rail"},
    {System::Overground, "overground", "London Overground", "", UK, F::PerStop, R::Tfl, S::Ready, M::London, Z::Utc,
     51.53f, -0.10f, 30, 40003, TFL, TFL_CREDIT},
    {System::LondonTrams, "london-trams", "London Trams", "", UK, F::PerStop, R::Tfl, S::Ready, M::London, Z::Utc,
     51.38f, -0.09f, 8, 1698, TFL, TFL_CREDIT},
    {System::London, "tube", "London Underground", "", UK, F::PerStop, R::Tfl, S::Ready, M::London, Z::Utc, 51.51f,
     -0.13f, 28, 34213, TFL, TFL_CREDIT},
    {System::Luas, "luas", "Luas", "Dublin", UK, F::PerStop, R::Luas, S::Ready, M::Bar, Z::Dublin, 53.33f, -6.28f, 12,
     772, "https://luasforecasts.rpa.ie/xml/get.ashx?action=forecast&stop={id}&encrypt=false",
     "Data: Transport Infrastructure Ireland (CC BY)"},
    // --- Europe
    {System::Entur, "entur", "Entur", "Norway", EU, F::PerStop, R::Entur, S::Ready, M::Bar, Z::Utc, 62.00f, 10.00f, 900,
     3709, "https://api.entur.io/journey-planner/v3/graphql", "Data: Entur (NLOD)"},
    {System::Fgc, "fgc", "FGC", "Barcelona", EU, F::GtfsRt, R::GtfsRt, S::Ready, M::Bar, Z::Utc, 41.50f, 1.95f, 45,
     12837,
     "https://dadesobertes.fgc.cat/explore/dataset/trip-updates-gtfs_realtime/files/"
     "735985017f62fd33b2fe46e31ce53829/download",
     "Data: Ferrocarrils de la Generalitat de Catalunya"},
    {System::Hsl, "hsl", "HSL", "Helsinki", EU, F::GtfsRt, R::GtfsRt, S::Ready, M::Bar, Z::Utc, 60.20f, 24.94f, 30,
     856722, "https://realtime.hsl.fi/realtime/trip-updates/v2/hsl", "Data: Helsinki Region Transport"},
    {System::Krakow, "krakow", "Krak\xC3\xB3w trams", "", EU, F::GtfsRt, R::GtfsRt, S::Ready, M::Bar, Z::Utc, 50.06f,
     19.94f, 12, 201837, "https://gtfs.ztp.krakow.pl/TripUpdates_T.pb", "Data: ZTP Krak\xC3\xB3w"},
    {System::MetroBilbao, "bilbao", "Metro Bilbao", "", EU, F::GtfsRt, R::GtfsRt, S::Ready, M::Bar, Z::Utc, 43.27f,
     -2.95f, 15, 14013, "https://ctb-gtfs-rt.s3.eu-south-2.amazonaws.com/metro-bilbao-trip-updates.pb",
     "Data: Consorcio de Transportes de Bizkaia"},
    {System::Sl, "sl", "SL", "Stockholm", EU, F::PerStop, R::Sl, S::Ready, M::Bar, Z::CentralEurope, 59.33f, 18.06f, 50,
     39573, "https://transport.integration.sl.se/v1/sites/{id}/departures?forecast=60", "Data: Region Stockholm"},
    // Through France's national access point (transport.data.gouv.fr), where SNCF publishes it.
    {System::Sncf, "sncf", "SNCF", "France", EU, F::GtfsRt, R::GtfsRt, S::Ready, M::Bar, Z::Utc, 46.60f, 2.40f, 500,
     691180, "https://proxy.transport.data.gouv.fr/resource/sncf-gtfs-rt-trip-updates", "Data: SNCF (ODbL)"},
    {System::WienerLinien, "wiener-linien", "Wiener Linien", "Vienna", EU, F::PerStop, R::WienerLinien, S::Ready,
     M::Bar, Z::Utc, 48.21f, 16.37f, 15, 5802, "https://www.wienerlinien.at/ogd_realtime/monitor?{rbls}",
     "Data: Wiener Linien"},
    // --- Asia-Pacific
    {System::Adelaide, "adelaide", "Adelaide Metro", "", AP, F::GtfsRt, R::GtfsRt, S::Ready, M::Bar, Z::Utc, -34.93f,
     138.60f, 40, 352256, "https://gtfs.adelaidemetro.com.au/v1/realtime/trip_updates",
     "Data: Government of South Australia (CC BY 4.0)"},
    {System::Mtr, "mtr", "MTR", "Hong Kong", AP, F::PerStop, R::HkMtr, S::Ready, M::Bar, Z::HongKong, 22.33f, 114.17f,
     25, 1036, "https://rt.data.gov.hk/v1/transport/mtr/getSchedule.php?line={line}&sta={id}",
     "Data: MTR / data.gov.hk"},
    {System::MtrLightRail, "mtr-lr", "MTR Light Rail", "Hong Kong", AP, F::PerStop, R::HkLightRail, S::Ready, M::Bar,
     Z::HongKong, 22.42f, 113.99f, 8, 3611, "https://rt.data.gov.hk/v1/transport/mtr/lrt/getSchedule?station_id={id}",
     "Data: MTR / data.gov.hk"},
    {System::QueenslandRail, "qr", "Queensland Rail", "", AP, F::GtfsRt, R::GtfsRt, S::Ready, M::Bar, Z::Utc, -27.47f,
     153.02f, 110, 127833, "https://gtfsrt.api.translink.com.au/api/realtime/SEQ/TripUpdates/Rail",
     "Data: Translink, Queensland (CC BY 4.0)"},
};

constexpr int kCount = static_cast<int>(sizeof(kSystems) / sizeof(kSystems[0]));

bool unreserved(const char c) {
  return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
         c == '.' || c == '~';
}

// Appends text, percent-encoded when asked; false once it no longer fits.
bool put(char* out, const size_t cap, size_t& at, const char* text, const size_t length, const bool encode) {
  static const char kHex[] = "0123456789ABCDEF";
  for (size_t i = 0; i < length; ++i) {
    const char c = text[i];
    if (!encode || unreserved(c)) {
      if (at + 1 >= cap) return false;
      out[at++] = c;
    } else {
      if (at + 3 >= cap) return false;
      out[at++] = '%';
      out[at++] = kHex[(static_cast<unsigned char>(c) >> 4) & 15];
      out[at++] = kHex[static_cast<unsigned char>(c) & 15];
    }
  }
  out[at] = '\0';
  return true;
}

// "stopId=4116&stopId=4117" for each number of the two comma separated lists.
bool putRbls(char* out, const size_t cap, size_t& at, const char* a, const char* b) {
  bool any = false;
  for (const char* list : {a, b}) {
    for (const char* p = list; p && *p;) {
      const char* end = std::strchr(p, ',');
      const size_t n = end ? static_cast<size_t>(end - p) : std::strlen(p);
      if (n > 0) {
        if (any && !put(out, cap, at, "&", 1, false)) return false;
        if (!put(out, cap, at, "stopId=", 7, false) || !put(out, cap, at, p, n, true)) return false;
        any = true;
      }
      if (!end) break;
      p = end + 1;
    }
  }
  return any;
}

int64_t daysFromCivil(int year, const int month, const int day) {
  year -= month <= 2 ? 1 : 0;
  const int era = (year >= 0 ? year : year - 399) / 400;
  const unsigned yoe = static_cast<unsigned>(year - era * 400);
  const unsigned doy = (153u * static_cast<unsigned>(month + (month > 2 ? -3 : 9)) + 2) / 5 + static_cast<unsigned>(day) - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return static_cast<int64_t>(era) * 146097 + static_cast<int64_t>(doe) - 719468;
}

// 0 Sunday ... 6 Saturday.
int weekday(const int64_t days) { return static_cast<int>(((days % 7) + 11) % 7); }

// The day of month of the n-th Sunday (1-based), or of the last one (n = 0).
int sundayOf(const int year, const int month, const int n) {
  if (n > 0) {
    const int first = 1 + (7 - weekday(daysFromCivil(year, month, 1))) % 7;
    return first + 7 * (n - 1);
  }
  static const int kDays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  const int last = kDays[month - 1];  // March and October only: no leap day to mind
  return last - weekday(daysFromCivil(year, month, last));
}

bool digits(const char*& p, const char* end, const int count, int& out) {
  out = 0;
  for (int i = 0; i < count; ++i) {
    if (p >= end || *p < '0' || *p > '9') return false;
    out = out * 10 + (*p++ - '0');
  }
  return true;
}

}  // namespace

int systemCount() { return kCount; }

const SystemInfo& systemAt(const int index) { return kSystems[index >= 0 && index < kCount ? index : 0]; }

const SystemInfo* findSystem(const System system) {
  if (system == System::None) return nullptr;
  for (const SystemInfo& s : kSystems) {
    if (s.system == system) return &s;
  }
  return nullptr;
}

const SystemInfo* findSystem(const char* key) {
  if (!key || !*key) return nullptr;
  for (const SystemInfo& s : kSystems) {
    if (std::strcmp(s.key, key) == 0) return &s;
  }
  return nullptr;
}

const char* regionName(const Region region) {
  switch (region) {
    case Region::NorthAmerica:
      return "United States & Canada";
    case Region::UkIreland:
      return "United Kingdom & Ireland";
    case Region::Europe:
      return "Europe";
    case Region::AsiaPacific:
      return "Asia-Pacific";
    case Region::Count:
      break;
  }
  return "";
}

bool stationListPath(const SystemInfo& info, char* out, const size_t cap) {
  const int n = std::snprintf(out, cap, "%s/%s.stn", kStationListFolder, info.key);
  return n > 0 && static_cast<size_t>(n) < cap;
}

bool arrivalsUrl(const SystemInfo& info, const StopSpec& stop, char* out, const size_t cap) {
  if (cap == 0) return false;
  size_t at = 0;
  out[0] = '\0';
  for (const char* p = info.endpoint; *p;) {
    if (*p != '{') {
      if (!put(out, cap, at, p, 1, false)) return false;
      ++p;
      continue;
    }
    const char* close = std::strchr(p, '}');
    if (!close) return false;
    const size_t n = static_cast<size_t>(close - p - 1);
    const auto is = [&](const char* name) { return std::strlen(name) == n && std::strncmp(p + 1, name, n) == 0; };
    if (is("rbls")) {
      if (!putRbls(out, cap, at, stop.match, stop.otherMatch)) return false;
    } else {
      const char* value = is("id")      ? stop.id
                          : is("line")  ? stop.line
                          : is("dir")   ? stop.direction
                          : is("match") ? stop.match
                          : is("feed")  ? stop.feed
                                        : nullptr;
      if (!value) return false;
      // A feed's suffix is part of the path as the table writes it ("-ace"); a stop's own fields are encoded.
      const bool isFeed = is("feed");
      if (!isFeed && !*value && !is("line")) return false;
      if (!put(out, cap, at, value, std::strlen(value), !isFeed)) return false;
    }
    p = close + 1;
  }
  return at > 0;
}

bool arrivalsBody(const SystemInfo& info, const StopSpec& stop, char* out, const size_t cap) {
  if (cap == 0) return false;
  out[0] = '\0';
  if (info.reader == Reader::NjTransit) {
    // The station's code (NP, NY): letters and digits only.
    if (!*stop.id || std::strlen(stop.id) > 8) return false;
    for (const char* p = stop.id; *p; ++p) {
      if (!((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9'))) return false;
    }
    const int n = std::snprintf(out, cap,
                                "{\"query\":\"{getTrainDepartureScreens(station:\\\"%s\\\"){items{trainID destination "
                                "status track line departureDate}}}\"}",
                                stop.id);
    return n > 0 && static_cast<size_t>(n) < cap;
  }
  if (info.reader != Reader::Entur) return true;
  // The id is a NeTEx id (letters, digits, colons): anything else has no place in the query.
  for (const char* p = stop.id; *p; ++p) {
    if (!unreserved(*p) && *p != ':') return false;
  }
  if (!*stop.id) return false;
  const int n = std::snprintf(out, cap,
                              "{\"query\":\"{stopPlace(id:\\\"%s\\\"){estimatedCalls(numberOfDepartures:40,"
                              "timeRange:10800){expectedDepartureTime aimedDepartureTime realtime "
                              "destinationDisplay{frontText} quay{id} serviceJourney{line{publicCode}}}}}\"}",
                              stop.id);
  return n > 0 && static_cast<size_t>(n) < cap;
}

size_t answerLimit(const SystemInfo& info) {
  return info.family == Family::GtfsRt ? kFeedLimitBytes : kStopAnswerLimitBytes;
}

float distanceKm(const float lat1, const float lon1, const float lat2, const float lon2) {
  constexpr float kRad = 0.017453292f;
  const float dLat = (lat2 - lat1) * kRad;
  const float dLon = (lon2 - lon1) * kRad;
  const float a = std::sin(dLat / 2) * std::sin(dLat / 2) +
                  std::cos(lat1 * kRad) * std::cos(lat2 * kRad) * std::sin(dLon / 2) * std::sin(dLon / 2);
  return 6371.0f * 2 * std::atan2(std::sqrt(a), std::sqrt(1 - a));
}

int nearSystems(const float latitude, const float longitude, const SystemInfo** out, const int max) {
  int n = 0;
  float gap[kCount];
  for (const SystemInfo& s : kSystems) {
    const float d = distanceKm(latitude, longitude, s.latitude, s.longitude) - static_cast<float>(s.radiusKm);
    if (d > kNearKm) continue;
    const float g = d > 0 ? d : 0;
    // Insertion by (gap, reach): the table's order breaks what is left.
    int at = n;
    while (at > 0 && (gap[at - 1] > g || (gap[at - 1] == g && out[at - 1]->radiusKm > s.radiusKm))) --at;
    if (at >= max) continue;
    const int last = n < max ? n : max - 1;
    for (int i = last; i > at; --i) {
      out[i] = out[i - 1];
      gap[i] = gap[i - 1];
    }
    out[at] = &s;
    gap[at] = g;
    if (n < max) ++n;
  }
  return n;
}

int64_t localToUtc(const Zone zone, const int year, const int month, const int day, const int hour, const int minute,
                   const int second) {
  const int64_t local = daysFromCivil(year, month, day) * 86400 + hour * 3600 + minute * 60 + second;
  switch (zone) {
    case Zone::Utc:
      return local;
    case Zone::HongKong:
      return local - 8 * 3600;
    case Zone::UsEastern: {
      // Daylight time from 2:00 on March's second Sunday to 2:00 on November's first.
      const int64_t start = daysFromCivil(year, 3, sundayOf(year, 3, 2)) * 86400 + 2 * 3600;
      const int64_t end = daysFromCivil(year, 11, sundayOf(year, 11, 1)) * 86400 + 2 * 3600;
      return local + (local >= start && local < end ? 4 : 5) * 3600;
    }
    case Zone::Dublin:
    case Zone::CentralEurope: {
      // Summer time from 01:00 UTC on March's last Sunday to 01:00 UTC on October's last.
      const int64_t standard = zone == Zone::Dublin ? 0 : 3600;
      const int64_t utc = local - standard;
      const int64_t start = daysFromCivil(year, 3, sundayOf(year, 3, 0)) * 86400 + 3600;
      const int64_t end = daysFromCivil(year, 10, sundayOf(year, 10, 0)) * 86400 + 3600;
      return utc >= start && utc - 3600 < end ? utc - 3600 : utc;
    }
  }
  return local;
}

bool parseLocalTime(const Zone zone, const char* text, const size_t length, int64_t& epoch) {
  const char* p = text;
  const char* end = text + length;
  int year, month, day, hour, minute, second = 0;
  if (!digits(p, end, 4, year) || p >= end || *p++ != '-' || !digits(p, end, 2, month) || p >= end || *p++ != '-' ||
      !digits(p, end, 2, day) || p >= end || (*p != 'T' && *p != ' ')) {
    return false;
  }
  ++p;
  if (!digits(p, end, 2, hour) || p >= end || *p++ != ':' || !digits(p, end, 2, minute)) return false;
  if (p < end && *p == ':') {
    ++p;
    if (!digits(p, end, 2, second)) return false;
  }
  if (month < 1 || month > 12 || day < 1 || day > 31 || hour > 23 || minute > 59 || second > 60) return false;
  epoch = localToUtc(zone, year, month, day, hour, minute, second);
  return true;
}

}  // namespace cosmos::transit
