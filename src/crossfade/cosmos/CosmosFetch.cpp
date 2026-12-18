// refresh(): the Cosmos data's network side. In place, on the calling (main) task, as the Podcasts app's update
// does, not WriteInk's restart into a fetch mode: the Picco has PSRAM for the parsers and the internal heap left
// once the earbud link is down is what the Podcasts app's TLS transfers already run in (see the report on the
// cosmos-data branch). Each request streams into its parser; nothing holds a whole response.

#include "CosmosData.h"

#if CROSSFADE_AUDIO

#include <Arduino.h>
#include <CosmosHoroscope.h>
#include <CosmosSummary.h>
#include <CosmosTransit.h>
#include <CosmosWeather.h>
#include <Logging.h>
#include <TransitReaders.h>
#include <TransitSystems.h>
#include <SecureHttpClient.h>
#include <TrustedTime.h>
#include <WiFi.h>
#include <esp_heap_caps.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <new>
#include <string>
#include <utility>
#include <vector>

#include "CosmosRestart.h"
#include "crossfade/about/CfVersion.h"
#include "network/NetSession.h"
#include "crossfade/calendar/CalendarData.h"
#include "crossfade/calendar/CalendarPages.h"
#include "network/NetPlan.h"
#include "CosmosRules.h"
#include "CosmosStations.h"
#include "CosmosStore.h"
#include "CosmosText.h"
#include "network/HttpDownloader.h"
#include "network/WifiPowerSaveGuard.h"
#include "radio/RadioTypes.h"
#if CF_RADIO
#include "radio/CardDownload.h"
#include "radio/RadioHandoff.h"
#endif

namespace cf::cosmos {

namespace {

namespace wx = ::cosmos::weather;
namespace tr_ = ::cosmos::transit;
namespace hs = ::cosmos::horoscope;

constexpr uint32_t kRequestTimeoutMs = 20000;
constexpr unsigned long kRefreshLimitMs = 120000;  // the whole fetch (the session joins Wi-Fi before it)
// Larger than any expected answer; a body over this is refused, not truncated.
constexpr size_t kJsonMaxBytes = 96 * 1024;
constexpr size_t kReadingMaxBytes = 64 * 1024;  // FreeAstroAPI's daily reading is about 24 KB

template <typename T, typename... Args>
T* psramNew(Args&&... args) {
  void* p = heap_caps_malloc(sizeof(T), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!p) p = malloc(sizeof(T));
  return p ? new (p) T(std::forward<Args>(args)...) : nullptr;
}

template <typename T>
void psramDelete(T* p) {
  if (!p) return;
  p->~T();
  free(p);
}

// "api.open-meteo.com" from a URL, for the log (the query names the place, so it is left out, as is any user name
// and password written into the address).
void hostOf(const char* url, char* out, const size_t cap) {
  const char* p = strstr(url, "://");
  p = p ? p + 3 : url;
  size_t end = 0;
  while (p[end] && p[end] != '/' && p[end] != '?' && p[end] != '#') end++;
  for (size_t i = end; i > 0; i--) {
    if (p[i - 1] == '@') {
      p += i;
      end -= i;
      break;
    }
  }
  const size_t n = end < cap ? end : cap - 1;
  memcpy(out, p, n);
  out[n] = '\0';
}

bool tlsMemoryOk() {
  return heap_caps_get_free_size(MALLOC_CAP_INTERNAL) >= HttpDownloader::MIN_TLS_FREE_HEAP &&
         heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) >= HttpDownloader::MIN_TLS_MAX_ALLOC;
}

#if CF_RADIO
// 7a-23: the requests go through the radio's connections (their TLS memory in PSRAM, RadioDevice.cpp) on the radio's
// Wi-Fi session beside the audio (net::widgetsOnRadioWifi()), and whenever the internal RAM is short of the general
// client's floor: a refusal becomes a request. 7a-24: a request beside a station waits for its sound in hand inside
// the borrow (RadioHandoff.h updateBorrowPlan(): 12 s at most), once; it is not asked again here.
bool radioRoute() { return net::widgetsOnRadioWifi() || (radio::card::available() && !tlsMemoryOk()); }
#endif

// 7b2: the parts are the session's (network/NetPlan.h kPart*, the same bits).
static_assert(kFetchWeather == net::kPartWeather && kFetchArrivals == net::kPartStops &&
                  kFetchReading == net::kPartReading && kFetchCalendars == net::kPartCalendars &&
                  kFetchAll == net::kPartsAll,
              "CosmosData.h kFetch* and NetPlan.h kPart* are one set of bits");

// The work of one refresh, in PSRAM: copies of the settings and caches, changed in place and committed at the end.
struct Work {
  Settings settings;
  Cache cache;
  ReadingCache reading;
  ::cosmos::summary::Summary summary;
  bool haveKey = false;
};

class Fetcher {
 public:
  Fetcher(Work& work, const RefreshHooks* hooks) : w_(work), hooks_(hooks), started_(millis()) {}

  bool cancelled() const { return cancelled_; }
  bool lowMemory() const { return lowMemory_; }

  // Hooks and the overall limit: false once the caller or the limit says stop.
  bool keepGoing() {
    if (cancelled_) return false;
    if (millis() - started_ >= kRefreshLimitMs) {
      LOG_ERR("COSMOS", "Refresh over its %lu s limit", kRefreshLimitMs / 1000);
      cancelled_ = true;
    } else if (hooks_ && hooks_->keepGoing && !hooks_->keepGoing(hooks_->context)) {
      cancelled_ = true;
    }
    return !cancelled_;
  }

  void step(const Kind kind) {
    if (hooks_ && hooks_->step) hooks_->step(hooks_->context, kind);
  }

  // One request streamed into onData; true on a 2xx answer read to its end. headers: name, value pairs.
  // The key header's value is never logged (nothing here logs headers).
  template <typename OnData>
  bool request(const char* method, const char* url, const std::string& body,
               const std::vector<std::pair<const char*, const char*>>& headers, const size_t maxBytes, OnData onData) {
    if (!keepGoing()) return false;
    char host[64];
    hostOf(url, host, sizeof(host));
#if CF_RADIO
    if (radioRoute()) return viaRadio(method, url, host, body, headers, maxBytes, onData);
#endif
    if (!tlsMemoryOk()) {
      LOG_ERR("COSMOS", "%s: not enough internal RAM for TLS (free %u, largest %u)", host,
              static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
              static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)));
      lowMemory_ = true;
      return false;
    }
    WifiPowerSaveGuard psGuard;
    freeink::SecureHttpClient http;
    if (!http.begin(url)) return false;
    // As every other request in the firmware: the wolfSSL transport has no CA bundle (SecureHttpClient.h).
    http.setInsecure();
    http.setTimeout(kRequestTimeoutMs);
    http.setUserAgent(cf::about::userAgent());  // "CrossFade/1.0.0" (6q: was CrossPoint's)
    const bool post = strcmp(method, "POST") == 0;
    // A POST carries the key: never redirected (WriteInk's rule). A GET may follow a few hops.
    http.setFollowRedirects(post ? 0 : 3);
    for (const auto& h : headers) http.addHeader(h.first, h.second);
    size_t bytes = 0;
    bool tooBig = false;
    bool stopped = false;
    const auto sink = [&](const uint8_t* data, const size_t len) {
      const int st = http.getStatus();
      if (st < 200 || st >= 300) return true;  // an error body: drain it
      bytes += len;
      if (bytes > maxBytes) {
        tooBig = true;
        return false;
      }
      if (!onData(data, len) || !keepGoing()) {
        stopped = true;
        return false;
      }
      return true;
    };
    // 7b2: asked as the client waits and reads: the hooks too (they read Back and Home), at most every 50 ms.
    unsigned long askedAt = 0;
    const auto shouldAbort = [this, &askedAt] {
      if (cancelled_) return true;
      const unsigned long now = millis();
      if (askedAt != 0 && now - askedAt < 50) return false;
      askedAt = now ? now : 1;
      return !keepGoing();
    };
    const unsigned long t0 = millis();
    const int status =
        http.sendRequest(method, reinterpret_cast<const uint8_t*>(body.data()), body.size(), sink, shouldAbort);
    const bool complete = http.responseComplete();
    LOG_INF("COSMOS", "%s %s: HTTP %d, %u bytes in %lu ms%s%s", method, host, status, static_cast<unsigned>(bytes),
            millis() - t0, tooBig ? ", too big" : "", stopped && !tooBig ? ", stopped" : "");
    return status >= 200 && status < 300 && complete && !tooBig && !stopped;
  }

#if CF_RADIO
  // 7a-23: request() on the radio's connections (radio/CardDownload.h fetch()): the same headers and body, the answer
  // streamed into onData as it comes. A POST (it carries the key) is never redirected; nothing of the headers is
  // logged, and the key's copy is wiped after.
  template <typename OnData>
  bool viaRadio(const char* method, const char* url, const char* host, const std::string& body,
                const std::vector<std::pair<const char*, const char*>>& headers, const size_t maxBytes, OnData& onData) {
    char extra[400];
    size_t n = 0;
    bool fits = true;
    for (const auto& h : headers) {
      const int w = snprintf(extra + n, sizeof(extra) - n, "%s: %s\r\n", h.first, h.second);
      if (w < 0 || static_cast<size_t>(w) >= sizeof(extra) - n) {
        fits = false;
        break;
      }
      n += static_cast<size_t>(w);
    }
    extra[n] = '\0';
    struct Sink {
      Fetcher* self;
      OnData* onData;
      bool stopped = false;
    } sink{this, &onData};
    radio::card::Fetch f;
    f.url = url;
    f.maxBytes = maxBytes;
    f.ctx = &sink;
    f.cancel = [](void* ctx) { return !static_cast<Sink*>(ctx)->self->keepGoing(); };
    f.body = [](void* ctx, const uint8_t* p, const size_t len) {
      Sink& k = *static_cast<Sink*>(ctx);
      if (!(*k.onData)(p, len) || !k.self->keepGoing()) {
        k.stopped = true;
        return false;
      }
      return true;
    };
    f.extra = extra;
    const bool post = strcmp(method, "POST") == 0;
    f.method = post ? "POST" : nullptr;
    f.send = reinterpret_cast<const uint8_t*>(body.data());
    f.sendLen = body.size();
    const unsigned long t0 = millis();
    radio::card::Outcome o;
    if (fits) {
      o = radio::card::fetch(f);
    } else {
      snprintf(o.reason, sizeof(o.reason), "its headers do not fit");
    }
    memset(extra, 0, sizeof(extra));
    const bool ok = o.result == radio::card::Result::Done && !sink.stopped;
    LOG_INF("COSMOS", "%s %s: HTTP %d, %u bytes in %lu ms (the radio's Wi-Fi%s%s)%s", method, host, o.httpStatus,
            static_cast<unsigned>(o.bytes), millis() - t0, ok ? "" : ", ", ok ? "" : radio::card::resultName(o.result),
            o.result == radio::card::Result::TooLarge ? ", too big" : sink.stopped ? ", stopped" : "");
    if (!ok && o.reason[0] && o.result != radio::card::Result::Cancelled) LOG_ERR("COSMOS", "%s: %s", host, o.reason);
    return ok;
  }
#endif

  template <typename Parser>
  bool getJson(const char* url, Parser& parser) {
    return request("GET", url, std::string(), {{"Accept", "application/json"}}, kJsonMaxBytes,
                   [&parser](const uint8_t* data, const size_t len) {
                     parser.feed(reinterpret_cast<const char*>(data), len);
                     return !parser.hasError();
                   }) &&
           !parser.hasError();
  }

  // The place (looked up once per location), the forecast and the air. True when the forecast came.
  bool fetchWeather(bool& airOk) {
    airOk = false;
    Settings& s = w_.settings;
    Cache& c = w_.cache;
    char url[512];
    if (!c.hasPlace || strcmp(c.placeQuery, s.location) != 0) {
      if (!wx::placeUrl(s.location, url, sizeof(url))) return false;
      auto* parser = psramNew<wx::PlaceParser>();
      if (!parser) return false;
      const bool ok = getJson(url, *parser) && parser->result().valid;
      if (ok) {
        const wx::Place& p = parser->result();
        snprintf(c.placeQuery, sizeof(c.placeQuery), "%s", s.location);
        snprintf(c.placeName, sizeof(c.placeName), "%s", p.name);
        c.latitude = p.latitude;
        c.longitude = p.longitude;
        c.hasPlace = true;
        // Another place: its old weather and air are not this one's.
        c.hasWeather = false;
        c.hasAir = false;
        c.weatherAt = c.airAt = 0;
      } else {
        LOG_ERR("COSMOS", "No place found for the location set");
      }
      psramDelete(parser);
      if (!ok) return false;
    }
    bool weatherOk = false;
    if (wx::forecastUrl(c.latitude, c.longitude, s.units, url, sizeof(url))) {
      auto* parser = psramNew<wx::ForecastParser>();
      if (parser && getJson(url, *parser) && parser->result().valid) {
        c.forecast = parser->result();
        c.weatherUnits = s.units;
        int32_t offset = 0;
        c.utcOffset = parser->utcOffsetSeconds(offset) ? offset : c.utcOffset;
        // The place's zone by name, for the calendar (which needs the zone's rules, not today's offset).
        if (parser->zoneName()[0]) {
          store::setPlaceZone(parser->zoneName());
          LOG_INF("COSMOS", "The place's time zone: %s, UTC%+d:%02d now", parser->zoneName(), static_cast<int>(offset / 3600),
                  static_cast<int>(abs(offset) % 3600 / 60));
        }
        c.hasWeather = true;
        weatherOk = true;
      }
      psramDelete(parser);
    }
    if (wx::airUrl(c.latitude, c.longitude, url, sizeof(url))) {
      auto* parser = psramNew<wx::AirParser>();
      if (parser && getJson(url, *parser) && parser->result().valid) {
        c.air = parser->result();
        c.hasAir = true;
        airOk = true;
      }
      psramDelete(parser);
    }
    return weatherOk;
  }

  // A stop's arrivals, by its system's reader (lib/Cosmos/TransitReaders.h): the answer streams into the reader,
  // which lives in PSRAM and keeps only the soonest few arrivals. An answer over the system's limit is refused.
  bool fetchStop(const int index) {
    const Stop& stop = w_.settings.stops[index];
    Cache& c = w_.cache;
    const tr_::SystemInfo* info = tr_::findSystem(stop.system);
    if (!info || info->support != tr_::Support::Ready) return false;
    const tr_::StopSpec spec = stop.spec();
    char url[400];
    char body[420];
    if (!tr_::arrivalsUrl(*info, spec, url, sizeof(url)) || !tr_::arrivalsBody(*info, spec, body, sizeof(body))) {
      LOG_ERR("COSMOS", "Stop %d (%s, %s): its set-up does not give an address to fetch", index + 1, info->key, stop.id);
      return false;
    }
    tr_::Arrivals arrivals;
    tr_::Arrivals opposite;
    tr_::Tally tally;
    bool ok = false;
    void* memory = heap_caps_malloc(tr_::readerBytes(info->reader), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!memory) memory = malloc(tr_::readerBytes(info->reader));
    tr_::StopReader* reader = tr_::makeReader(*info, spec, memory);
    if (reader) {
      reader->setNow(store::nowUtc());
      std::vector<std::pair<const char*, const char*>> headers;
      if (info->family == tr_::Family::PerStop) headers.push_back({"Accept", "application/json, text/xml"});
      if (body[0]) headers.push_back({"Content-Type", "application/json"});
      // Entur asks every client to name itself (no key, no sign-up): the firmware's name, nothing of the reader's.
      if (info->reader == tr_::Reader::Entur) headers.push_back({"ET-Client-Name", "crossfade-ereader"});
      if (request(body[0] ? "POST" : "GET", url, std::string(body), headers, tr_::answerLimit(*info),
                  [reader](const uint8_t* d, const size_t n) {
                    reader->feed(d, n);
                    return !reader->hasError();
                  }) &&
          !reader->hasError()) {
        reader->finish();
        arrivals = reader->result();
        opposite = reader->other();
        tally = reader->tally();
        ok = true;
      }
      tr_::destroyReader(reader);
    }
    free(memory);
    if (ok) {
      // What the answer held and what the stop's line and platform kept of it; a stop left with none says why.
      char why[160];
      tr_::describe(tally, why, sizeof(why));
      if (arrivals.count == 0) {
        LOG_INF("COSMOS", "Stop %d (%s): no arrivals for line \"%s\", platform \"%s\": %s", index + 1, stop.id, stop.line,
                stop.direction, why);
      } else {
        LOG_INF("COSMOS", "Stop %d (%s): %u arrivals, %u the other way; %s", index + 1, stop.id,
                static_cast<unsigned>(arrivals.count), static_cast<unsigned>(opposite.count), why);
      }
    }
    if (!ok) return false;
    c.arrivals[index] = arrivals;
    c.opposite[index] = opposite;
    text::stopKey(stop, c.stopFor[index], sizeof(c.stopFor[index]));
    c.hasStop[index] = true;
    return true;
  }

  // The day's personal reading. True when a new reading came; tried tells whether a request was made (and counted).
  bool fetchReading(const int32_t localDay, const int64_t now, bool& tried) {
    tried = false;
    ReadingCache& r = w_.reading;
    char today[11];
    text::isoDate(localDay, today, sizeof(today));
    char birth[sizeof(r.birthFor)];
    text::birthKey(w_.settings.birth, birth, sizeof(birth));
    char body[320];
    if (!hs::requestBody(w_.settings.birth, today, body, sizeof(body))) {
      LOG_ERR("COSMOS", "The birth details do not fit the request");
      return false;
    }
    char key[160];
    if (!store::loadKey(key, sizeof(key))) {
      LOG_INF("COSMOS", "No FreeAstroAPI key saved");
      return false;
    }
    if (strcmp(r.triedDay, today) != 0 || strcmp(r.birthFor, birth) != 0) r.triesToday = 0;
    snprintf(r.triedDay, sizeof(r.triedDay), "%s", today);
    ++r.triesToday;
    tried = true;
    auto* parser = psramNew<hs::Parser>();
    bool ok = false;
    if (parser) {
      ok = request("POST", hs::kUrl, std::string(body),
                   {{"Content-Type", "application/json"}, {"Accept", "application/json"}, {"x-api-key", key}},
                   kReadingMaxBytes,
                   [parser](const uint8_t* d, const size_t n) {
                     parser->feed(reinterpret_cast<const char*>(d), n);
                     return !parser->hasError();
                   }) &&
           !parser->hasError() && parser->result().valid();
    }
    memset(key, 0, sizeof(key));
    if (ok) {
      r.reading = parser->result();
      r.fetchedAt = now;
      snprintf(r.birthFor, sizeof(r.birthFor), "%s", birth);
      ::cosmos::summary::summarize(r.reading, w_.summary);
      LOG_INF("COSMOS", "Reading for %s: %u transits", r.reading.date, r.reading.transitCount);
    }
    psramDelete(parser);
    return ok;
  }

 private:
  Work& w_;
  const RefreshHooks* hooks_;
  unsigned long started_;
  bool cancelled_ = false;
  bool lowMemory_ = false;
};

RefreshResult finish(const RefreshResult result, const int64_t at) {
  store::setLastResult(static_cast<uint8_t>(result), at);
  return result;
}

// What of `what` a fetch would ask the network for now (rules::wanted(), host-tested).
using Wanted = rules::Wanted;

Wanted wanted(const Work& work, const uint8_t what, const rules::Clock& clock) {
  // The calendars ride on the same Wi-Fi session (cf::calendar::fetchAll() neither starts nor stops Wi-Fi).
  // (Read again here: the file may have been put on the card since the device started.)
  calendar::load();
  calendar::reloadSubscriptions();
  return rules::wanted(work.settings, work.reading, work.haveKey, clock, what, calendar::configured());
}

}  // namespace

bool wantsNetwork(const uint8_t what) {
  load();
  Work* work = psramNew<Work>();
  if (!work) return false;
  store::forFetch(work->settings, work->cache, work->reading, work->haveKey);
  rules::Clock clock;
  clock.nowUtc = store::nowUtc();
  clock.localDay = store::localDay(clock.nowUtc);
  const bool any = wanted(*work, what, clock).any();
  psramDelete(work);
  return any;
}

void noteNotFetched(const RefreshResult why, const uint8_t what) {
  load();
  const int64_t now = store::nowUtc();
  // An attempt that reached for the network counts (saved, so it is not retried at once); one that had nothing to
  // fetch does not. Only the parts asked for say it (7b2: a page's Update asked for its own).
  if (why != RefreshResult::NothingToFetch && why != RefreshResult::Busy) {
    store::noteAttempt(now);
    if (what & kFetchArrivals) store::failConfiguredStops();
    // The calendars ride on the same session: their pages say it too.
    if (what & kFetchCalendars) calendar::noteNotFetched();
  }
  finish(why, why == RefreshResult::NothingToFetch ? 0 : now);
}

// The fetch itself, on a Wi-Fi connection the session (network/NetSession.h) has made and will take down.
RefreshResult fetchConnected(const uint8_t what, const RefreshHooks* hooks) {
  load();
  if (refreshing()) return RefreshResult::Busy;
  const int64_t now = store::nowUtc();
  rules::Clock clock;
  clock.nowUtc = now;
  clock.localDay = store::localDay(now);

  Work* work = psramNew<Work>();
  if (!work) return finish(RefreshResult::Failed, now);
  store::forFetch(work->settings, work->cache, work->reading, work->haveKey);
  const Wanted want = wanted(*work, what, clock);
  const bool wantWeather = want.weather;
  const bool wantStop[kStops] = {want.stop[0], want.stop[1]};
  const bool wantReading = want.reading;
  const bool wantCalendar = want.calendar;
  if (!want.any()) {
    psramDelete(work);
    return finish(RefreshResult::NothingToFetch, 0);
  }

  store::setRefreshing(true);
  // Counted as an attempt from here (saved first, so even a hang is not retried at once).
  store::noteAttempt(now);
  work->cache.attemptAt = now;
  Fetcher f(*work, hooks);
  RefreshResult result = RefreshResult::Ok;
  LOG_INF("COSMOS", "Refresh: fetching (internal RAM free %u, largest %u)",
          static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
          static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)));
  int asked = 0;
  int got = 0;
  bool weatherOk = false, airOk = false, stopOk[kStops] = {false, false}, readingOk = false, readingTried = false;
  {
    const auto doWeather = [&]() {
      if (!wantWeather) return;
      ++asked;
      f.step(Kind::Weather);
      weatherOk = f.fetchWeather(airOk);
      got += weatherOk ? 1 : 0;
    };
    const auto doStops = [&]() {
      for (int i = 0; i < kStops; ++i) {
        if (!wantStop[i]) continue;
        ++asked;
        if (i == 0 || !wantStop[0]) f.step(Kind::Arrivals);
        stopOk[i] = f.fetchStop(i);
        got += stopOk[i] ? 1 : 0;
      }
    };
    const auto doReading = [&]() {
      if (!wantReading || !f.keepGoing()) return;
      ++asked;
      f.step(Kind::Reading);
      readingOk = f.fetchReading(clock.localDay, now, readingTried);
      got += readingOk ? 1 : 0;
    };
    const auto doCalendars = [&]() {
      if (!wantCalendar || !f.keepGoing()) return;
      // Their own result and events file. Counted as this refresh's part only when they are all it asked for (the
      // Calendar page's Update: its outcome is theirs). Beside a station each feed borrows the network as the other
      // parts do (RadioHandoff.h updateBorrowPlan()); one that cannot be had in that time is left for the next update
      // (CalendarFetch.cpp). Back or Home ends them as it ends the rest (the fetch asks f.keepGoing()).
      const calendar::FetchResult cal = calendar::fetchAll(
          [](void* ctx) { return static_cast<Fetcher*>(ctx)->keepGoing(); }, &f);
      LOG_INF("COSMOS", "Refresh: calendars, result %d", static_cast<int>(cal));
      if (what == kFetchCalendars) {
        ++asked;
        got += cal == calendar::FetchResult::Ok || cal == calendar::FetchResult::Partial ? 1 : 0;
      }
    };
    // 7b2: a page's Update asks for its own part only, so nothing waits behind it; Home's takes them in this order.
    doWeather();
    doStops();
    doReading();
    doCalendars();
  }

  // The fetch times: the clock now (an SNTP sync may have set it meanwhile); without one, the subway feed's own
  // clock dates its arrivals.
  const int64_t stamp = store::nowUtc();
  Cache& c = work->cache;
  if (weatherOk) c.weatherAt = stamp;
  if (airOk) c.airAt = stamp;
  for (int i = 0; i < kStops; ++i) {
    if (stopOk[i]) c.stopAt[i] = stamp > 0 ? stamp : c.arrivals[i].serverTime;
  }
  store::setStopsFailed(static_cast<uint8_t>((wantStop[0] ? 1 : 0) | (wantStop[1] ? 2 : 0)),
                        static_cast<uint8_t>((stopOk[0] ? 0 : 1) | (stopOk[1] ? 0 : 2)));
  if (readingOk && stamp > 0) work->reading.fetchedAt = stamp;
  store::commit(c, readingOk ? &work->reading : nullptr, readingOk ? &work->summary : nullptr);
  if (readingTried && !readingOk) store::commitReadingTries(work->reading);

  if (f.cancelled() && got < asked) {
    result = RefreshResult::Cancelled;
  } else if (got == asked) {
    result = RefreshResult::Ok;
  } else if (got > 0) {
    result = RefreshResult::Partial;
  } else {
    result = RefreshResult::Failed;
  }
  LOG_INF("COSMOS", "Refresh: %d of %d parts (weather %d, air %d, stops %d/%d, reading %d), result %d", got, asked,
          weatherOk, airOk, stopOk[0], stopOk[1], readingOk, static_cast<int>(result));
  psramDelete(work);
  store::setRefreshing(false);
  finish(result, now);
  return result;
}

// Every refresh is a Wi-Fi session's widget job: the session hands the radio over, takes whatever else waits
// (podcast downloads, a feed update) along, and ends with the quiet restart back to `returnTo` (beside the audio:
// on the radio's Wi-Fi, no restart). 7b2: `what` is the part asked for (a page's own, or all for Home).
RefreshResult refresh(const uint8_t what, const RefreshHooks* hooks, const uint8_t returnTo) {
  load();
  (void)net::takeLeave();  // nothing left over from an earlier session
  if (refreshing() || net::running()) return RefreshResult::Busy;
  net::Hooks h;
  h.context = hooks ? hooks->context : nullptr;
  h.keepGoing = hooks ? hooks->keepGoing : nullptr;
  net::request(net::kJobWidgets, net::Trigger::User, (what & kFetchAll) ? what : kFetchAll);
  const bool ran =
      net::run(returnTo < net::kScreenCount ? static_cast<net::Screen>(returnTo) : net::Screen::Home, hooks ? &h : nullptr);
  // A tap made meanwhile is dropped, not run after this (7b2); Back or Home in it still counts.
  if (ran) net::quietInputAfter();
  return lastResult();
}

}  // namespace cf::cosmos

#endif  // CROSSFADE_AUDIO
