#include "CosmosStore.h"

#if CROSSFADE_AUDIO

#include <Arduino.h>
#include <HalClock.h>
#include <HalStorage.h>
#include <I18n.h>
#include <Logging.h>
#include <TrustedTime.h>
#include <esp_heap_caps.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <mutex>
#include <new>
#include <string>
#include <vector>

#include <TransitReaders.h>

#include "CosmosBlob.h"
#include "CosmosData.h"
#include "CosmosRestart.h"
#include "CosmosRules.h"
#include "CosmosSnapshot.h"
#include "CosmosStations.h"
#include "CosmosText.h"
// Arduino.h defines word(...) as makeWord(...), which would rename vocab::word here and leave it unlinked.
#undef word
#include "CosmosVocab.h"
#include "CrossPointSettings.h"

namespace cf::cosmos {

namespace {

namespace eph = ::cosmos::ephemeris;

constexpr const char* kDir = "/.crosspoint/cosmos";
constexpr const char* kSettingsPath = "/.crosspoint/cosmos/settings.txt";
constexpr const char* kCachePath = "/.crosspoint/cosmos/cache.bin";
constexpr const char* kReadingPath = "/.crosspoint/cosmos/reading.bin";
constexpr const char* kSkyPath = "/.crosspoint/cosmos/sky.bin";
constexpr const char* kZonePath = "/.crosspoint/cosmos/zone.txt";
constexpr const char* kKeyDir = "/cosmos";
constexpr const char* kKeyPath = "/cosmos/freeastro-key.txt";
constexpr size_t kSettingsMax = 4096;
constexpr size_t kKeyFileMax = 512;

// The binary files' header and versions: CosmosBlob.h.
using Blob = blob::Kind;
using blob::kCacheVersion;
using blob::kReadingVersion;
using blob::kSkyVersion;

State* g_state = nullptr;          // PSRAM; written under g_lock once g_loaded
eph::SkyCache* g_sky = nullptr;    // PSRAM; main task only
std::mutex g_lock;
std::atomic<bool> g_loaded{false};
std::atomic<uint32_t> g_version{0};
char g_placeZone[48] = {};  // store::placeZone(); under g_lock
std::atomic<bool> g_refreshing{false};
std::atomic<uint8_t> g_lastResult{static_cast<uint8_t>(RefreshResult::Ok)};
std::atomic<uint32_t> g_lastAttemptAt{0};
std::atomic<uint8_t> g_stopsFailed{0};  // bit per stop: the last refresh did not bring it
// This boot's last attempt (main task): without a clock it stands in for the saved attempt time.
unsigned long g_attemptMs = 0;
bool g_attempted = false;

template <typename T>
T* psramNew() {
  void* p = heap_caps_malloc(sizeof(T), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!p) p = malloc(sizeof(T));
  return p ? new (p) T() : nullptr;
}

void bump() {
  uint32_t v = g_version.load() + 1;
  if (v == 0) v = 1;
  g_version.store(v);
}

bool readBlob(const char* path, const Blob kind, const uint16_t version, void* out, const size_t size) {
  HalFile file;
  if (!Storage.exists(path) || !Storage.openFileForRead("COSMOS", path, file)) return false;
  blob::Header h{};
  const bool ok = file.read(&h, sizeof(h)) == static_cast<int>(sizeof(h)) && blob::accepts(h, kind, version, size) &&
                  file.read(out, size) == static_cast<int>(size);
  file.close();
  if (!ok) LOG_INF("COSMOS", "%s: not this build's format, ignored", path);
  return ok;
}

// cache.bin: this build's, or (7b3) one saved before the 10-day forecast, widened (its five days, the rest absent until
// the next update). Anything else is ignored, as readBlob() does.
bool readCache(Cache& out) {
  HalFile file;
  if (!Storage.exists(kCachePath) || !Storage.openFileForRead("COSMOS", kCachePath, file)) return false;
  blob::Header h{};
  bool ok = file.read(&h, sizeof(h)) == static_cast<int>(sizeof(h));
  bool fiveDays = false;
  if (ok && blob::accepts(h, Blob::Cache, kCacheVersion, sizeof(Cache))) {
    ok = file.read(&out, sizeof(Cache)) == static_cast<int>(sizeof(Cache));
  } else if (ok && blob::accepts(h, Blob::Cache, blob::kCacheVersionFiveDays, sizeof(CacheFiveDays))) {
    fiveDays = true;
    CacheFiveDays* old = psramNew<CacheFiveDays>();
    ok = old && file.read(old, sizeof(CacheFiveDays)) == static_cast<int>(sizeof(CacheFiveDays));
    if (ok) cache::fromFiveDays(*old, out);
    if (old) {
      old->~CacheFiveDays();
      free(old);
    }
  } else {
    ok = false;
  }
  file.close();
  if (!ok) {
    LOG_INF("COSMOS", "%s: not this build's format, ignored", kCachePath);
  } else if (fiveDays) {
    LOG_INF("COSMOS", "%s: saved before the 10-day forecast: read, five days until the next update", kCachePath);
  }
  return ok;
}

// Written beside the file and moved over it, so a failed write never leaves half a file.
bool writeFileAtomic(const char* dir, const char* path, const void* head, const size_t headSize, const void* data,
                     const size_t size) {
  Storage.ensureDirectoryExists(dir);
  char tmp[64];
  snprintf(tmp, sizeof(tmp), "%s.tmp", path);
  HalFile file;
  if (!Storage.openFileForWrite("COSMOS", tmp, file)) return false;
  bool ok = true;
  if (head && headSize) ok = file.write(head, headSize) == headSize;
  ok = ok && file.write(data, size) == size;
  ok = file.close() && ok;
  if (!ok || !Storage.replaceFile(tmp, path)) {
    Storage.remove(tmp);
    LOG_ERR("COSMOS", "Could not write %s", path);
    return false;
  }
  return true;
}

bool writeBlob(const char* path, const Blob kind, const uint16_t version, const void* data, const size_t size) {
  const blob::Header h = blob::head(kind, version, size);
  return writeFileAtomic(kDir, path, &h, sizeof(h), data, size);
}

void wipe(std::string& s) {
  std::fill(s.begin(), s.end(), '\0');
  s.clear();
}

bool readKey(char* out, const size_t cap) {
  out[0] = '\0';
  if (!Storage.exists(kKeyPath)) return false;
  std::string text;
  const bool read = Storage.readFileToString("COSMOS", kKeyPath, kKeyFileMax, text);
  const bool ok = read && text::keyFromFile(text.data(), text.size(), out, cap);
  wipe(text);
  return ok;
}

int32_t daysFromCivil(const int year, const int month, const int day) {
  const int y = year - (month <= 2 ? 1 : 0);
  const int era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = static_cast<unsigned>(y - era * 400);
  const unsigned doy = static_cast<unsigned>((153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1);
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + static_cast<int32_t>(doe) - 719468;
}

void copyWords(char* out, const size_t cap, const char* words) { snprintf(out, cap, "%s", words ? words : ""); }

}  // namespace

// --- store -----------------------------------------------------------------------------------------------------

namespace store {

int64_t nowUtc() { return trustedtime::trustedNow(); }

int32_t localDay(const int64_t now) {
  if (now <= 0) return 0;
  struct tm t{};
  if (halClock.isAvailable() && halClock.localTime(t) && t.tm_year + 1900 >= 2025) {
    return daysFromCivil(t.tm_year + 1900, t.tm_mon + 1, t.tm_mday);
  }
  int32_t offset = 0;
  if (g_loaded.load()) {
    std::lock_guard<std::mutex> lock(g_lock);
    offset = g_state->cache.utcOffset;
  }
  return text::dayNumber(now + offset);
}

Settings settings() {
  load();
  std::lock_guard<std::mutex> lock(g_lock);
  return g_state ? g_state->settings : Settings{};
}

void forFetch(Settings& s, Cache& c, ReadingCache& r, bool& key) {
  load();
  std::lock_guard<std::mutex> lock(g_lock);
  if (!g_state) return;
  s = g_state->settings;
  c = g_state->cache;
  r = g_state->reading;
  key = g_state->haveKey;
}

bool saveSettings(const Settings& s) {
  load();
  if (!g_state) return false;
  // Two stops with every field at its longest come to about 2.4 KB: the text is built in PSRAM, not on the stack.
  char* text = static_cast<char*>(heap_caps_malloc(kSettingsMax, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (!text) text = static_cast<char*>(malloc(kSettingsMax));
  const size_t n = text ? text::formatSettings(s, text, kSettingsMax) : 0;
  const bool ok = n > 0 && writeFileAtomic(kDir, kSettingsPath, nullptr, 0, text, n);
  free(text);
  {
    std::lock_guard<std::mutex> lock(g_lock);
    g_state->settings = s;
  }
  bump();
  return ok;
}

bool loadKey(char* out, const size_t cap) { return readKey(out, cap); }

bool saveKey(const char* typed) {
  char key[160];
  if (!text::cleanKey(typed, key, sizeof(key) - 1)) return false;
  const size_t n = strlen(key);
  key[n] = '\n';
  const bool ok = writeFileAtomic(kKeyDir, kKeyPath, nullptr, 0, key, n + 1);
  memset(key, 0, sizeof(key));
  if (ok && g_state) {
    {
      std::lock_guard<std::mutex> lock(g_lock);
      g_state->haveKey = true;
    }
    bump();
  }
  return ok;
}

bool removeKey() {
  const bool ok = !Storage.exists(kKeyPath) || Storage.remove(kKeyPath);
  if (g_state) {
    {
      std::lock_guard<std::mutex> lock(g_lock);
      g_state->haveKey = false;
    }
    bump();
  }
  return ok;
}

void keyTail(char* out, const size_t cap) {
  if (cap == 0) return;
  out[0] = '\0';
  char key[160];
  if (readKey(key, sizeof(key))) {
    const size_t n = strlen(key);
    snprintf(out, cap, "%s", key + (n > 4 ? n - 4 : 0));
  }
  memset(key, 0, sizeof(key));
}

bool haveKey() {
  load();
  std::lock_guard<std::mutex> lock(g_lock);
  return g_state && g_state->haveKey;
}

void placeNameFor(const char* location, char* out, const size_t cap) {
  if (cap == 0) return;
  out[0] = '\0';
  if (!g_loaded.load()) return;
  std::lock_guard<std::mutex> lock(g_lock);
  const Cache& c = g_state->cache;
  if (c.hasPlace && location && strcmp(c.placeQuery, location) == 0) snprintf(out, cap, "%s", c.placeName);
}

bool placePosition(float& latitude, float& longitude) {
  if (!g_loaded.load()) return false;
  std::lock_guard<std::mutex> lock(g_lock);
  const Cache& c = g_state->cache;
  if (!c.hasPlace) return false;
  latitude = static_cast<float>(c.latitude);
  longitude = static_cast<float>(c.longitude);
  return true;
}

void setRefreshing(const bool on) {
  g_refreshing.store(on);
  bump();
}

void noteAttempt(const int64_t now) {
  g_attemptMs = millis();
  g_attempted = true;
  g_lastAttemptAt.store(now > 0 ? static_cast<uint32_t>(now) : 0);
  if (!g_state) return;
  Cache* c = psramNew<Cache>();
  if (!c) return;
  {
    std::lock_guard<std::mutex> lock(g_lock);
    g_state->cache.attemptAt = now;
    *c = g_state->cache;
  }
  writeBlob(kCachePath, Blob::Cache, kCacheVersion, c, sizeof(Cache));
  c->~Cache();
  free(c);
}

bool placeZone(char* name, const size_t cap, int32_t& offsetAtFetch) {
  load();
  if (cap > 0) name[0] = '\0';
  offsetAtFetch = 0;
  if (!g_loaded.load()) return false;
  std::lock_guard<std::mutex> lock(g_lock);
  const Cache& c = g_state->cache;
  if (!c.hasPlace || !c.hasWeather) return false;
  snprintf(name, cap, "%s", g_placeZone);
  offsetAtFetch = c.utcOffset;
  return true;
}

void setPlaceZone(const char* name) {
  if (!name) name = "";
  {
    std::lock_guard<std::mutex> lock(g_lock);
    if (strcmp(g_placeZone, name) == 0) return;
    snprintf(g_placeZone, sizeof(g_placeZone), "%s", name);
  }
  writeFileAtomic(kDir, kZonePath, nullptr, 0, name, strlen(name));
}

void commit(const Cache& cache, const ReadingCache* reading, const ::cosmos::summary::Summary* summary) {
  if (!g_state) return;
  {
    std::lock_guard<std::mutex> lock(g_lock);
    g_state->cache = cache;
    if (reading && summary) {
      g_state->reading = *reading;
      g_state->summary = *summary;
      g_state->hasSummary = true;
    }
  }
  bump();
  writeBlob(kCachePath, Blob::Cache, kCacheVersion, &cache, sizeof(Cache));
  if (reading) writeBlob(kReadingPath, Blob::Reading, kReadingVersion, reading, sizeof(ReadingCache));
}

void commitReadingTries(const ReadingCache& reading) {
  if (!g_state) return;
  {
    std::lock_guard<std::mutex> lock(g_lock);
    snprintf(g_state->reading.triedDay, sizeof(g_state->reading.triedDay), "%s", reading.triedDay);
    g_state->reading.triesToday = reading.triesToday;
  }
  writeBlob(kReadingPath, Blob::Reading, kReadingVersion, &reading, sizeof(ReadingCache));
}

void setStopsFailed(const uint8_t tried, const uint8_t failed) {
  g_stopsFailed.store(static_cast<uint8_t>((g_stopsFailed.load() & ~tried) | (failed & tried)));
}

void failConfiguredStops() {
  uint8_t mask = 0;
  if (g_state) {
    std::lock_guard<std::mutex> lock(g_lock);
    for (int i = 0; i < kStops; ++i) mask |= rules::wantsStop(g_state->settings, i) ? static_cast<uint8_t>(1u << i) : 0;
  }
  setStopsFailed(mask, mask);
}

void setLastResult(const uint8_t result, const int64_t at) {
  g_lastResult.store(result);
  if (at > 0) g_lastAttemptAt.store(static_cast<uint32_t>(at));
  bump();
}

}  // namespace store

#ifdef SIMULATOR
namespace {
// Simulator only, for screenshots without a network: CF_PREVIEW_COSMOS=<folder> loads a saved Open-Meteo answer
// (open-meteo-forecast.json and, when there, open-meteo-air.json: test/cosmos/live has both) through the same
// parsers a refresh uses, as if it had just been fetched for the place CF_PREVIEW_PLACE names (default "New York",
// at Times Square); CF_PREVIEW_LATLON="40.7580,-73.9855" says where that is, for the transit systems and stations
// listed as near it. CF_PREVIEW_AT=<UTC seconds> is when it counts as fetched (default: now). CF_PREVIEW_READING=<file>
// loads a saved FreeAstroAPI daily answer
// (test/cosmos/freeastro-daily-sample.json) as today's personal reading (for made-up birth details, 14 March 1985
// 12:00, New York, when the card has none). Each stop set up on the card gets its
// arrivals from the folder too, through the readers a refresh uses: from <system key>.rt (lirr.rt, mbta.rt), or, as
// before 5m, a London stop from tfl-<stop id>.json and a subway stop from its line group's feed (mta-gtfs-ace.pb
// for the A, C and E), fetched when the answer's own clock says.
// CF_PREVIEW_STOPS_AT=<UTC seconds> moves each answer in time so that its own clock reads that moment (two answers
// saved at different times, both current in one shot); an answer that carries no clock is moved from
// CF_PREVIEW_STOPS_FETCHED=<UTC seconds>, when it was saved. Nothing is written to the card, unless
// CF_PREVIEW_SAVE=1: then the settings, cache.bin, reading.bin and a stand-in key are saved as a refresh would save
// them, so that a second run without the preview variables starts from the card as the device does after its
// restart.
bool hostFile(const std::string& path, std::string& out) {
  FILE* f = fopen(path.c_str(), "rb");
  if (!f) return false;
  char buf[4096];
  size_t n;
  out.clear();
  while ((n = fread(buf, 1, sizeof(buf), f)) > 0) out.append(buf, n);
  fclose(f);
  return true;
}

void shiftArrivals(::cosmos::transit::Arrivals& a, const int64_t by) {
  for (int i = 0; i < a.count; ++i) a.times[i] += by;
  if (a.serverTime > 0) a.serverTime += by;
}

// A stop's arrivals from a saved answer in `dir`, as CosmosFetch.cpp's fetchStop() takes them from the network.
void previewStop(State& s, const int index, const std::string& dir) {
  namespace tr_ = ::cosmos::transit;
  const Stop& stop = s.settings.stops[index];
  if (!rules::wantsStop(s.settings, index)) return;
  tr_::Arrivals arrivals;
  tr_::Arrivals opposite;
  tr_::Tally tally;
  std::string body;
  const tr_::SystemInfo* info = tr_::findSystem(stop.system);
  if (!info) return;
  // The saved answer: <system key>.rt; or, as before 5m, tfl-<stop id>.json and mta-gtfs<line group>.pb.
  if (!hostFile(dir + "/" + info->key + ".rt", body)) {
    const std::string old = info->reader == tr_::Reader::Tfl ? dir + "/tfl-" + stop.id + ".json"
                                                             : dir + "/mta-gtfs" + stop.feed + ".pb";
    if (!hostFile(old, body)) return;
  }
  {
    const tr_::StopSpec spec = stop.spec();
    std::vector<char> memory(tr_::readerBytes(info->reader));
    tr_::StopReader* reader = tr_::makeReader(*info, spec, memory.data());
    if (!reader) return;
    reader->feed(reinterpret_cast<const uint8_t*>(body.data()), body.size());
    reader->finish();
    const bool bad = reader->hasError();
    arrivals = reader->result();
    opposite = reader->other();
    tally = reader->tally();
    tr_::destroyReader(reader);
    if (bad) return;
  }
  if (const char* at = getenv("CF_PREVIEW_STOPS_AT")) {
    // An answer with no clock of its own (MBTA, SEPTA) is moved from when it was saved: CF_PREVIEW_STOPS_FETCHED.
    const char* saved = getenv("CF_PREVIEW_STOPS_FETCHED");
    const int64_t from = arrivals.serverTime > 0 ? arrivals.serverTime : saved ? atoll(saved) : 0;
    const int64_t by = from > 0 ? atoll(at) - from : 0;
    shiftArrivals(arrivals, by);
    shiftArrivals(opposite, by);
  }
  char why[160];
  tr_::describe(tally, why, sizeof(why));
  if (arrivals.count == 0) {
    LOG_INF("COSMOS", "Stop %d (%s): no arrivals for line \"%s\", platform \"%s\": %s", index + 1, stop.id, stop.line,
            stop.direction, why);
  } else {
    LOG_INF("COSMOS", "Stop %d (%s): %u arrivals, %u the other way; %s", index + 1, stop.id,
            static_cast<unsigned>(arrivals.count), static_cast<unsigned>(opposite.count), why);
  }
  Cache& c = s.cache;
  c.arrivals[index] = arrivals;
  c.opposite[index] = opposite;
  text::stopKey(stop, c.stopFor[index], sizeof(c.stopFor[index]));
  c.hasStop[index] = true;
  c.stopAt[index] = arrivals.serverTime > 0 ? arrivals.serverTime : getenv("CF_PREVIEW_STOPS_AT") ? atoll(getenv("CF_PREVIEW_STOPS_AT")) : 0;
}

void previewData(State& s) {
  std::string body;
  const char* readingFile = getenv("CF_PREVIEW_READING");
  if (readingFile && *readingFile && hostFile(readingFile, body)) {
    auto* parser = new ::cosmos::horoscope::Parser();
    parser->feed(body.data(), body.size());
    if (!parser->hasError() && parser->result().valid()) {
      if (!s.settings.birth.complete()) {
        s.settings.birth.year = 1985;
        s.settings.birth.month = 3;
        s.settings.birth.day = 14;
        s.settings.birth.hour = 12;
        s.settings.birth.minute = 0;
        snprintf(s.settings.birth.city, sizeof(s.settings.birth.city), "New York");
      }
      s.reading.reading = parser->result();
      text::isoDate(store::localDay(store::nowUtc()), s.reading.reading.date, sizeof(s.reading.reading.date));
      text::birthKey(s.settings.birth, s.reading.birthFor, sizeof(s.reading.birthFor));
      s.reading.fetchedAt = store::nowUtc();
      ::cosmos::summary::summarize(s.reading.reading, s.summary);
      s.hasSummary = true;
      s.haveKey = true;
    }
    delete parser;
  }
  const char* dir = getenv("CF_PREVIEW_COSMOS");
  if (!dir || !*dir) return;
  for (int i = 0; i < kStops; ++i) previewStop(s, i, dir);
  if (!hostFile(std::string(dir) + "/open-meteo-forecast.json", body)) {
    LOG_ERR("COSMOS", "CF_PREVIEW_COSMOS: no open-meteo-forecast.json in that folder");
    return;
  }
  auto* parser = new ::cosmos::weather::ForecastParser();
  parser->feed(body.data(), body.size());
  if (!parser->hasError() && parser->result().valid) {
    const char* place = getenv("CF_PREVIEW_PLACE");
    const bool defaultPlace = !place || !*place;
    if (defaultPlace) place = "New York";
    Cache& c = s.cache;
    if (!s.settings.location[0]) snprintf(s.settings.location, sizeof(s.settings.location), "%s", place);
    snprintf(c.placeQuery, sizeof(c.placeQuery), "%s", s.settings.location);
    snprintf(c.placeName, sizeof(c.placeName), "%s", place);
    c.hasPlace = true;
    // Where the place is, for what is listed as near it: CF_PREVIEW_LATLON="40.7580,-73.9855".
    if (defaultPlace) {
      c.latitude = 40.7580;
      c.longitude = -73.9855;
    }
    if (const char* at = getenv("CF_PREVIEW_LATLON")) {
      double lat = 0;
      double lon = 0;
      if (sscanf(at, "%lf,%lf", &lat, &lon) == 2) {
        c.latitude = lat;
        c.longitude = lon;
      }
    }
    c.forecast = parser->result();
    int32_t offset = 0;
    c.utcOffset = parser->utcOffsetSeconds(offset) ? offset : 0;
    snprintf(g_placeZone, sizeof(g_placeZone), "%s", parser->zoneName());
    c.weatherUnits = s.settings.units;
    c.hasWeather = true;
    c.weatherAt = store::nowUtc();
    if (const char* at = getenv("CF_PREVIEW_AT")) c.weatherAt = atoll(at);
    if (hostFile(std::string(dir) + "/open-meteo-air.json", body)) {
      ::cosmos::weather::AirParser air;
      air.feed(body.data(), body.size());
      if (!air.hasError() && air.result().valid) {
        c.air = air.result();
        c.hasAir = true;
        c.airAt = c.weatherAt;
      }
    }
  }
  delete parser;
}

void previewSave(const State& s) {
  const char* save = getenv("CF_PREVIEW_SAVE");
  if (!save || !*save || *save == '0') return;
  std::string text(kSettingsMax, '\0');
  const size_t n = text::formatSettings(s.settings, text.data(), text.size());
  if (n > 0) writeFileAtomic(kDir, kSettingsPath, nullptr, 0, text.data(), n);
  writeBlob(kCachePath, Blob::Cache, kCacheVersion, &s.cache, sizeof(Cache));
  if (s.hasSummary) {
    writeBlob(kReadingPath, Blob::Reading, kReadingVersion, &s.reading, sizeof(ReadingCache));
    if (!Storage.exists(kKeyPath)) writeFileAtomic(kKeyDir, kKeyPath, nullptr, 0, "sim-preview-key\n", 16);
  }
  LOG_INF("COSMOS", "CF_PREVIEW_SAVE: the preview data is on the card");
}
}  // namespace
#endif

// --- CosmosData.h ----------------------------------------------------------------------------------------------

void load() {
  if (g_loaded.load()) return;
  if (!g_state) g_state = psramNew<State>();
  if (!g_sky) g_sky = psramNew<eph::SkyCache>();
  if (!g_state || !g_sky) {
    LOG_ERR("COSMOS", "No memory for the Cosmos data");
    return;
  }
  // Nothing reads g_state until g_loaded is set. (Reset in place: a State is 12 KB, too big for a temporary.)
  g_state->~State();
  new (g_state) State();
  State& s = *g_state;
  std::string text;
  if (Storage.exists(kSettingsPath) && Storage.readFileToString("COSMOS", kSettingsPath, kSettingsMax, text)) {
    text::parseSettings(text.data(), text.size(), s.settings);
  }
  readCache(s.cache);
  g_placeZone[0] = '\0';
  if (Storage.exists(kZonePath) && Storage.readFileToString("COSMOS", kZonePath, sizeof(g_placeZone) - 1, text)) {
    size_t n = 0;
    while (n < text.size() && n < sizeof(g_placeZone) - 1 && static_cast<unsigned char>(text[n]) > ' ') ++n;
    memcpy(g_placeZone, text.data(), n);
    g_placeZone[n] = '\0';
  }
  snapshot::adoptReading(s, readBlob(kReadingPath, Blob::Reading, kReadingVersion, &s.reading, sizeof(ReadingCache)));
  if (!readBlob(kSkyPath, Blob::Sky, kSkyVersion, g_sky, sizeof(eph::SkyCache))) *g_sky = eph::SkyCache{};
  char key[160];
  s.haveKey = readKey(key, sizeof(key));
  memset(key, 0, sizeof(key));
#ifdef SIMULATOR
  previewData(s);
  previewSave(s);
  // CF_PREVIEW_STOP_FAILED=<1, 2 or 3>: the last fetch did not bring the first stop, the second, or both.
  if (const char* failed = getenv("CF_PREVIEW_STOP_FAILED")) g_stopsFailed.store(static_cast<uint8_t>(atoi(failed) & 3));
#endif
  s.loaded = true;
  g_loaded.store(true);
  // A refresh whose Wi-Fi session ended with its restart (CosmosRestart.h): its result, for the tiles.
  RefreshResult kept = RefreshResult::Ok;
  int64_t keptAt = 0;
  uint8_t keptStops = 0;
  if (takeResultKeptAcrossRestart(kept, keptAt, keptStops)) {
    g_stopsFailed.store(keptStops);
    g_lastResult.store(static_cast<uint8_t>(kept));
    if (keptAt > 0) g_lastAttemptAt.store(static_cast<uint32_t>(keptAt));
  }
  bump();
  LOG_INF("COSMOS", "Loaded: location %s, stops %d/%d, birth details %s, reading %s",
          s.settings.location[0] ? "set" : "none", s.settings.stops[0].configured(), s.settings.stops[1].configured(),
          s.settings.birth.complete() ? "set" : "none", s.haveKey ? "key saved" : "no key");
  logReading("at load");
}

void logReading(const char* when) {
  if (!g_loaded.load()) return;
  const int32_t day = store::localDay(store::nowUtc());
  char today[11] = "no clock";
  if (day > 0) text::isoDate(day, today, sizeof(today));
  char saved[11];
  ReadingState state;
  {
    std::lock_guard<std::mutex> lock(g_lock);
    state = snapshot::readingState(*g_state, day);
    snprintf(saved, sizeof(saved), "%s", g_state->reading.reading.date);
  }
  LOG_INF("COSMOS", "Reading %s: %s (saved for %s, today %s)", when, readingStateName(state), saved[0] ? saved : "none",
          today);
}

ReadingState readingState() {
  if (!g_loaded.load()) return ReadingState::NotFetched;
  const int32_t day = store::localDay(store::nowUtc());
  std::lock_guard<std::mutex> lock(g_lock);
  return snapshot::readingState(*g_state, day);
}

const char* readingStateName(const ReadingState state) {
  switch (state) {
    case ReadingState::Shown:
      return "shown";
    case ReadingState::NoKey:
      return "no key";
    case ReadingState::NoBirth:
      return "birth details not set";
    case ReadingState::NotFetched:
      return "none saved";
    case ReadingState::OtherBirth:
      return "saved for other birth details";
    case ReadingState::OtherDay:
      return "saved for another day";
  }
  return "";
}

bool updateLocal() {
  load();
  if (!g_loaded.load()) return false;
  const int64_t now = store::nowUtc();
  if (now <= 0) return false;
  const int32_t day = store::localDay(now);
  LocalSky local;
  {
    std::lock_guard<std::mutex> lock(g_lock);
    local = g_state->local;
  }
  bool skyChanged = false;
  const unsigned long started = millis();
  const bool changed = snapshot::computeLocal(local, *g_sky, now, day, skyChanged);
  if (skyChanged) {
    LOG_INF("COSMOS", "Sky stations brought up to date in %lu ms", millis() - started);
    writeBlob(kSkyPath, Blob::Sky, kSkyVersion, g_sky, sizeof(eph::SkyCache));
  }
  if (!changed) return false;
  {
    std::lock_guard<std::mutex> lock(g_lock);
    g_state->local = local;
  }
  bump();
  return true;
}

bool weather(Weather& out) {
  out = Weather{};
  if (!g_loaded.load()) return false;
  bool ok;
  {
    std::lock_guard<std::mutex> lock(g_lock);
    ok = snapshot::makeWeather(*g_state, SETTINGS.clockFormat == 1, out);
  }
  if (ok) copyWords(out.words, sizeof(out.words), conditionWords(out.condition));
  return ok;
}

bool sun(Sun& out) {
  out = Sun{};
  if (!g_loaded.load()) return false;
  std::lock_guard<std::mutex> lock(g_lock);
  return snapshot::makeSun(*g_state, out);
}

bool air(Air& out) {
  out = Air{};
  if (!g_loaded.load()) return false;
  bool ok;
  {
    std::lock_guard<std::mutex> lock(g_lock);
    ok = snapshot::makeAir(*g_state, out);
  }
  if (ok && out.aqi >= 0) copyWords(out.bandWords, sizeof(out.bandWords), aqiBandName(out.band));
  return ok;
}

bool moon(Moon& out) {
  out = Moon{};
  if (!g_loaded.load()) return false;
  bool ok;
  {
    std::lock_guard<std::mutex> lock(g_lock);
    ok = snapshot::makeMoon(*g_state, out);
  }
  if (ok) copyWords(out.name, sizeof(out.name), phaseName(out.phase));
  return ok;
}

bool sky(Sky& out) {
  out = Sky{};
  if (!g_loaded.load()) return false;
  std::lock_guard<std::mutex> lock(g_lock);
  return snapshot::makeSky(*g_state, out);
}

bool arrivals(const int stop, Arrivals& out) {
  out = Arrivals{};
  if (!g_loaded.load()) return false;
  std::lock_guard<std::mutex> lock(g_lock);
  return snapshot::makeArrivals(*g_state, stop, out);
}

bool stop(const int stop, Arrivals& out) {
  out = Arrivals{};
  if (!g_loaded.load()) return false;
  std::lock_guard<std::mutex> lock(g_lock);
  return snapshot::makeStop(*g_state, stop, out);
}

bool stopFailed(const int stop) { return stop >= 0 && stop < kStops && (g_stopsFailed.load() & (1u << stop)) != 0; }
uint8_t stopsFailed() { return g_stopsFailed.load(); }

namespace {
// The summary in the UI language: written again when the language is not the one it was written in (a language
// without the summary's phrases reads in English as a whole, theme word included). Under g_lock.
void summaryInUiLanguage(State& s) {
  if (!s.hasSummary) return;
  const auto* lang = ::cosmos::summary::langFor(LANGUAGE_CODES[static_cast<size_t>(I18N.getLanguage())]);
  if (s.summary.lang == lang) return;
  char theme[sizeof(s.reading.reading.theme)];
  const char* said = nullptr;
  if (lang != ::cosmos::summary::english()) {
    vocab::word(s.reading.reading.theme[0] ? s.reading.reading.theme : "balance", theme, sizeof(theme));
    said = theme;
  }
  ::cosmos::summary::summarize(s.reading.reading, s.summary, lang, said);
}
}  // namespace

bool reading(Reading& out) {
  out = Reading{};
  if (!g_loaded.load()) return false;
  // The local day for "is it today's": the clock is read outside the lock (localDay() takes it itself).
  const int32_t day = store::localDay(store::nowUtc());
  std::lock_guard<std::mutex> lock(g_lock);
  summaryInUiLanguage(*g_state);
  if (!snapshot::makeReading(*g_state, day, out)) return false;
  // The theme and keywords in the UI language where they are words the service is known to send (CosmosVocab.h).
  vocab::word(out.theme, out.theme, sizeof(out.theme));
  for (auto& keyword : out.keywords) vocab::word(keyword, keyword, sizeof(keyword));
  return true;
}

bool configured(const Kind kind) {
  if (!g_loaded.load()) return false;
  std::lock_guard<std::mutex> lock(g_lock);
  return snapshot::configured(*g_state, kind);
}

bool stopConfigured(const int stop) {
  if (!g_loaded.load()) return false;
  std::lock_guard<std::mutex> lock(g_lock);
  return rules::wantsStop(g_state->settings, stop);
}

uint32_t fetchedAt(const Kind kind) {
  if (!g_loaded.load()) return 0;
  std::lock_guard<std::mutex> lock(g_lock);
  return snapshot::fetchedAt(*g_state, kind);
}

bool refreshDue() {
  load();
  if (!g_loaded.load() || g_refreshing.load()) return false;
  rules::Clock clock;
  clock.nowUtc = store::nowUtc();
  clock.localDay = store::localDay(clock.nowUtc);
  clock.attemptedThisBoot = g_attempted;
  clock.msSinceAttempt = g_attempted ? static_cast<uint32_t>(millis() - g_attemptMs) : 0;
  std::lock_guard<std::mutex> lock(g_lock);
  return rules::refreshDue(g_state->settings, g_state->cache, g_state->reading, g_state->haveKey, clock);
}

bool refreshing() { return g_refreshing.load(); }
RefreshResult lastResult() { return static_cast<RefreshResult>(g_lastResult.load()); }
uint32_t lastAttemptAt() { return g_lastAttemptAt.load(); }
uint32_t version() { return g_version.load(); }

// --- words -----------------------------------------------------------------------------------------------------

const char* conditionWords(const Condition c) {
  static const StrId kIds[] = {
      StrId::STR_COSMOS_SKY_UNKNOWN,      StrId::STR_COSMOS_SKY_CLEAR,      StrId::STR_COSMOS_SKY_MOSTLY_CLEAR,
      StrId::STR_COSMOS_SKY_PARTLY_CLOUDY, StrId::STR_COSMOS_SKY_CLOUDY,    StrId::STR_COSMOS_SKY_FOG,
      StrId::STR_COSMOS_SKY_DRIZZLE,      StrId::STR_COSMOS_SKY_RAIN,       StrId::STR_COSMOS_SKY_HEAVY_RAIN,
      StrId::STR_COSMOS_SKY_FREEZING_RAIN, StrId::STR_COSMOS_SKY_SNOW,      StrId::STR_COSMOS_SKY_SHOWERS,
      StrId::STR_COSMOS_SKY_SNOW_SHOWERS, StrId::STR_COSMOS_SKY_THUNDER,
  };
  const size_t i = static_cast<size_t>(c);
  return I18N.get(i < sizeof(kIds) / sizeof(kIds[0]) ? kIds[i] : kIds[0]);
}

const char* phaseName(const MoonPhase p) {
  static const StrId kIds[] = {
      StrId::STR_COSMOS_MOON_NEW,          StrId::STR_COSMOS_MOON_WAXING_CRESCENT, StrId::STR_COSMOS_MOON_FIRST_QUARTER,
      StrId::STR_COSMOS_MOON_WAXING_GIBBOUS, StrId::STR_COSMOS_MOON_FULL,          StrId::STR_COSMOS_MOON_WANING_GIBBOUS,
      StrId::STR_COSMOS_MOON_LAST_QUARTER, StrId::STR_COSMOS_MOON_WANING_CRESCENT,
  };
  const size_t i = static_cast<size_t>(p);
  return I18N.get(i < sizeof(kIds) / sizeof(kIds[0]) ? kIds[i] : kIds[0]);
}

const char* signName(const int sign) {
  static const StrId kIds[12] = {
      StrId::STR_COSMOS_SIGN_ARIES,     StrId::STR_COSMOS_SIGN_TAURUS,   StrId::STR_COSMOS_SIGN_GEMINI,
      StrId::STR_COSMOS_SIGN_CANCER,    StrId::STR_COSMOS_SIGN_LEO,      StrId::STR_COSMOS_SIGN_VIRGO,
      StrId::STR_COSMOS_SIGN_LIBRA,     StrId::STR_COSMOS_SIGN_SCORPIO,  StrId::STR_COSMOS_SIGN_SAGITTARIUS,
      StrId::STR_COSMOS_SIGN_CAPRICORN, StrId::STR_COSMOS_SIGN_AQUARIUS, StrId::STR_COSMOS_SIGN_PISCES,
  };
  return sign >= 0 && sign < 12 ? I18N.get(kIds[sign]) : "";
}

const char* planetName(const int planet) {
  static const StrId kIds[8] = {
      StrId::STR_COSMOS_PLANET_MERCURY, StrId::STR_COSMOS_PLANET_VENUS,  StrId::STR_COSMOS_PLANET_MARS,
      StrId::STR_COSMOS_PLANET_JUPITER, StrId::STR_COSMOS_PLANET_SATURN, StrId::STR_COSMOS_PLANET_URANUS,
      StrId::STR_COSMOS_PLANET_NEPTUNE, StrId::STR_COSMOS_PLANET_PLUTO,
  };
  return planet >= 0 && planet < 8 ? I18N.get(kIds[planet]) : "";
}

const char* aqiBandName(const int band) {
  static const StrId kIds[6] = {
      StrId::STR_COSMOS_AQI_GOOD,      StrId::STR_COSMOS_AQI_MODERATE,       StrId::STR_COSMOS_AQI_SENSITIVE,
      StrId::STR_COSMOS_AQI_UNHEALTHY, StrId::STR_COSMOS_AQI_VERY_UNHEALTHY, StrId::STR_COSMOS_AQI_HAZARDOUS,
  };
  return band >= 0 && band < 6 ? I18N.get(kIds[band]) : "";
}

const char* resultText(const RefreshResult r) {
  switch (r) {
    case RefreshResult::Ok:
      return "";
    case RefreshResult::Partial:
      return tr(STR_COSMOS_RESULT_PARTIAL);
    case RefreshResult::Failed:
      return tr(STR_COSMOS_RESULT_FAILED);
    case RefreshResult::NothingToFetch:
      return tr(STR_COSMOS_RESULT_NOTHING);
    case RefreshResult::NoSavedNetwork:
      return tr(STR_COSMOS_RESULT_NO_NETWORK);
    case RefreshResult::NoWifi:
      return tr(STR_COSMOS_RESULT_NO_WIFI);
    case RefreshResult::EarbudsInUse:
    case RefreshResult::WifiBusy:
    case RefreshResult::LowMemory:
      return tr(STR_COSMOS_RESULT_FAILED);
    case RefreshResult::Cancelled:
      return tr(STR_COSMOS_RESULT_CANCELLED);
    case RefreshResult::Busy:
      return tr(STR_COSMOS_RESULT_BUSY);
  }
  return "";
}

}  // namespace cf::cosmos

#endif  // CROSSFADE_AUDIO
