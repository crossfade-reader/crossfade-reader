#include "RadioConsole.h"

#include "RadioTypes.h"

#if CF_RADIO

#include <Arduino.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <strings.h>

#include "FastWifiTest.h"
#include "RadioDevice.h"
#include "RadioService.h"
#include "audio/AudioLog.h"
#include "audio/AudioPlayer.h"

namespace radio {

namespace {

StationList* g_list = nullptr;
uint32_t g_awakeUntil = 0;
bool g_browsed = false;  // the list is one to look around in (not a search)
bool g_awake = false;

StationList& list() {
  if (!g_list) {
    void* mem = bigAlloc(sizeof(StationList));
    g_list = new (mem) StationList();
  }
  return *g_list;
}

void show(const bool ok) {
  Service& svc = Service::get();
  if (!ok) {
    audio::log::line("radio console: no list: %s", svc.lastError());
    return;
  }
  const StationList& l = list();
  audio::log::line("radio console: %d stations", l.count());
  for (int i = 0; i < l.count(); i++) {
    const Station& s = l.at(i);
    audio::log::line("radio console: %2d %s | %s %u%s | %s | logo %s", i + 1, s.name, s.codec,
                     static_cast<unsigned>(s.bitrate), s.hls ? " hls" : "", strncasecmp(s.url, "https", 5) == 0 ? "https" : "http",
                     !s.logo[0] ? "none" : strncasecmp(s.logo, "https", 5) == 0 ? "https" : "http");
  }
}

}  // namespace

bool consoleAwake() {
  if (!g_awake) return false;
  if (static_cast<int32_t>(millis() - g_awakeUntil) >= 0) g_awake = false;
  return g_awake;
}

void console(const char* words) {
  while (*words == ' ') words++;
  if (!g_awake || static_cast<int32_t>(g_awakeUntil - millis()) < 30 * 60 * 1000) g_awakeUntil = millis() + 30 * 60 * 1000;
  g_awake = true;
  Service& svc = Service::get();
  audio::Player& player = audio::Player::get();
  const char* rest = strchr(words, ' ');
  rest = rest ? rest + 1 : "";
  while (*rest == ' ') rest++;
  if (strncasecmp(words, "AWAKE", 5) == 0) {
    const int minutes = atoi(rest) > 0 ? atoi(rest) : 30;
    g_awakeUntil = millis() + static_cast<uint32_t>(minutes) * 60 * 1000;
    audio::log::line("radio console: awake for %d minutes", minutes);
  } else if (strncasecmp(words, "POPULAR", 7) == 0) {
    g_browsed = true;
    show(svc.popular(list()));
  } else if (strncasecmp(words, "SEARCH", 6) == 0) {
    g_browsed = false;
    show(svc.search(rest, list()));
  } else if (strncasecmp(words, "GENRE", 5) == 0) {
    g_browsed = true;
    show(svc.byGenre(rest, list()));
  } else if (strncasecmp(words, "COUNTRY", 7) == 0) {
    g_browsed = true;
    show(svc.byCountry(rest, list()));
  } else if (strncasecmp(words, "PLAY", 4) == 0) {
    const int n = atoi(rest);
    if (n < 1 || n > list().count()) {
      audio::log::line("radio console: no station %d in the list", n);
      return;
    }
    const Station s = list().at(n - 1);
    audio::log::line("radio console: play %d: %s | %s", n, s.name, s.url);
    svc.play(s, &list(), g_browsed);
  } else if (strncasecmp(words, "URL", 3) == 0) {
    Station s{};
    const char* space = strchr(rest, ' ');
    const size_t urlLen = space ? static_cast<size_t>(space - rest) : strlen(rest);
    snprintf(s.url, sizeof(s.url), "%.*s", static_cast<int>(urlLen), rest);
    snprintf(s.name, sizeof(s.name), "%s", space ? space + 1 : "Console station");
    snprintf(s.codec, sizeof(s.codec), "MP3");
    s.bitrate = 128;
    svc.play(s, nullptr);
  } else if (strncasecmp(words, "PAUSE", 5) == 0) {
    player.pause();
  } else if (strncasecmp(words, "RESUME", 6) == 0) {
    player.resume();
  } else if (strncasecmp(words, "STOP", 4) == 0) {
    player.stop();
  } else if (strncasecmp(words, "NEXT", 4) == 0) {
    player.skip(1);
  } else if (strncasecmp(words, "PREV", 4) == 0) {
    player.skip(-1);
  } else if (strncasecmp(words, "FAV", 3) == 0) {
    if (const Station* s = svc.current()) {
      const Station copy = *s;
      svc.toggleFavourite(copy);
      audio::log::line("radio console: %s is %s a favourite (%d in all)", copy.name,
                       svc.favouriteIndex(copy) >= 0 ? "now" : "no longer", svc.favouriteCount());
    }
  } else if (strncasecmp(words, "PS ", 3) == 0) {
    device::testPowerSave(strncasecmp(words + 3, "off", 3) != 0);
  } else if (strncasecmp(words, "SPEEDCARD", 9) == 0) {
    device::speedCard(rest);  // 7a-18 TEST
  } else if (strncasecmp(words, "SPEED", 5) == 0) {
    device::speedTest(rest);
  } else if (strncasecmp(words, "FAST", 4) == 0) {
    fast::command(words + 4);  // 7a-18 TEST: the fast-download experiment's switches (FastWifiTest.h)
  } else if (strncasecmp(words, "WIFIOFF", 7) == 0) {
    device::wifiOffNow();
  } else if (strncasecmp(words, "STATUS", 6) == 0) {
    audio::NowPlaying np;
    player.snapshot(np);
    audio::log::line("radio console: source %d state %d live %d | %s | %s | %s | %d of %d | fav %d | logo %s",
                     static_cast<int>(np.source), static_cast<int>(np.state), np.radioLive ? 1 : 0, np.title, np.artist,
                     np.album, np.index + 1, np.count, np.radioFavourite ? 1 : 0, np.cover.path[0] ? np.cover.path : "none");
  } else {
    audio::log::line("radio console: not a command: %s", words);
  }
}

}  // namespace radio

#else

namespace radio {
void console(const char*) {}
bool consoleAwake() { return false; }
}  // namespace radio

#endif
