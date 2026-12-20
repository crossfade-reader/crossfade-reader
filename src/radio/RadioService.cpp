#include "RadioService.h"

#if CROSSFADE_AUDIO

#include <HalStorage.h>

#include <cstdio>
#include <new>
#include <cstdlib>
#include <cstring>

#include "RadioDevice.h"
#include "RadioJson.h"
#include "audio/AudioLog.h"
#include "audio/AudioPlayer.h"

#if CF_RADIO
#include <esp_heap_caps.h>
#endif

#ifdef SIMULATOR
// The stand-in directory's wait (SIM_RADIO_WAIT_MS, below): the simulator's script and its screen go on meanwhile.
#include <Arduino.h>
#include <HalDisplay.h>
#include <SimShot.h>
extern HalDisplay display;
#endif

namespace radio {

namespace {

constexpr const char* kDir = "/.crosspoint/radio";
constexpr const char* kFavouritesFile = "/.crosspoint/radio/favourites.tsv";
constexpr const char* kFavouritesTmp = "/.crosspoint/radio/favourites.tmp";

// What every station list asks the directory for: stations that answer, at up to 128 kbit/s, most played first.
// 7a-15 raised the cap to 256 after one 90 s test; 7a-17 on the Picco showed why that was wrong: beside the earbuds
// the reader takes in about 30 KB/s at most (the radio's share next to the earbud link), and a 256 kbit/s stream
// needs 32, so its buffer ran dry again and again. 128 kbit/s needs 16 and fits.
constexpr const char* kCommon = "hidebroken=true&bitrateMax=128&order=clickcount&reverse=true";

const Named kGenres[] = {
    {"Pop", "pop"},           {"Rock", "rock"},           {"Jazz", "jazz"},         {"Classical", "classical"},
    {"News", "news"},         {"Talk", "talk"},           {"Electronic", "electronic"}, {"Dance", "dance"},
    {"Hip hop", "hip hop"},   {"Indie", "indie"},         {"Alternative", "alternative"}, {"Ambient", "ambient"},
    {"Chillout", "chillout"}, {"Blues", "blues"},         {"Soul", "soul"},         {"Funk", "funk"},
    {"Reggae", "reggae"},     {"Country", "country"},     {"Folk", "folk"},         {"Metal", "metal"},
    {"Oldies", "oldies"},     {"80s", "80s"},             {"90s", "90s"},           {"Latin", "latin"},
    {"World", "world music"}, {"Soundtracks", "soundtrack"}, {"Sports", "sports"},  {"Community", "community radio"},
};
constexpr int kGenreCount = static_cast<int>(sizeof(kGenres) / sizeof(kGenres[0]));

void copyText(char* out, const size_t cap, const char* in) {
  if (!cap) return;
  while (*in == ' ' || *in == '\t') in++;
  size_t n = 0;
  for (; in[n] && n + 1 < cap; n++) out[n] = in[n] == '\t' || in[n] == '\n' || in[n] == '\r' ? ' ' : in[n];
  // Cut short: not in the middle of a UTF-8 character.
  if (in[n]) {
    while (n > 0 && (static_cast<uint8_t>(in[n]) & 0xC0) == 0x80) n--;
  }
  while (n > 0 && out[n - 1] == ' ') n--;
  out[n] = '\0';
}

// "a b&c" as it goes in an address.
void urlEncode(const char* in, char* out, const size_t cap) {
  static const char* hex = "0123456789ABCDEF";
  size_t n = 0;
  for (; *in && n + 4 < cap; in++) {
    const uint8_t c = static_cast<uint8_t>(*in);
    if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-' || c == '_' || c == '.') {
      out[n++] = static_cast<char>(c);
    } else {
      out[n++] = '%';
      out[n++] = hex[c >> 4];
      out[n++] = hex[c & 15];
    }
  }
  out[n] = '\0';
}

bool playable(const Station& s) {
  if ((strncmp(s.url, "http://", 7) != 0 && strncmp(s.url, "https://", 8) != 0) || !s.name[0]) return false;
  return s.hls || strcmp(s.codec, "MP3") == 0 || strcmp(s.codec, "AAC") == 0 || strcmp(s.codec, "AAC+") == 0;
}

// The directory's answer to a station search, into `out` (stations this build can play, no station twice).
void parseStations(const char* body, const size_t length, StationList& out) {
  const char* p = body;
  const char* end = body + length;
  const char* obj;
  const char* objEnd;
  char tmp[400];
  while (out.count() < kMaxList && json::nextObject(p, end, obj, objEnd)) {
    Station s;
    json::field(obj, objEnd, "stationuuid", s.id, sizeof(s.id));
    json::field(obj, objEnd, "name", tmp, sizeof(tmp));
    copyText(s.name, sizeof(s.name), tmp);
    if (!json::field(obj, objEnd, "url_resolved", tmp, sizeof(tmp)) || !tmp[0]) json::field(obj, objEnd, "url", tmp, sizeof(tmp));
    if (strlen(tmp) >= sizeof(s.url)) continue;  // an address too long to keep whole would not open
    copyText(s.url, sizeof(s.url), tmp);
    json::field(obj, objEnd, "favicon", tmp, sizeof(tmp));
    if (strlen(tmp) < sizeof(s.logo)) copyText(s.logo, sizeof(s.logo), tmp);
    json::field(obj, objEnd, "tags", tmp, sizeof(tmp));
    if (char* comma = strchr(tmp, ',')) *comma = '\0';
    copyText(s.tags, sizeof(s.tags), tmp);
    if (s.tags[0] >= 'a' && s.tags[0] <= 'z') s.tags[0] = static_cast<char>(s.tags[0] - 32);
    json::field(obj, objEnd, "country", tmp, sizeof(tmp));
    if (strncmp(tmp, "The ", 4) == 0) memmove(tmp, tmp + 4, strlen(tmp + 4) + 1);
    copyText(s.country, sizeof(s.country), tmp);
    json::field(obj, objEnd, "codec", s.codec, sizeof(s.codec));
    json::field(obj, objEnd, "bitrate", tmp, sizeof(tmp));
    s.bitrate = static_cast<uint16_t>(atoi(tmp));
    json::field(obj, objEnd, "hls", tmp, sizeof(tmp));
    s.hls = tmp[0] == '1';
    if (!playable(s)) continue;
    bool twice = false;
    for (int i = 0; i < out.count() && !twice; i++) twice = strcmp(out.at(i).name, s.name) == 0;
    if (!twice) out.add(s);
  }
}

#if CF_RADIO_SIM
// The simulator's made-up directory.
const Station kSimStations[] = {
    {"sim-1", "BBC Radio 6 Music", "http://example.invalid/1", "", "Alternative", "United Kingdom", "AAC", 96, true},
    {"sim-2", "KEXP", "http://example.invalid/2", "", "Indie", "United States", "MP3", 128, false},
    {"sim-3", "FIP", "http://example.invalid/3", "", "Eclectic", "France", "MP3", 128, false},
    {"sim-4", "Radio Paradise", "http://example.invalid/4", "", "Rock", "United States", "AAC", 128, false},
    {"sim-5", "NTS Radio 1", "http://example.invalid/5", "", "Electronic", "United Kingdom", "MP3", 128, false},
    {"sim-6", "SomaFM Groove Salad", "http://example.invalid/6", "", "Ambient", "United States", "MP3", 128, false},
    {"sim-7", "Jazz24", "http://example.invalid/7", "", "Jazz", "United States", "MP3", 128, false},
    {"sim-8", "Radio Swiss Jazz", "http://example.invalid/8", "", "Jazz", "Switzerland", "MP3", 128, false},
    {"sim-9", "TSF Jazz", "http://example.invalid/9", "", "Jazz", "France", "MP3", 128, false},
    {"sim-10", "A station with a very long name that does not fit the row", "http://example.invalid/10", "", "Talk",
     "Germany", "MP3", 64, false},
};
constexpr int kSimCount = static_cast<int>(sizeof(kSimStations) / sizeof(kSimStations[0]));
#endif

}  // namespace

// --- Memory and lists --------------------------------------------------------------------------------------------

void* bigAlloc(const size_t bytes) {
#if CF_RADIO
  void* p = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  return p ? p : malloc(bytes);
#else
  return malloc(bytes);
#endif
}
void bigFree(void* p) { free(p); }

StationList::~StationList() { bigFree(items_); }
bool StationList::reserve(const int cap) {
  if (cap_ >= cap) return true;
  auto* items = static_cast<Station*>(bigAlloc(sizeof(Station) * static_cast<size_t>(cap)));
  if (!items) return false;
  if (count_ > 0) memcpy(static_cast<void*>(items), items_, sizeof(Station) * static_cast<size_t>(count_));
  bigFree(items_);
  items_ = items;
  cap_ = cap;
  return true;
}
bool StationList::add(const Station& s) {
  if (count_ >= cap_ && !reserve(cap_ ? cap_ * 2 : 16)) return false;
  items_[count_++] = s;
  return true;
}
void StationList::removeAt(const int i) {
  if (i < 0 || i >= count_) return;
  for (int k = i; k + 1 < count_; k++) items_[k] = items_[k + 1];
  count_--;
}

NamedList::~NamedList() { bigFree(items_); }
bool NamedList::reserve(const int cap) {
  if (cap_ >= cap) return true;
  auto* items = static_cast<Named*>(bigAlloc(sizeof(Named) * static_cast<size_t>(cap)));
  if (!items) return false;
  if (count_ > 0) memcpy(static_cast<void*>(items), items_, sizeof(Named) * static_cast<size_t>(count_));
  bigFree(items_);
  items_ = items;
  cap_ = cap;
  return true;
}
bool NamedList::add(const Named& n) {
  if (count_ >= cap_ && !reserve(cap_ ? cap_ * 2 : 32)) return false;
  items_[count_++] = n;
  return true;
}

void stationLine(const Station& s, char* out, const size_t cap) {
  if (s.tags[0] && s.country[0]) {
    snprintf(out, cap, "%s \xC2\xB7 %s", s.tags, s.country);
  } else {
    snprintf(out, cap, "%s", s.tags[0] ? s.tags : s.country);
  }
}

// --- The service ---------------------------------------------------------------------------------------------------

struct ServiceHooks {
  static void start() { Service::get().hookStart(); }
  static void stop() { Service::get().hookStop(); }
  static void skip(const int direction) { Service::get().hookSkip(direction); }
};

Service& Service::get() {
  // In PSRAM (see RadioDevice.cpp's Big): the station it holds is most of a kilobyte.
  static Service* made = nullptr;
  static bool hooked = false;
  if (!made) {
    void* mem = bigAlloc(sizeof(Service));
    made = new (mem) Service();
  }
  Service& s = *made;
  if (!hooked) {
    hooked = true;
    audio::radioHooks.start = ServiceHooks::start;
    audio::radioHooks.stop = ServiceHooks::stop;
    audio::radioHooks.skip = ServiceHooks::skip;
  }
  return s;
}

bool Service::available() { return CF_RADIO || CF_RADIO_SIM; }

int Service::genreCount() { return kGenreCount; }
const Named& Service::genre(const int i) { return kGenres[i < 0 || i >= kGenreCount ? 0 : i]; }

void Service::setError(const char* what) { snprintf(error_, sizeof(error_), "%s", what); }

// --- Favourites: one station a line, its fields between tabs.

void Service::loadFavourites() {
  if (favouritesLoaded_) return;
  favouritesLoaded_ = true;
  favourites_.reserve(kMaxFavourites);
  favourites_.clear();
#if CF_RADIO_SIM
  if (!Storage.exists(kFavouritesFile)) {  // the simulator's screens: six to show
    for (int i = 0; i < 6; i++) favourites_.add(kSimStations[i]);
    return;
  }
#endif
  if (!Storage.exists(kFavouritesFile)) return;
  HalFile f = Storage.open(kFavouritesFile, O_RDONLY);
  if (!f) return;
  const size_t size = f.fileSize();
  if (size == 0 || size > 64 * 1024) {
    f.close();
    return;
  }
  char* text = static_cast<char*>(bigAlloc(size + 1));
  if (!text) {
    f.close();
    return;
  }
  const int got = f.read(text, size);
  f.close();
  text[got > 0 ? got : 0] = '\0';
  char* saveLine = nullptr;
  for (char* line = strtok_r(text, "\n", &saveLine); line && favourites_.count() < kMaxFavourites;
       line = strtok_r(nullptr, "\n", &saveLine)) {
    Station s;
    char* fields[9] = {};
    int n = 0;
    for (char* p = line; n < 9; n++) {
      fields[n] = p;
      char* tab = strchr(p, '\t');
      if (!tab) {
        n++;
        break;
      }
      *tab = '\0';
      p = tab + 1;
    }
    if (n < 9) continue;
    snprintf(s.id, sizeof(s.id), "%s", fields[0]);
    snprintf(s.name, sizeof(s.name), "%s", fields[1]);
    snprintf(s.url, sizeof(s.url), "%s", fields[2]);
    snprintf(s.logo, sizeof(s.logo), "%s", fields[3]);
    snprintf(s.tags, sizeof(s.tags), "%s", fields[4]);
    snprintf(s.country, sizeof(s.country), "%s", fields[5]);
    snprintf(s.codec, sizeof(s.codec), "%s", fields[6]);
    s.bitrate = static_cast<uint16_t>(atoi(fields[7]));
    s.hls = fields[8][0] == '1';
    if (s.name[0] && s.url[0]) favourites_.add(s);
  }
  bigFree(text);
}

void Service::saveFavourites() {
  Storage.mkdir(kDir);
  HalFile f = Storage.open(kFavouritesTmp, O_WRONLY | O_CREAT | O_TRUNC);
  if (!f) {
    audio::log::line("radio: the favourites could not be written");
    return;
  }
  char line[1100];
  for (int i = 0; i < favourites_.count(); i++) {
    const Station& s = favourites_.at(i);
    const int n = snprintf(line, sizeof(line), "%s\t%s\t%s\t%s\t%s\t%s\t%s\t%u\t%d\n", s.id, s.name, s.url, s.logo, s.tags,
                           s.country, s.codec, static_cast<unsigned>(s.bitrate), s.hls ? 1 : 0);
    if (n > 0) f.write(line, static_cast<size_t>(n));
  }
  f.close();
  Storage.replaceFile(kFavouritesTmp, kFavouritesFile);
}

int Service::favouriteCount() {
  loadFavourites();
  return favourites_.count();
}

const Station& Service::favourite(const int i) {
  loadFavourites();
  static const Station none;
  return i >= 0 && i < favourites_.count() ? favourites_.at(i) : none;
}

int Service::favouriteIndex(const Station& s) {
  loadFavourites();
  for (int i = 0; i < favourites_.count(); i++) {
    const Station& f = favourites_.at(i);
    if ((s.id[0] && strcmp(f.id, s.id) == 0) || strcmp(f.url, s.url) == 0) return i;
  }
  return -1;
}

void Service::toggleFavourite(const Station& s) {
  const int at = favouriteIndex(s);
  if (at >= 0) {
    favourites_.removeAt(at);
  } else if (favourites_.count() < kMaxFavourites) {
    favourites_.add(s);
  } else {
    return;
  }
  saveFavourites();
  if (hasCurrent_) tellPlayer();
}

// --- Playing

const StationList& Service::around() {
  loadFavourites();
  return contextFavourites_ ? favourites_ : context_;
}

void Service::place(int& index, int& count) {
  const StationList& list = around();
  index = 0;
  count = 0;
  for (int i = 0; i < list.count(); i++) {
    const Station& f = list.at(i);
    if ((current_.id[0] && strcmp(f.id, current_.id) == 0) || strcmp(f.url, current_.url) == 0) {
      index = i;
      count = list.count();
      return;
    }
  }
}

void Service::tellPlayer() {
  audio::RadioNow now;
  snprintf(now.name, sizeof(now.name), "%s", current_.name);
  snprintf(now.song, sizeof(now.song), "%s", song_);
  stationLine(current_, now.line, sizeof(now.line));
#if CF_RADIO
  device::logoRef(current_, now.logo);
#endif
  now.favourite = favouriteIndex(current_) >= 0;
  place(now.index, now.count);
  if (audio::Player::get().source() == audio::Source::Radio) {
    audio::Player::get().radioInfo(now);
  } else {
    audio::Player::get().playRadio(now);
  }
}

void Service::play(const Station& s, const StationList* from, const bool browsed) {
  const Station chosen = s;  // a copy: s may live in the list that is replaced here
  browsed_ = browsed;
  if (from && from != &favourites_ && from != &context_) {
    context_.clear();
    if (context_.reserve(from->count())) {
      for (int i = 0; i < from->count(); i++) context_.add(from->at(i));
    }
    contextFavourites_ = context_.count() == 0;
  } else if (!from) {
    contextFavourites_ = true;
  }
  startStation(chosen);
}

void Service::startStation(const Station& s) {
  current_ = s;
  hasCurrent_ = true;
  song_[0] = '\0';
  error_[0] = '\0';
  audio::RadioNow now;
  snprintf(now.name, sizeof(now.name), "%s", s.name);
  stationLine(s, now.line, sizeof(now.line));
#if CF_RADIO
  device::logoRef(s, now.logo);
#endif
  now.favourite = favouriteIndex(s) >= 0;
  place(now.index, now.count);
  audio::Player::get().playRadio(now);  // what played stops; our stop hook runs if it was a station
  phase_ = Phase::Connecting;
#if CF_RADIO
  device::start(s);
#else
  phase_ = Phase::Live;
#endif
}

void Service::hookStart() {
  if (!hasCurrent_) return;
  phase_ = Phase::Connecting;
  song_[0] = '\0';
#if CF_RADIO
  device::start(current_);
#else
  phase_ = Phase::Live;
#endif
}

void Service::hookStop() {
#if CF_RADIO
  device::stop();
#endif
  phase_ = Phase::Idle;
}

// Forward and Back: the next or the one before in the list the station was chosen in, round its ends.
void Service::hookSkip(const int direction) {
  if (!hasCurrent_) return;
  const StationList& list = around();
  const int n = list.count();
  if (n == 0) return;
  int at = 0;
  int count = 0;
  place(at, count);
  const int next = count == 0 ? 0 : ((at + (direction < 0 ? -1 : 1)) % n + n) % n;
  if (count != 0 && next == at) return;
  const Station s = list.at(next);
  startStation(s);
}

void Service::browsing() {
#if CF_RADIO
  device::browsing();
#endif
}

// 7a-13: the stations whose logos are fetched ahead of time, once per Wi-Fi session while the radio is idle:
// recently played first (Home shows them), then the Favorites.
void Service::postLogosAhead() {
#if CF_RADIO
  loadFavourites();
  StationList all;
  if (all.reserve(favourites_.count() + 8)) {
    recentStations(all);
    for (int i = 0; i < favourites_.count(); i++) all.add(favourites_.at(i));
  }
  device::logosAhead(all);
#endif
}

void Service::loop() {
#if CF_RADIO
  device::loop();
  if (device::aheadWanted()) postLogosAhead();
  if (!hasCurrent_) return;
  phase_ = device::phase();
  if (device::takeChanged()) {
    device::song(song_, sizeof(song_));
    if (audio::Player::get().source() == audio::Source::Radio) tellPlayer();
  }
  if (device::takeFailed()) {
    phase_ = Phase::Failed;
    audio::Player::get().radioFailed();
  }
#endif
}

// --- The directory

#if CF_RADIO

namespace {
bool stationQuery(const char* query, StationList& out, char* error, const size_t errorCap) {
  out.reserve(kMaxList);
  out.clear();
  char path[420];
  snprintf(path, sizeof(path), "/json/stations/search?%s&limit=%d&%s", kCommon, kMaxList + 30, query);
  const char* body = nullptr;
  size_t length = 0;
  if (!device::fetch(path, body, length, error, errorCap)) return false;
  parseStations(body, length, out);
  audio::log::line("radio: %d stations listed (%u bytes)", out.count(), static_cast<unsigned>(length));
  return true;
}
}  // namespace

bool Service::popular(StationList& out) { return stationQuery("", out, error_, sizeof(error_)); }

bool Service::byGenre(const char* tag, StationList& out) {
  char enc[120], q[160];
  urlEncode(tag, enc, sizeof(enc));
  snprintf(q, sizeof(q), "tag=%s", enc);
  return stationQuery(q, out, error_, sizeof(error_));
}

bool Service::byCountry(const char* code, StationList& out) {
  char enc[40], q[80];
  urlEncode(code, enc, sizeof(enc));
  snprintf(q, sizeof(q), "countrycode=%s", enc);
  return stationQuery(q, out, error_, sizeof(error_));
}

bool Service::search(const char* text, StationList& out) {
  char enc[200], q[240];
  urlEncode(text, enc, sizeof(enc));
  snprintf(q, sizeof(q), "name=%s", enc);
  return stationQuery(q, out, error_, sizeof(error_));
}

bool Service::countries(NamedList& out) {
  out.reserve(kMaxNamed);
  out.clear();
  char path[160];
  snprintf(path, sizeof(path), "/json/countries?order=stationcount&reverse=true&hidebroken=true&limit=%d", kMaxNamed);
  const char* body = nullptr;
  size_t length = 0;
  if (!device::fetch(path, body, length, error_, sizeof(error_))) return false;
  const char* p = body;
  const char* end = body + length;
  const char* obj;
  const char* objEnd;
  char tmp[160];
  while (out.count() < kMaxNamed && json::nextObject(p, end, obj, objEnd)) {
    Named n;
    json::field(obj, objEnd, "name", tmp, sizeof(tmp));
    if (strncmp(tmp, "The ", 4) == 0) memmove(tmp, tmp + 4, strlen(tmp + 4) + 1);
    copyText(n.name, sizeof(n.name), tmp);
    json::field(obj, objEnd, "iso_3166_1", n.key, sizeof(n.key));
    if (n.name[0] && n.key[0]) out.add(n);
  }
  return out.count() > 0;
}

#else  // the simulator's stand-in (and builds without radio: empty lists)

namespace {
// 8a, simulator only: SIM_RADIO_WAIT_MS=<ms> holds the main task that long before the stand-in answers, as the
// device's directory question holds it (no input is read meanwhile; keys pressed then are taken after it), so that
// "Loading…" can be shot and keys pressed during it. Unset: at once, as before.
void simWait() {
#ifdef SIMULATOR
  const char* ms = getenv("SIM_RADIO_WAIT_MS");
  if (!ms || !*ms) return;
  const uint32_t t0 = millis();
  const uint32_t wait = static_cast<uint32_t>(atoi(ms));
  while (millis() - t0 < wait) {
    display.presentIfNeeded();
    SimShot::tick();
    delay(5);
  }
#endif
}

bool simList(StationList& out, const char* tagOrCountry, const char* nameHas) {
  simWait();
  out.reserve(kMaxList);
  out.clear();
#if CF_RADIO_SIM
  for (int i = 0; i < kSimCount; i++) {
    const Station& s = kSimStations[i];
    if (tagOrCountry && strcasecmp(s.tags, tagOrCountry) != 0 && strcasecmp(s.country, tagOrCountry) != 0) continue;
    if (nameHas && !strcasestr(s.name, nameHas)) continue;
    out.add(s);
  }
#else
  (void)tagOrCountry;
  (void)nameHas;
#endif
  return true;
}
}  // namespace

bool Service::popular(StationList& out) { return simList(out, nullptr, nullptr); }
bool Service::byGenre(const char* tag, StationList& out) { return simList(out, tag, nullptr); }
bool Service::byCountry(const char* code, StationList& out) { return simList(out, code, nullptr); }
bool Service::search(const char* text, StationList& out) { return simList(out, nullptr, text); }
bool Service::countries(NamedList& out) {
  simWait();
  out.reserve(8);
  out.clear();
  static const Named kSome[] = {{"United States", "United States"}, {"Germany", "Germany"}, {"France", "France"},
                                {"United Kingdom", "United Kingdom"}, {"Switzerland", "Switzerland"}};
  for (const Named& n : kSome) out.add(n);
  return true;
}

#endif

}  // namespace radio

#endif  // CROSSFADE_AUDIO
