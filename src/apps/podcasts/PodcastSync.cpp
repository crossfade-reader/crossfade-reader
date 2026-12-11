#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include <Arduino.h>
#include <HalStorage.h>
#include <I18n.h>
#include <Logging.h>
#include <PsramAlloc.h>
#include <esp_heap_caps.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <new>

#include "PodcastDownloads.h"
#include "PodcastSync.h"
#include "apps/App.h"
#include "audio/AudioLog.h"
#include "audio/PodcastFeed.h"
#include "audio/PodcastLibrary.h"
#include "crossfade/about/CfVersion.h"
#include "network/HttpDownloader.h"
#ifdef SIMULATOR
// The simulator's main loop is held while a session runs: its input script and its window are kept going from the
// session's input pump, so a script can tap and take screenshots during a download.
#include <HalDisplay.h>
#include <HalGPIO.h>
#include <SimShot.h>
extern HalDisplay display;
#endif

namespace apps::podcasts {

namespace {

char g_summary[340] = {};
// The summary, kept across the restart that ends a session (RTC memory is not cleared by a restart).
constexpr uint32_t kKeptMark = 0x506F6453u;
RTC_NOINIT_ATTR uint32_t g_keptMark;
RTC_NOINIT_ATTR char g_keptSummary[340];
// Which feeds could not be read in the last update, and why ("feex: address not found; ..."): shown after the summary.
char g_failures[200] = {};
// The downloads of one session: how they ended, and the last one that came in.
int g_downloadsOk = 0;
int g_downloadsFailed = 0;
int g_downloadsStopped = 0;
char g_downloadedTitle[160] = {};
char g_updateSummary[160] = {};
bool g_noNetwork = false;
bool g_stopped = false;

void noteFailure(const char* host, const char* why) {
  const size_t n = strlen(g_failures);
  if (n + 8 >= sizeof(g_failures)) return;
  snprintf(g_failures + n, sizeof(g_failures) - n, "%s%s: %s", n ? "; " : "", host, why);
}

void* psram(const size_t n) {
  void* p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  return p ? p : malloc(n);
}

// "feeds.example.com" from an address, for the log and the screen. The rest of a feed's address, and a user name and
// password written into it, may be a private key and are never shown.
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

bool keepGoing(const net::Hooks* hooks) { return !hooks || !hooks->keepGoing || hooks->keepGoing(hooks->context); }

void tell(const net::Hooks* hooks, const net::Progress& p) {
  if (hooks && hooks->progress) hooks->progress(hooks->context, p);
}

// The one line for the foot of the list. A download that failed is said first: the rows show the rest.
void buildSummary() {
  char text[200] = {};
  if (g_noNetwork) {
    snprintf(text, sizeof(text), "%s", g_stopped ? tr(STR_PODCAST_CANCELLED) : tr(STR_PODCAST_NO_WIFI));
  } else if (g_downloadsFailed > 0) {
    snprintf(text, sizeof(text), "%s", tr(STR_PODCAST_DOWNLOAD_STOPPED));
  } else if (g_downloadsStopped > 0) {
    snprintf(text, sizeof(text), "%s", tr(STR_PODCAST_DOWNLOAD_PAUSED));
  } else if (g_updateSummary[0]) {
    snprintf(text, sizeof(text), "%s", g_updateSummary);
  } else if (g_downloadsOk > 1) {
    snprintf(text, sizeof(text), tr(STR_PODCAST_DOWNLOADED_COUNT_FORMAT), g_downloadsOk);
  } else if (g_downloadsOk > 0) {
    snprintf(text, sizeof(text), tr(STR_PODCAST_DOWNLOADED_FORMAT), g_downloadedTitle);
  }
  snprintf(g_summary, sizeof(g_summary), "%s%s%s", text, g_failures[0] && text[0] ? " " : "", g_failures);
}

}  // namespace

namespace sync {

void beginSession() {
  g_summary[0] = '\0';
  g_failures[0] = '\0';
  g_updateSummary[0] = '\0';
  g_downloadedTitle[0] = '\0';
  g_downloadsOk = g_downloadsFailed = g_downloadsStopped = 0;
  g_noNetwork = false;
  g_stopped = false;
  g_keptMark = 0;
  audio::podcast::Library::setAllocator(&psram, &free);
}

void noNetwork(const bool stopped) {
  g_noNetwork = true;
  g_stopped = stopped;
  buildSummary();
}

const char* lastSummary() {
  if (g_keptMark == kKeptMark) {
    g_keptMark = 0;
    g_keptSummary[sizeof(g_keptSummary) - 1] = '\0';
    snprintf(g_summary, sizeof(g_summary), "%s", g_keptSummary);
  }
  return g_summary;
}

void keepSummaryForRestart() {
  snprintf(g_keptSummary, sizeof(g_keptSummary), "%s", g_summary);
  g_keptMark = kKeptMark;
}

void updateFeeds(const net::Hooks* hooks) {
  // A feed's address (and its artwork's) can carry a private token: the downloader's log lines name the host only.
  const HttpDownloader::PrivateAddresses hidden;
  const HttpDownloader::AgentOverride agent(cf::about::userAgent());  // CrossFade's own requests
  audio::podcast::Library& lib = audio::podcast::Library::get();
  // Said before the index is touched: the screen paints its list one last time, then leaves it until this is done.
  net::Progress shown;
  shown.job = net::kJobFeeds;
  tell(hooks, shown);
  {
    RenderLock lock;  // the render task may be drawing the list from the index
    lib.load();
  }
  const int feeds = lib.feedCount();
  if (feeds == 0) {
    snprintf(g_updateSummary, sizeof(g_updateSummary), "%s", tr(STR_PODCAST_NO_FEEDS_SHORT));
    buildSummary();
    return;
  }
  using audio::podcast::Episode;
  using audio::podcast::FeedParser;
  constexpr int kScratch = audio::podcast::kKeepPerShow * 2;
  auto* slots = static_cast<Episode*>(psram(sizeof(Episode) * audio::podcast::kKeepPerShow));
  auto* scratch = static_cast<Episode*>(psram(sizeof(Episode) * kScratch));
  void* parserMem = psram(sizeof(FeedParser));
  if (!slots || !scratch || !parserMem) {
    free(slots);
    free(scratch);
    free(parserMem);
    snprintf(g_updateSummary, sizeof(g_updateSummary), "%s", tr(STR_PODCAST_UPDATE_FAILED));
    buildSummary();
    return;
  }
  FeedParser::setAllocator(
      &psram,
      [](void* p, const size_t n) -> void* {
        void* q = heap_caps_realloc(p, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        return q ? q : realloc(p, n);
      },
      &free);
  const int rowsBefore = lib.rowCount();
  int updated = 0;
  int failed = 0;
  bool cancel = false;
  shown.steps = feeds;
  // Copies: the index is rebuilt below, and feedUrl() points into it.
  char url[512];
  for (int i = 0; i < feeds && !cancel; i++) {
    snprintf(url, sizeof(url), "%s", lib.feedUrl(i));
    shown.step = i + 1;
    tell(hooks, shown);
    char host[64];
    hostOf(url, host, sizeof(host));
    if (!keepGoing(hooks)) {
      cancel = true;
      break;
    }
    if (!tlsMemoryOk()) {
      audio::log::line("podcasts: not enough memory for TLS (internal free %u)",
                       static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)));
      failed++;
      break;
    }
    auto* parser = new (parserMem) FeedParser(slots, audio::podcast::kKeepPerShow);
    size_t bytes = 0;
    bool xmlOk = true;
    const bool fetched = HttpDownloader::fetchUrl(url, [&](const uint8_t* data, const size_t len) {
      bytes += len;
      if (!keepGoing(hooks)) cancel = true;
      if (cancel) return false;
      xmlOk = parser->feed(reinterpret_cast<const char*>(data), len);
      return xmlOk;  // broken XML: stop, keep what was read
    });
    const bool complete = fetched && xmlOk && parser->finish();
    const int status = HttpDownloader::lastStatus();
    audio::log::line("podcasts: feed %s: HTTP %d, %u bytes, %d items, %d kept, %s", host, status,
                     static_cast<unsigned>(bytes), parser->itemsSeen(), parser->count(),
                     complete             ? "complete"
                     : parser->error()[0] ? parser->error()
                                          : "cut short");
    if (parser->count() > 0) {
      RenderLock lock;  // the index is rebuilt
      if (lib.storeFeed(url, parser->show(), slots, parser->count(), scratch, kScratch, parser->descriptions()) >= 0) {
        updated++;
      } else {
        failed++;
        noteFailure(host, tr(STR_PODCAST_WHY_CARD));
      }
    } else {
      failed++;
      // No connection at all (a name that does not exist, no route): status 0 or below. An answer that is not a
      // feed (a web page: a mistyped address often gives one) or any other HTTP status.
      char why[40];
      if (status <= 0) {
        snprintf(why, sizeof(why), "%s", tr(STR_PODCAST_WHY_NOT_FOUND));
      } else if (status == 200) {
        snprintf(why, sizeof(why), "%s", tr(STR_PODCAST_WHY_NOT_FEED));
      } else {
        snprintf(why, sizeof(why), "HTTP %d", status);
      }
      noteFailure(host, why);
    }
    parser->~FeedParser();
  }
  free(slots);
  free(scratch);
  free(parserMem);
  // New artwork, once per show (made into the small thumbnails when a list shows it).
  for (int s = 0; s < lib.showCount() && !cancel; s++) {
    const audio::podcast::ShowEntry& show = lib.show(s);
    if (show.rec.coverFile[0] || !show.rec.artwork[0]) continue;
    char path[200];
    lib.artworkPath(s, path, sizeof(path));
    if (!tlsMemoryOk()) break;
    const auto r = HttpDownloader::downloadToFile(
        show.rec.artwork, path,
        [&](size_t, size_t) {
          if (!keepGoing(hooks)) cancel = true;
        },
        &cancel);
    if (r == HttpDownloader::OK) {
      RenderLock lock;
      const char* name = strrchr(path, '/');
      lib.setCoverFetched(s, name ? name + 1 : path);
    }
    audio::log::line("podcasts: artwork for %s: %s", show.folder, r == HttpDownloader::OK ? "fetched" : "failed");
  }
  {
    RenderLock lock;
    lib.load();
  }
  char* summary = g_updateSummary;
  const int added = std::max(0, lib.rowCount() - rowsBefore);
  if (cancel) {
    snprintf(summary, sizeof(g_updateSummary), "%s", tr(STR_PODCAST_CANCELLED));
  } else if (updated == 0) {
    snprintf(summary, sizeof(g_updateSummary), "%s", tr(STR_PODCAST_UPDATE_FAILED));
  } else if (failed > 0) {
    snprintf(summary, sizeof(g_updateSummary), tr(STR_PODCAST_UPDATED_SOME_FORMAT), updated, updated + failed, added);
  } else {
    snprintf(summary, sizeof(g_updateSummary), tr(STR_PODCAST_UPDATED_FORMAT), updated, added);
  }
  buildSummary();
}


bool download(const net::DownloadRef& ref, const net::Hooks* hooks) {
  // An episode's address can carry the feed's private token: the downloader's log lines name the host only.
  const HttpDownloader::PrivateAddresses hidden;
  const HttpDownloader::AgentOverride agent(cf::about::userAgent());  // CrossFade's own requests
  audio::podcast::Library& lib = audio::podcast::Library::get();
  if (!lib.loaded()) {
    RenderLock lock;
    lib.load();
  }
  // The app's Downloading group says which one comes in now; one cancelled meanwhile (its X) is skipped.
  {
    RenderLock lock;
    if (!downloads::list().began(ref.folder, ref.id)) return false;
    downloads::save();
  }
  int row = -1;
  for (int s = 0; s < lib.showCount(); s++) {
    if (strcmp(lib.show(s).folder, ref.folder) == 0) row = lib.findRow(static_cast<uint16_t>(s), ref.id);
  }
  audio::podcast::Episode* e = static_cast<audio::podcast::Episode*>(psram(sizeof(audio::podcast::Episode)));
  char path[256];
  if (e) new (e) audio::podcast::Episode();
  if (!e || row < 0 || !lib.readEpisode(row, *e) || !lib.audioPath(row, path, sizeof(path))) {
    free(e);
    g_downloadsFailed++;
    {
      RenderLock lock;
      downloads::list().finished(ref.folder, ref.id, dl::Outcome::Failed, false);
      downloads::save();
    }
    buildSummary();
    return false;
  }
  net::Progress shown;
  shown.job = net::kJobDownloads;
  shown.download = ref;
  const uint32_t have = lib.row(row).partBytes;
  shown.percent = e->sizeBytes > 0 ? static_cast<int>(std::min<uint64_t>(99, static_cast<uint64_t>(have) * 100 / e->sizeBytes)) : -1;
  tell(hooks, shown);
  bool cancel = false;
  bool sessionStopped = false;  // the app was left, or a play was asked for: this one pauses
  bool cancelledOne = false;    // its X: it goes, its part too
  uint32_t done = have;
  uint32_t total = e->sizeBytes;
  const auto onProgress = [&](const size_t d, const size_t t) {
    done = static_cast<uint32_t>(d);
    if (t > 0) total = static_cast<uint32_t>(t);
    shown.percent = total > 0 ? static_cast<int>(std::min<uint64_t>(99, static_cast<uint64_t>(done) * 100 / total)) : -1;
    tell(hooks, shown);
    // Between two chunks the app's list takes its input (keepGoing pumps it).
    if (!keepGoing(hooks)) {
      sessionStopped = true;
      cancel = true;
    } else if (hooks && hooks->stopDownload && hooks->stopDownload(hooks->context)) {
      cancelledOne = true;
      cancel = true;
    }
  };
#ifdef SIMULATOR
  // No network there: the episode "comes in" over CF_SIM_DOWNLOAD_MS (8 s for a whole one, by default) into
  // "<file>.part", as the real downloader writes it: a stop keeps the part and the next try goes on from it, so every
  // row state (queued, the percentage, paused at 40 %, play) can be looked at. Nothing of this is in the device build.
  HttpDownloader::DownloadError r = HttpDownloader::OK;
  {
    const char* ms = getenv("CF_SIM_DOWNLOAD_MS");
    const unsigned long wholeMs = ms ? std::max(1ul, strtoul(ms, nullptr, 10)) : 8000ul;
    const uint32_t simTotal = e->sizeBytes > 0 ? e->sizeBytes : 40000;
    const uint32_t step = std::max<uint32_t>(1, static_cast<uint32_t>(static_cast<uint64_t>(simTotal) * 20 / wholeMs));
    char part[264];
    snprintf(part, sizeof(part), "%s.part", path);
    uint32_t at = std::min(have, simTotal);
    // CF_SIM_DOWNLOAD_FAIL_AT=<percent>: the first try of this run that gets there fails as a dropped connection
    // does (its part kept), to look at a paused row beside running ones.
    static bool failedOnce = false;
    const char* failAt = getenv("CF_SIM_DOWNLOAD_FAIL_AT");
    const uint32_t failBytes =
        failAt && !failedOnce
            ? static_cast<uint32_t>(static_cast<uint64_t>(simTotal) * strtoul(failAt, nullptr, 10) / 100)
            : UINT32_MAX;
    bool dropped = false;
    HalFile pf = Storage.open(part, O_WRONLY | O_CREAT);
    while (at < simTotal && !cancel) {
      delay(20);
      at = std::min(simTotal, at + step);
      if (pf) pf.truncate(at);
      onProgress(at, simTotal);
      if (at >= failBytes) {
        failedOnce = true;
        dropped = true;
        break;
      }
    }
    if (pf) pf.close();
    if (dropped) {
      r = HttpDownloader::HTTP_ERROR;
    } else if (cancel) {
      r = HttpDownloader::ABORTED;
    } else {
      Storage.remove(part);
      HalFile f = Storage.open(path, O_WRONLY | O_CREAT | O_TRUNC);
      const uint8_t zeros[64] = {};
      if (f) {
        f.write(zeros, sizeof(zeros));
        f.close();
      } else {
        r = HttpDownloader::FILE_ERROR;
      }
    }
  }
#else
  HttpDownloader::DownloadError r = HttpDownloader::HTTP_ERROR;
  if (tlsMemoryOk()) {
    r = HttpDownloader::downloadToFileResumable(e->url, path, onProgress, &cancel);
  } else {
    audio::log::line("podcasts: not enough memory for TLS (internal free %u, largest %u)",
                     static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
                     static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)));
  }
#endif
  const bool ok = r == HttpDownloader::OK;
  bool cancelled = false;
  bool partKept = false;
  {
    RenderLock lock;  // the render task may be drawing the list from these rows and the group
    // Its X was tapped while it came in (or just as it ended): the transfer has stopped and closed its file, so the
    // part (or the file) goes now, as the X promised.
    cancelled = downloads::takeCancelled(ref.folder, ref.id);
    if (cancelled) {
      lib.deleteDownload(row);
    } else {
      lib.refreshDownload(row);
    }
    partKept = (lib.row(row).flags & audio::podcast::Row::kPartial) != 0;
    downloads::list().finished(ref.folder, ref.id,
                               ok               ? dl::Outcome::Done
                               : sessionStopped ? dl::Outcome::Interrupted
                                                : dl::Outcome::Failed,
                               partKept);
    downloads::save();
  }
  audio::log::line("podcasts: download %s: %d (HTTP %d, %u of %u bytes)%s", e->file, static_cast<int>(r),
                   HttpDownloader::lastStatus(), static_cast<unsigned>(done), static_cast<unsigned>(total),
                   cancelled        ? ", cancelled: part deleted"
                   : sessionStopped ? ", paused"
                                    : "");
  if (ok && !cancelled) {
    g_downloadsOk++;
    snprintf(g_downloadedTitle, sizeof(g_downloadedTitle), "%s", e->title);
  } else if (cancelled || cancelledOne) {
    // Its X: nothing to say at the foot of the list (the row has gone).
  } else if ((r == HttpDownloader::ABORTED && sessionStopped) || partKept) {
    // Paused (the session stopped, or the connection dropped with a part kept): it goes on from there next time.
    g_downloadsStopped++;
  } else {
    g_downloadsFailed++;
  }
  free(e);
  buildSummary();
  return ok && !cancelled;
}

}  // namespace sync

// --- The driver ---------------------------------------------------------------------------------------------------

namespace {
// Read by render() (the render task); set by the app while no session runs.
PodcastSyncActivity::Host g_host;
}  // namespace

void PodcastSyncActivity::setHost(const Host& host) { g_host = host; }

PodcastSyncActivity::PodcastSyncActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, const char* show,
                                         const uint8_t arg)
    : Activity("PodcastSync", renderer, mappedInput), arg_(arg) {
  snprintf(show_, sizeof(show_), "%s", show ? show : "");
}

void PodcastSyncActivity::onEnter() {
  Activity::onEnter();
  requestUpdate();
}

bool PodcastSyncActivity::keepGoing(void* self) {
  auto* a = static_cast<PodcastSyncActivity*>(self);
  a->pumpInput();
  return !a->stopAll_;
}

bool PodcastSyncActivity::stopDownload(void* self) {
  auto* a = static_cast<PodcastSyncActivity*>(self);
  const bool stop = a->stopOne_;
  a->stopOne_ = false;
  return stop;
}

void PodcastSyncActivity::apply(const uint8_t ask) {
  if (ask & kStopSession) stopAll_ = true;
  if (ask & kStopRunning) stopOne_ = true;
  if (ask & kRedraw) {
    lastPaint_ = millis();
    requestUpdate(true);
  }
}

// Called between two chunks of a transfer and between the session's steps (main task, no lock held): the app's list
// gets its input as AppActivity would give it (Back and the home gesture on the release; Down, Tap and Up of a
// touch). Without a host (the app has gone) Back and the home gesture stop the session.
void PodcastSyncActivity::pumpInput() {
#ifdef SIMULATOR
  display.presentIfNeeded();
  SimShot::tick();
  gpio.beginFrame();
#endif
  mappedInput.update(true);
  uint8_t ask = 0;
  // On the release: a press handled here would leave its release to the app's screen as a stray Back.
  const bool home = mappedInput.wasHomeGesture();
  if (mappedInput.wasReleased(MappedInputManager::Button::Back) || home) {
    if (g_host.back) {
      RenderLock lock(*this);
      psram::Scope psramFirst;  // as for the touches below
      ask |= g_host.back(g_host.context, home);
    } else {
      ask |= kStopSession;
    }
  }
  struct Event {
    apps::AppTouch kind;
    int x;
    int y;
  };
  Event events[3];
  int count = 0;
  int x = 0;
  int y = 0;
  if (mappedInput.wasScreenTouchPressed(x, y)) {
    touchActive_ = true;
    touchX_ = x;
    touchY_ = y;
    events[count++] = {apps::AppTouch::Down, x, y};
  }
  if (touchActive_ && mappedInput.isScreenTouchHeld(x, y)) {
    touchX_ = x;
    touchY_ = y;
  }
  if (touchActive_ && mappedInput.wasScreenTapped(x, y)) events[count++] = {apps::AppTouch::Tap, x, y};
  if (touchActive_ && mappedInput.wasScreenTouchReleased()) {
    touchActive_ = false;
    events[count++] = {apps::AppTouch::Up, touchX_, touchY_};
  }
  // The home gesture's own stroke is not a swipe on the list (AppActivity never gets it either).
  if (count > 0 && g_host.touch && !home) {
    RenderLock lock(*this);
    // What the list allocates meanwhile (its rows, an open row's text) goes to PSRAM: the internal RAM is the TLS
    // transfer's.
    psram::Scope psramFirst;
    for (int i = 0; i < count; i++) {
      ask |= g_host.touch(g_host.context, static_cast<uint8_t>(events[i].kind), events[i].x, events[i].y);
    }
  }
  apply(ask);
}

void PodcastSyncActivity::progress(void* self, const net::Progress& p) {
  auto* a = static_cast<PodcastSyncActivity*>(self);
  // A new step (another job, another episode) is shown at once; a percentage at most every 3 s (each repaint drives
  // the panel again).
  const bool step = !a->shownOnce_ || p.job != a->shown_.job || p.step != a->shown_.step ||
                    p.download.id != a->shown_.download.id ||
                    strncmp(p.download.folder, a->shown_.download.folder, sizeof(p.download.folder)) != 0;
  if (!step && millis() - a->lastPaint_ < 3000) return;
  a->shown_ = p;
  a->shownOnce_ = true;
  a->lastPaint_ = millis();
  if (g_host.progress) {
    RenderLock lock(*a);
    g_host.progress(g_host.context, p);
  }
  // The feeds rebuild the index the list is drawn from: the list is painted once before they start (and the paint
  // has landed before anything changes), then left alone until they are done.
  if (p.job == net::kJobFeeds) {
    if (p.step == 0) a->requestUpdateAndWait();
    return;
  }
  a->requestUpdate(true);
}

// From net::run() as the session ends, before its restart (main task, no lock held).
void PodcastSyncActivity::ending(void* self, net::Return& out) {
  auto* a = static_cast<PodcastSyncActivity*>(self);
  if (!g_host.ending) return;
  RenderLock lock(*a);
  g_host.ending(g_host.context, out);
}

void PodcastSyncActivity::loop() {
  if (started_) return;
  started_ = true;
  net::Hooks hooks;
  hooks.context = this;
  hooks.keepGoing = &PodcastSyncActivity::keepGoing;
  hooks.stopDownload = &PodcastSyncActivity::stopDownload;
  hooks.progress = &PodcastSyncActivity::progress;
  hooks.ending = &PodcastSyncActivity::ending;
  // Does not return when the session ends in its restart.
  net::run(net::Screen::Podcasts, &hooks, show_, arg_);
  finish();
}

void PodcastSyncActivity::render(RenderLock&&) {
  // kPaintNone: the app leaves the panel as it is (the feeds are changing what the list is drawn from).
  const uint8_t paint = g_host.paint ? g_host.paint(g_host.context) : kPaintNone;
  if (paint == kPaintNone) return;
  renderer.displayBuffer(paint == kPaintFull ? HalDisplay::HALF_REFRESH : HalDisplay::FAST_REFRESH);
}

}  // namespace apps::podcasts

#endif  // CROSSFADE_AUDIO
