#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include <Arduino.h>
#include <HalStorage.h>
#include <I18n.h>
#include <Logging.h>
#include <PsramAlloc.h>
#include <esp_heap_caps.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>

#include "EarbudTurn.h"
#include "PodcastDownloads.h"
#include "PodcastSync.h"
#include "activities/RenderLock.h"
#include "apps/App.h"
#include "apps/AudioApps.h"
#include "audio/AudioLog.h"
#include "audio/AudioPlayer.h"
#include "audio/PodcastFeed.h"
#include "audio/PodcastLibrary.h"
#include "audio/PodcastUpdate.h"
#include "crossfade/about/CfVersion.h"
#include "network/HttpDownloader.h"
#include "network/NetSession.h"
#include "radio/BackgroundTask.h"
#include "radio/CardDownload.h"
#include "radio/DownloadRules.h"
#include "radio/FastDownload.h"
#include "radio/RadioTypes.h"
#if CF_RADIO
#include "audio/AudioOutput.h"
#include "audio/LeAudioLink.h"
#include "leaudio/LeAudioRadio.h"
#endif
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

// 7a-18: the session's words, in PSRAM (made on first use): 860 bytes of internal RAM for good until then.
struct Texts {
  char summary[340] = {};
  // Which feeds could not be read in the last update, and why ("feex: address not found; ..."): shown after the
  // summary.
  char failures[200] = {};
  // The last download that came in, and what Update said.
  char downloadedTitle[160] = {};
  char updateSummary[160] = {};
};
void* psram(size_t n);
Texts& texts() {
  static Texts* t = nullptr;
  if (!t) {
    void* mem = psram(sizeof(Texts));
    if (!mem) std::abort();  // under 1 KB of PSRAM: never short in practice
    t = new (mem) Texts();
  }
  return *t;
}
#define g_summary (texts().summary)
#define g_failures (texts().failures)
#define g_downloadedTitle (texts().downloadedTitle)
#define g_updateSummary (texts().updateSummary)
// The summary, kept across the restart that ends a session (RTC memory is not cleared by a restart).
constexpr uint32_t kKeptMark = 0x506F6453u;
RTC_NOINIT_ATTR uint32_t g_keptMark;
RTC_NOINIT_ATTR char g_keptSummary[340];
// The downloads of one session: how they ended.
int g_downloadsOk = 0;
int g_downloadsFailed = 0;
int g_downloadsStopped = 0;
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

// 7a-15: a show's artwork is a picture; larger than this it is not kept.
constexpr uint64_t kArtworkMax = 8 * 1024 * 1024;

// 7a-15: a feed read on the radio's network code (radio/CardDownload.h), parsed as its bytes come.
struct FeedRead {
  const net::Hooks* hooks = nullptr;
  audio::podcast::FeedParser* parser = nullptr;
  size_t bytes = 0;
  bool xmlOk = true;
  bool cancel = false;
  // rc3: the answer's version (its ETag and Last-Modified), kept for the next update once the read is stored.
  char etag[72] = "";
  char modified[40] = "";
  // rc3b: the status line says "Connecting…" until the first feed answers; then this step is shown (0: nothing to do).
  net::Progress* shown = nullptr;
  int stepOnHead = 0;
  void (*tell)(const net::Progress& p) = nullptr;
};

bool feedCancel(void* ctx) {
  FeedRead& f = *static_cast<FeedRead*>(ctx);
  if (!f.cancel && !keepGoing(f.hooks)) f.cancel = true;
  return f.cancel;
}

bool feedBody(void* ctx, const uint8_t* p, const size_t n) {
  FeedRead& f = *static_cast<FeedRead*>(ctx);
  f.bytes += n;
  const bool more = f.parser->feed(reinterpret_cast<const char*>(p), n);
  f.xmlOk = f.parser->error()[0] == '\0';
  return more;  // broken XML: stop, keep what was read; rc3: or everything new was read (FeedParser::stopped())
}

void feedHead(void* ctx, const radio::card::Answer& a) {
  FeedRead& f = *static_cast<FeedRead*>(ctx);
  snprintf(f.etag, sizeof(f.etag), "%s", a.etag);
  snprintf(f.modified, sizeof(f.modified), "%s", a.lastModified);
  if (f.shown && f.tell && f.stepOnHead > 0) {
    f.shown->step = f.stepOnHead;
    f.tell(*f.shown);
    f.stepOnHead = 0;
  }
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
    const bool onRadio = radio::card::available();
    if (!onRadio && !tlsMemoryOk()) {
      audio::log::line("podcasts: not enough memory for TLS (internal free %u)",
                       static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)));
      failed++;
      break;
    }
    auto* parser = new (parserMem) FeedParser(slots, audio::podcast::kKeepPerShow);
    size_t bytes = 0;
    bool xmlOk = true;
    bool fetched = false;
    int status = 0;
    if (onRadio) {
      // 7a-15: on the radio's Wi-Fi beside the earbud link (radio/CardDownload.h), parsed as it comes.
      FeedRead read;
      read.hooks = hooks;
      read.parser = parser;
      radio::card::Fetch f;
      f.url = url;
      f.ctx = &read;
      f.cancel = &feedCancel;
      f.body = &feedBody;
      const radio::card::Outcome o = radio::card::fetch(f);
      bytes = read.bytes;
      xmlOk = read.xmlOk;
      cancel = cancel || read.cancel;
      fetched = o.result == radio::card::Result::Done;
      status = o.httpStatus;
      // Not the feed's fault: the rest is not tried now (as the memory check above does on the other path).
      using radio::card::Result;
      if (o.result == Result::LowMemory || o.result == Result::Busy || o.result == Result::NoWifi) {
        audio::log::line("podcasts: feed %s: not read (%s: %s)", host, radio::card::resultName(o.result), o.reason);
        parser->~FeedParser();
        failed++;
        break;
      }
    } else {
      fetched = HttpDownloader::fetchUrl(url, [&](const uint8_t* data, const size_t len) {
        bytes += len;
        if (!keepGoing(hooks)) cancel = true;
        if (cancel) return false;
        xmlOk = parser->feed(reinterpret_cast<const char*>(data), len);
        return xmlOk;  // broken XML: stop, keep what was read
      });
      status = HttpDownloader::lastStatus();
    }
    const bool complete = fetched && xmlOk && parser->finish();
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
    bool fetchedArt = false;
    if (radio::card::available()) {
      // 7a-15: on the radio's Wi-Fi, as the feeds.
      radio::card::Request rq;
      rq.url = show.rec.artwork;
      rq.path = path;
      rq.resume = false;
      rq.maxBytes = kArtworkMax;
      rq.ctx = const_cast<net::Hooks*>(hooks);
      rq.cancel = [](void* h) { return !keepGoing(static_cast<const net::Hooks*>(h)); };
      const radio::card::Outcome o = radio::card::download(rq);
      cancel = o.result == radio::card::Result::Cancelled;
      fetchedArt = o.result == radio::card::Result::Done;
      if (o.result == radio::card::Result::LowMemory) break;
    } else {
      if (!tlsMemoryOk()) break;
      const auto r = HttpDownloader::downloadToFile(
          show.rec.artwork, path,
          [&](size_t, size_t) {
            if (!keepGoing(hooks)) cancel = true;
          },
          &cancel);
      fetchedArt = r == HttpDownloader::OK;
    }
    if (fetchedArt) {
      RenderLock lock;
      const char* name = strrchr(path, '/');
      lib.setCoverFetched(s, name ? name + 1 : path);
    }
    audio::log::line("podcasts: artwork for %s: %s", show.folder, fetchedArt ? "fetched" : "failed");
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
  bool ok = false;
  bool aborted = false;  // stopped by the session or its X, not by the network
  int status = 0;
  char how[80] = "";
  if (radio::card::available()) {
    // 7a-15: on the radio's Wi-Fi beside the earbud link (radio/CardDownload.h; in the simulator its stand-in): the
    // part on the card is gone on from, and kept when this try stops or fails.
    const auto stop = [&]() {
      if (!cancel) {
        if (!keepGoing(hooks)) {
          sessionStopped = true;
          cancel = true;
        } else if (hooks && hooks->stopDownload && hooks->stopDownload(hooks->context)) {
          cancelledOne = true;
          cancel = true;
        }
      }
      return cancel;
    };
    struct Calls {
      decltype(stop)* stopFn;
      decltype(onProgress)* progressFn;
    } calls{&stop, &onProgress};
    radio::card::Request rq;
    rq.url = e->url;
    rq.path = path;
    rq.resume = true;
    rq.ctx = &calls;
    rq.cancel = [](void* c) { return (*static_cast<Calls*>(c)->stopFn)(); };
    rq.progress = [](void* c, const uint64_t got, const uint64_t whole) {
      (*static_cast<Calls*>(c)->progressFn)(static_cast<size_t>(got), static_cast<size_t>(whole));
    };
    const radio::card::Outcome o = radio::card::download(rq);
    ok = o.result == radio::card::Result::Done;
    aborted = o.result == radio::card::Result::Cancelled;
    status = o.httpStatus;
    snprintf(how, sizeof(how), "%s%s%s", radio::card::resultName(o.result), o.reason[0] ? ": " : "", o.reason);
  } else {
#ifndef SIMULATOR
    HttpDownloader::DownloadError r = HttpDownloader::HTTP_ERROR;
    if (tlsMemoryOk()) {
      r = HttpDownloader::downloadToFileResumable(e->url, path, onProgress, &cancel);
    } else {
      audio::log::line("podcasts: not enough memory for TLS (internal free %u, largest %u)",
                       static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
                       static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)));
    }
    ok = r == HttpDownloader::OK;
    aborted = r == HttpDownloader::ABORTED;
    status = HttpDownloader::lastStatus();
    snprintf(how, sizeof(how), "%d", static_cast<int>(r));
#endif
  }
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
  audio::log::line("podcasts: download %s: %s (HTTP %d, %u of %u bytes)%s", e->file, how, status,
                   static_cast<unsigned>(done), static_cast<unsigned>(total),
                   cancelled        ? ", cancelled: part deleted"
                   : sessionStopped ? ", paused"
                                    : "");
  if (ok && !cancelled) {
    g_downloadsOk++;
    snprintf(g_downloadedTitle, sizeof(g_downloadedTitle), "%s", e->title);
  } else if (cancelled || cancelledOne) {
    // Its X: nothing to say at the foot of the list (the row has gone).
  } else if ((aborted && sessionStopped) || partKept) {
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

// --- 7a-18: the jobs on the download task --------------------------------------------------------------------------

namespace work {
namespace {

using audio::podcast::Episode;
using audio::podcast::FeedParser;
using audio::podcast::Library;

// What the download task and the main task share (PSRAM: made once, kept).
struct Work {
  std::atomic<bool> wanted{false};
  std::atomic<bool> busy{false};
  std::atomic<bool> stopOne{false};
  std::atomic<uint8_t> jobs{0};  // waiting for the task's next turn
  std::atomic<uint32_t> version{0};
  std::atomic<uint32_t> leftS{radio::dl::kUnknown};
  portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
  net::Progress progress{};  // under lock
  // The download task's: the speed of the episode coming in.
  radio::dl::RateMeter rate;
  radio::dl::Mode rateMode = radio::dl::Mode::BesideBluetooth;
  uint64_t lastHave = 0;
  bool firstProgress = false;
  // The main task's.
  bool started = false;      // the list was read at start-up
  uint32_t quietSinceMs = 0;  // since when nothing has played with an episode waiting for the audio
  bool resumeAfter = false;  // Update paused what played: it plays on at the end
  turn::EarbudTurn earbuds;  // rc3: the earbud search's 5 s after an Update tap (EarbudTurn.h)
  turn::SearchHold hold;     // rc3b: the player screen's connect held while the update runs
  void (*watchFn)(void*) = nullptr;
  void* watchCtx = nullptr;
};
Work* g_work = nullptr;

Work& w() {
  if (!g_work) {
    void* mem = psram(sizeof(Work));
    if (!mem) std::abort();  // a few hundred bytes of PSRAM: never short in practice
    g_work = new (mem) Work();
  }
  return *g_work;
}

void setProgress(const net::Progress& p) {
  Work& x = w();
  taskENTER_CRITICAL(&x.lock);
  x.progress = p;
  taskEXIT_CRITICAL(&x.lock);
}

// Main task, the render lock held: the list on screen follows what changed.
void changed() {
  Work& x = w();
  x.version.fetch_add(1);
  if (x.watchFn) x.watchFn(x.watchCtx);
}

// 7a-20: a play stopped an episode during this run (as the transfer saw it): what is left waits for the audio, even
// when the play is over by the time the run ends (7a-19 looked again at the end, and a play that failed at once left
// the rest paused instead).
std::atomic<bool> g_stoppedForAudio{false};

// Play wins, and sleep: what runs stops at its next piece.
bool stopNow() { return radio::bg::sleepAsked() || radio::bg::audioWanted(); }

// --- An episode ---
struct Next {
  bool found = false;  // one was queued
  bool ready = false;  // its record and path were read
  net::DownloadRef ref{};
  Episode* e = nullptr;  // PSRAM, the caller's
  char path[256] = "";
  uint32_t have = 0;
  int left = 0;  // rc3: episodes of the group still to come in, this one with them (the status line's count)
};

// Main task: the first queued episode begins (the group says it comes in), its address and file read from the index.
void takeNext(void* ctx) {
  Next& n = *static_cast<Next*>(ctx);
  RenderLock lock;
  Library& lib = Library::get();
  if (!lib.loaded()) lib.load();
  dl::List& list = downloads::list();
  const int i = list.nextQueued();
  if (i < 0) return;
  n.found = true;
  n.ref = list.at(i).ref;
  list.began(n.ref.folder, n.ref.id);
  downloads::save();
  for (int k = 0; k < list.count(); k++) {
    const dl::State st = list.stateAt(k);
    n.left += st == dl::State::Queued || st == dl::State::Running ? 1 : 0;
  }
  int row = -1;
  for (int s = 0; s < lib.showCount(); s++) {
    if (strcmp(lib.show(s).folder, n.ref.folder) == 0) row = lib.findRow(static_cast<uint16_t>(s), n.ref.id);
  }
  new (n.e) Episode();
  n.ready = row >= 0 && lib.readEpisode(row, *n.e) && lib.audioPath(row, n.path, sizeof(n.path));
  n.have = row >= 0 ? lib.row(row).partBytes : 0;
  if (!n.ready) {
    list.finished(n.ref.folder, n.ref.id, dl::Outcome::Failed, false);
    downloads::save();
    g_downloadsFailed++;
    buildSummary();
  }
  changed();
}

struct Ended {
  const Next* next = nullptr;
  radio::card::Outcome o;
  bool stopped = false;  // play wins, or sleep: it pauses
};

// Main task: the row's flags as the card has them now, and the group's state.
void endEpisode(void* ctx) {
  Ended& d = *static_cast<Ended*>(ctx);
  const net::DownloadRef& ref = d.next->ref;
  RenderLock lock;
  Library& lib = Library::get();
  int row = -1;
  for (int s = 0; s < lib.showCount(); s++) {
    if (strcmp(lib.show(s).folder, ref.folder) == 0) row = lib.findRow(static_cast<uint16_t>(s), ref.id);
  }
  // Its X was tapped while it came in (or just as it ended): the transfer has stopped and closed its file, so the
  // part (or the file) goes now, as the X promised.
  const bool cancelled = downloads::takeCancelled(ref.folder, ref.id);
  bool partKept = false;
  if (row >= 0) {
    if (cancelled) {
      lib.deleteDownload(row);
    } else {
      lib.refreshDownload(row);
    }
    partKept = (lib.row(row).flags & audio::podcast::Row::kPartial) != 0;
  }
  using radio::card::Result;
  const Result r = d.o.result;
  const bool ok = r == Result::Done;
  // Not the episode's fault, and it passes (no network now, internal RAM short for a moment, the network busy): it
  // pauses with its part, as a stop does, and reads so ("Download stopped. It goes on from there next time.").
  const bool passing = r == Result::NoWifi || r == Result::LowMemory || r == Result::Busy;
  downloads::list().finished(ref.folder, ref.id,
                             ok                         ? dl::Outcome::Done
                             : d.stopped || passing     ? dl::Outcome::Interrupted
                                                        : dl::Outcome::Failed,
                             partKept);
  if (passing && !d.stopped) {
    // The run stops here; what it left pauses (sessionEnded() at its end).
    g_downloadsStopped++;
  } else if (ok && !cancelled) {
    g_downloadsOk++;
    snprintf(g_downloadedTitle, sizeof(g_downloadedTitle), "%s", d.next->e->title);
  } else if (cancelled) {
    // Its X: nothing to say at the foot of the list (the row has gone).
  } else if (d.stopped || partKept) {
    g_downloadsStopped++;
  } else {
    g_downloadsFailed++;
  }
  downloads::save();
  buildSummary();
  changed();
}

void onEpisodeProgress(const uint64_t have, const uint64_t total) {
  Work& x = w();
  net::Progress p;
  taskENTER_CRITICAL(&x.lock);
  p = x.progress;
  taskEXIT_CRITICAL(&x.lock);
  p.percent = total > 0 ? static_cast<int>(std::min<uint64_t>(99, have * 100 / total)) : -1;
  setProgress(p);
  // The speed of the last seconds; Bluetooth turned off for speed starts the measure again.
  const uint32_t now = millis();
  const radio::dl::Mode mode = radio::fast::modeNow();
  if (!x.rate.running() || mode != x.rateMode) {
    x.rate.restart(now);
    x.rateMode = mode;
  } else if (!x.firstProgress && have >= x.lastHave) {
    x.rate.add(have - x.lastHave, now);
  }
  x.firstProgress = false;
  x.lastHave = have;
  x.leftS.store(x.rate.known(now) && total > have
                    ? radio::dl::secondsLeft(total - have, x.rate.bytesPerSecond(now))
                    : radio::dl::kUnknown);
}

// The download task: the queued episodes, oldest first (ones queued meanwhile too). False: stopped (play wins, sleep)
// or the network is not to be had now.
bool runDownloads() {
  Work& x = w();
  Episode* e = static_cast<Episode*>(psram(sizeof(Episode)));
  if (!e) return true;
  bool go = true;
  int ordinal = 0;  // rc3: this run's episodes so far, for "Downloading episodes (1 of 2)"
  while (go && !stopNow()) {
    Next n;
    n.e = e;
    radio::bg::onMain(&takeNext, &n);
    if (!n.found) break;
    if (!n.ready) continue;
    x.stopOne.store(false);
    net::Progress p;
    p.job = net::kJobDownloads;
    p.download = n.ref;
    ordinal++;
    p.step = ordinal;
    p.steps = ordinal - 1 + std::max(1, n.left);
    p.percent = e->sizeBytes > 0 ? static_cast<int>(std::min<uint64_t>(99, uint64_t{n.have} * 100 / e->sizeBytes)) : -1;
    setProgress(p);
    x.rate.stop();
    x.firstProgress = true;
    x.leftS.store(radio::dl::kUnknown);
    // An episode's address can carry the feed's private token: the log names the host only (CardDownload.cpp).
    radio::card::Request rq;
    rq.url = e->url;
    rq.path = n.path;
    rq.resume = true;
    rq.cancel = [](void*) {
      if (radio::bg::audioWanted() && !radio::bg::sleepAsked()) g_stoppedForAudio.store(true);  // 7a-20
      return stopNow() || w().stopOne.load();
    };
    rq.progress = [](void*, const uint64_t have, const uint64_t total) { onEpisodeProgress(have, total); };
    Ended d;
    d.next = &n;
    d.o = radio::card::download(rq);
    d.stopped = d.o.result == radio::card::Result::Cancelled && !x.stopOne.load();
    audio::log::line("podcasts: download %s: %s%s%s (%s, HTTP %d, %llu of %llu bytes)", e->file,
                     radio::card::resultName(d.o.result), d.o.reason[0] ? ": " : "", d.o.reason,
                     radio::dl::modeName(d.o.mode), d.o.httpStatus, static_cast<unsigned long long>(d.o.bytes),
                     static_cast<unsigned long long>(d.o.total));
    radio::bg::onMain(&endEpisode, &d);
    using radio::card::Result;
    if (d.stopped || d.o.result == Result::NoWifi || d.o.result == Result::LowMemory || d.o.result == Result::Busy) {
      go = false;
    }
  }
  free(e);
  x.leftS.store(radio::dl::kUnknown);
  return go && !stopNow();
}

// --- Update ---
struct Feeds {
  char (*urls)[512] = nullptr;  // PSRAM
  int count = 0;
  int rowsBefore = 0;
  bool none = false;  // no subscriptions at all
};

void beginUpdate(void* ctx) {
  Feeds& f = *static_cast<Feeds*>(ctx);
  RenderLock lock;
  Library& lib = Library::get();
  lib.load();
  changed();  // the index read again: the list's rows are made again from it
  f.rowsBefore = lib.rowCount();
  f.count = lib.feedCount();
  f.none = f.count == 0;
  if (f.count == 0) return;
  f.urls = static_cast<char(*)[512]>(psram(sizeof(char[512]) * static_cast<size_t>(f.count)));
  if (!f.urls) {
    f.count = 0;
    return;
  }
  for (int i = 0; i < f.count; i++) snprintf(f.urls[i], sizeof(f.urls[i]), "%s", lib.feedUrl(i));
}

struct Store {
  const char* url = nullptr;
  FeedParser* parser = nullptr;
  Episode* slots = nullptr;
  Episode* scratch = nullptr;
  int scratchCount = 0;
  bool stored = false;
};

void storeFeed(void* ctx) {
  Store& st = *static_cast<Store*>(ctx);
  RenderLock lock;
  st.stored = Library::get().storeFeed(st.url, st.parser->show(), st.slots, st.parser->count(), st.scratch,
                                       st.scratchCount, st.parser->descriptions()) >= 0;
  changed();
}

// rc3: what a show's update knows before its read (main task): its saved episodes and its feed's version at the last
// complete read.
struct Prep {
  const char* url = nullptr;
  audio::podcast::Known* known = nullptr;
  int cap = 0;
  Episode* scratch = nullptr;
  int scratchCount = 0;
  int knownCount = 0;
  char etag[72] = "";
  char modified[40] = "";
};

void prepFeed(void* ctx) {
  Prep& p = *static_cast<Prep*>(ctx);
  RenderLock lock;
  Library& lib = Library::get();
  p.knownCount = lib.knownEpisodes(p.url, p.known, p.cap, p.scratch, p.scratchCount);
  lib.feedVersion(p.url, p.etag, sizeof(p.etag), p.modified, sizeof(p.modified));
}

// rc3: the feed's version kept (or forgotten: both "") once its read is stored.
struct Version {
  const char* url = nullptr;
  const char* etag = "";
  const char* modified = "";
};

void setVersion(void* ctx) {
  const Version& v = *static_cast<Version*>(ctx);
  RenderLock lock;
  Library::get().setFeedVersion(v.url, v.etag, v.modified);
}

struct Art {
  int show = -1;
  char url[512] = "";
  char path[200] = "";
  char folder[64] = "";
  bool fetched = false;
};

// Main task: the next show with artwork to fetch, from show `from` on.
void nextArt(void* ctx) {
  Art& a = *static_cast<Art*>(ctx);
  RenderLock lock;
  Library& lib = Library::get();
  const int from = a.show + 1;
  a.show = -1;
  for (int s = from; s < lib.showCount(); s++) {
    const audio::podcast::ShowEntry& show = lib.show(s);
    if (show.rec.coverFile[0] || !show.rec.artwork[0]) continue;
    a.show = s;
    snprintf(a.url, sizeof(a.url), "%s", show.rec.artwork);
    snprintf(a.folder, sizeof(a.folder), "%s", show.folder);
    lib.artworkPath(s, a.path, sizeof(a.path));
    return;
  }
}

void artFetched(void* ctx) {
  Art& a = *static_cast<Art*>(ctx);
  RenderLock lock;
  const char* name = strrchr(a.path, '/');
  Library::get().setCoverFetched(a.show, name ? name + 1 : a.path);
  changed();
}

struct UpdateEnd {
  bool noFeeds = false;
  int rowsBefore = 0;
  int newEpisodes = 0;  // rc3: episodes the shows did not have, as stored
  int updated = 0;
  int failed = 0;
  bool cancel = false;
  bool passing = false;  // stopped for a reason that passes (internal RAM short, the network busy)
};

void endUpdate(void* ctx) {
  UpdateEnd& u = *static_cast<UpdateEnd*>(ctx);
  RenderLock lock;
  Library& lib = Library::get();
  lib.load();
  downloads::reconcile();
  const int added = std::max(0, lib.rowCount() - u.rowsBefore);
  char* summary = g_updateSummary;
  if (u.noFeeds) {
    snprintf(summary, sizeof(g_updateSummary), "%s", tr(STR_PODCAST_NO_FEEDS_SHORT));
  } else if (u.cancel) {
    snprintf(summary, sizeof(g_updateSummary), "%s", tr(STR_PODCAST_CANCELLED));
  } else if (u.updated == 0 && u.passing) {
    // Short of memory or the network busy for a moment: said as what it is, a load that can be tried again.
    snprintf(summary, sizeof(g_updateSummary), "%s", tr(STR_PODCAST_COULD_NOT_LOAD));
  } else if (u.updated == 0) {
    snprintf(summary, sizeof(g_updateSummary), "%s", tr(STR_PODCAST_UPDATE_FAILED));
  } else if (u.failed > 0) {
    snprintf(summary, sizeof(g_updateSummary), tr(STR_PODCAST_UPDATED_SOME_FORMAT), u.updated, u.updated + u.failed,
             u.newEpisodes);
  } else if (u.newEpisodes == 0) {
    // rc3: short, one line: what came, not how many shows were read.
    snprintf(summary, sizeof(g_updateSummary), "%s", tr(STR_PODCAST_UP_TO_DATE));
  } else if (u.newEpisodes == 1) {
    snprintf(summary, sizeof(g_updateSummary), "%s", tr(STR_PODCAST_NEW_EPISODE_ONE));
  } else {
    snprintf(summary, sizeof(g_updateSummary), tr(STR_PODCAST_NEW_EPISODES_FORMAT), u.newEpisodes);
  }
  (void)added;
  buildSummary();
  changed();
}

void noteFeedFailure(void* ctx) {
  const char* const* pair = static_cast<const char* const*>(ctx);
  noteFailure(pair[0], pair[1]);
}

// The download task: every feed fetched and parsed as it comes, each stored into the index on the main task, then new
// artwork once per show.
void runUpdate() {
  Feeds f;
  radio::bg::onMain(&beginUpdate, &f);
  UpdateEnd u;
  u.rowsBefore = f.rowsBefore;
  u.noFeeds = f.none;
  net::Progress shown;
  shown.job = net::kJobFeeds;
  shown.steps = f.count;
  setProgress(shown);
  constexpr int kScratch = audio::podcast::kKeepPerShow * 2;
  auto* slots = static_cast<Episode*>(psram(sizeof(Episode) * audio::podcast::kKeepPerShow));
  auto* scratch = static_cast<Episode*>(psram(sizeof(Episode) * kScratch));
  void* parserMem = psram(sizeof(FeedParser));
  auto* known = static_cast<audio::podcast::Known*>(psram(sizeof(audio::podcast::Known) * kScratch));
  if (f.count > 0 && (!slots || !scratch || !parserMem || !known)) f.count = 0;
  FeedParser::setAllocator(
      &psram,
      [](void* p, const size_t n) -> void* {
        void* q = heap_caps_realloc(p, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        return q ? q : realloc(p, n);
      },
      &free);
  namespace upd = audio::podcast::update;
  // rc3: a feed is handed over in pieces this small, so its parser can stop soon after what is new.
  constexpr size_t kFeedPieceBytes = 4 * 1024;
  for (int i = 0; i < f.count && !u.cancel; i++) {
    // rc3b: "Connecting…" until the first feed answers (the earbud wait, the join and the connection come first).
    shown.step = i == 0 ? 0 : i + 1;
    setProgress(shown);
    char host[64];
    hostOf(f.urls[i], host, sizeof(host));
    // rc3: what the show has, and its feed's version at the last complete read (a conditional request).
    Prep prep;
    prep.url = f.urls[i];
    prep.known = known;
    prep.cap = kScratch;
    prep.scratch = scratch;
    prep.scratchCount = kScratch;
    radio::bg::onMain(&prepFeed, &prep);
    char conditional[160];
    upd::conditionalLines(prep.knownCount, prep.etag, prep.modified, conditional, sizeof(conditional));
    auto* parser = new (parserMem) FeedParser(slots, audio::podcast::kKeepPerShow);
    parser->readNewOnly(known, prep.knownCount);
    FeedRead read;
    read.parser = parser;
    read.shown = &shown;
    read.stepOnHead = i + 1;
    read.tell = &setProgress;
    radio::card::Fetch fe;
    fe.url = f.urls[i];
    fe.ctx = &read;
    fe.cancel = [](void* ctx) {
      FeedRead& r = *static_cast<FeedRead*>(ctx);
      if (!r.cancel && stopNow()) r.cancel = true;
      return r.cancel;
    };
    fe.body = &feedBody;
    fe.head = &feedHead;
    fe.extra = conditional;
    fe.pieceBytes = kFeedPieceBytes;
    radio::card::Outcome o = radio::card::fetch(fe);
    // The main task wanted the network (Find, the station list): the feed is read again once it is done.
    for (int again = 0; o.result == radio::card::Result::Yielded && again < 3 && !stopNow(); again++) {
      while (radio::card::networkWanted() && !stopNow()) delay(50);
      parser->~FeedParser();
      parser = new (parserMem) FeedParser(slots, audio::podcast::kKeepPerShow);
      parser->readNewOnly(known, prep.knownCount);
      read = FeedRead{};
      read.parser = parser;
      read.shown = &shown;
      read.stepOnHead = shown.step == 0 ? i + 1 : 0;
      read.tell = &setProgress;
      o = radio::card::fetch(fe);
    }
    u.cancel = u.cancel || read.cancel;
    using radio::card::Result;
    if (o.result == Result::LowMemory || o.result == Result::Busy || o.result == Result::NoWifi ||
        o.result == Result::Yielded) {
      // Not the feed's fault: the rest is not tried now.
      audio::log::line("podcasts: feed %s: not read (%s: %s)", host, radio::card::resultName(o.result), o.reason);
      u.passing = o.result != Result::NoWifi;
      if (o.result == Result::NoWifi) {
        radio::bg::onMain([](void*) { sync::noNetwork(false); }, nullptr);
      }
      parser->~FeedParser();
      u.failed++;
      break;
    }
    // rc3: how the read ended decides what is stored (never a read cut short) and whether its version is kept.
    const bool done = o.result == Result::Done;
    const bool stopped = parser->stopped();
    const bool broken = parser->error()[0] != '\0';
    const bool rss = (done || stopped) && !broken && parser->finish();
    const upd::ReadEnd end = upd::readEnd(o.httpStatus, done, stopped, broken, rss);
    const upd::After after = upd::after(end, parser->count());
    const int fresh = parser->newCount();
    audio::log::line("podcasts: feed %s: HTTP %d%s, %u bytes, %d items, %d kept, %d new, %s%s%s (%s)", host,
                     o.httpStatus, conditional[0] ? " (conditional)" : "", static_cast<unsigned>(read.bytes),
                     parser->itemsSeen(), parser->count(), fresh, upd::readEndName(end),
                     end == upd::ReadEnd::NewOnly
                         ? (parser->stoppedAtKnown() ? ": stopped at a known episode" : ": stopped with 50 kept")
                     : end == upd::ReadEnd::Whole
                         ? (parser->orderJudged() == FeedParser::Order::OlderFirst ? " (older first)"
                            : parser->orderJudged() == FeedParser::Order::Undated  ? " (undated)"
                                                                                   : "")
                     : end == upd::ReadEnd::Broken ? ": "
                                                   : "",
                     end == upd::ReadEnd::Broken ? (parser->error()[0] ? parser->error() : "not RSS")
                     : end == upd::ReadEnd::Cut  ? (o.reason[0] ? o.reason : radio::card::resultName(o.result))
                                                 : "",
                     radio::dl::modeName(o.mode));
    bool stored = false;
    if (after.store) {
      Store st;
      st.url = f.urls[i];
      st.parser = parser;
      st.slots = slots;
      st.scratch = scratch;
      st.scratchCount = kScratch;
      radio::bg::onMain(&storeFeed, &st);
      stored = st.stored;
    }
    Version v;
    v.url = f.urls[i];
    // rc3b: whether the answer named its version (kept for the next update's conditional request).
    if (end == upd::ReadEnd::Whole || end == upd::ReadEnd::NewOnly) {
      audio::log::line("podcasts: feed %s: version %s%s%s", host, read.etag[0] ? "ETag" : "",
                       read.etag[0] && read.modified[0] ? " + " : "",
                       read.modified[0] ? "Last-Modified" : (read.etag[0] ? "" : "none given (no conditional request next time)"));
    }
    if (after.store && !stored) {
      u.failed++;
      const char* pair[2] = {host, tr(STR_PODCAST_WHY_CARD)};
      radio::bg::onMain(&noteFeedFailure, pair);
      if (prep.etag[0] || prep.modified[0]) radio::bg::onMain(&setVersion, &v);  // read it all again next time
    } else if (after.ok) {
      u.updated++;
      if (stored) u.newEpisodes += fresh;
      if (after.keepVersion && (strcmp(read.etag, prep.etag) != 0 || strcmp(read.modified, prep.modified) != 0)) {
        v.etag = read.etag;
        v.modified = read.modified;
        radio::bg::onMain(&setVersion, &v);
      } else if (after.forgetVersion && (prep.etag[0] || prep.modified[0])) {
        radio::bg::onMain(&setVersion, &v);
      }
    } else {
      u.failed++;
      if (after.forgetVersion && (prep.etag[0] || prep.modified[0])) radio::bg::onMain(&setVersion, &v);
      // No connection at all (a name that does not exist, no route): status 0 or below. An answer that is not a feed
      // (a web page: a mistyped address often gives one) or any other HTTP status. rc3: a read cut short.
      char why[40];
      if (end == upd::ReadEnd::Cut && o.httpStatus == 200) {
        snprintf(why, sizeof(why), "%s", tr(STR_PODCAST_WHY_CUT));
        u.passing = true;
      } else if (o.httpStatus <= 0) {
        snprintf(why, sizeof(why), "%s", tr(STR_PODCAST_WHY_NOT_FOUND));
      } else if (o.httpStatus == 200) {
        snprintf(why, sizeof(why), "%s", tr(STR_PODCAST_WHY_NOT_FEED));
      } else {
        snprintf(why, sizeof(why), "HTTP %d", o.httpStatus);
      }
      const char* pair[2] = {host, why};
      radio::bg::onMain(&noteFeedFailure, pair);
    }
    parser->~FeedParser();
  }
  free(slots);
  free(scratch);
  free(parserMem);
  free(known);
  free(f.urls);
  // New artwork, once per show (made into the small thumbnails when a list shows it).
  Art* art = static_cast<Art*>(psram(sizeof(Art)));
  if (art && !u.cancel && !u.passing) {
    new (art) Art();
    for (;;) {
      if (stopNow()) break;
      radio::bg::onMain(&nextArt, art);
      if (art->show < 0) break;
      radio::card::Request rq;
      rq.url = art->url;
      rq.path = art->path;
      rq.resume = false;
      rq.maxBytes = kArtworkMax;
      rq.cancel = [](void*) { return stopNow(); };
      const radio::card::Outcome o = radio::card::download(rq);
      if (o.result == radio::card::Result::Done) radio::bg::onMain(&artFetched, art);
      audio::log::line("podcasts: artwork for %s: %s", art->folder, o.result == radio::card::Result::Done ? "fetched" : "failed");
      if (o.result == radio::card::Result::LowMemory || o.result == radio::card::Result::Cancelled) break;
      // A show whose artwork failed is passed over this time (nextArt() goes on after it).
    }
  }
  free(art);
  u.cancel = u.cancel || stopNow();
  radio::bg::onMain(&endUpdate, &u);
}

// Main task: what a run left (paused: no network, internal RAM short; waiting for the audio a play asked for), and
// what Update paused plays on.
struct RunEnd {
  bool audio = false;
  bool slept = false;
  bool passing = false;  // the downloads stopped for a reason that passes (no network now, internal RAM short)
};
void endRun(void* ctx) {
  const RunEnd& r = *static_cast<RunEnd*>(ctx);
  Work& x = w();
  {
    RenderLock lock;
    // A play: what is left waits for the audio. No network now: it pauses (7a-20: until Download now). A run that ran
    // out of episodes leaves the group as it is (one queued just now goes in the next run); sleep's pause is
    // sleeping()'s.
    if (!r.slept && (r.audio || r.passing)) {
      downloads::list().sessionEnded(r.audio);
      downloads::save();
    }
    net::Progress none;
    setProgress(none);
    changed();
  }
  if (x.resumeAfter) {
    x.resumeAfter = false;
    audio::Player& player = audio::Player::get();
    if (!r.audio && !r.slept && !player.playing()) player.resume();
  }
}

// The download task's turn.
void runJob() {
  Work& x = w();
  if (!x.wanted.exchange(false)) return;
  x.busy.store(true);
  g_stoppedForAudio.store(false);
  RunEnd end;
  for (;;) {
    const uint8_t jobs = x.jobs.exchange(0);
    if (jobs == 0) break;
    audio::log::line("podcasts: jobs 0x%02x on the download task (in the background)", jobs);
    net::Progress joining;  // job 0: getting on the network
    setProgress(joining);
    if ((jobs & net::kJobDownloads) && !runDownloads()) {
      end.passing = !stopNow();
      break;
    }
    if ((jobs & net::kJobFeeds) && !stopNow()) runUpdate();
    if (stopNow()) break;
  }
  end.audio = (g_stoppedForAudio.load() || radio::bg::audioWanted()) && !radio::bg::sleepAsked();
  if (end.audio) end.passing = false;
  end.slept = radio::bg::sleepAsked();
  radio::bg::onMain(&endRun, &end);
  audio::log::line("podcasts: the jobs on the download task stop (%s)", end.slept ? "sleep or restart: paused until Download now"
                                                                        : end.audio ? "a play was asked for"
                                                                                    : "done");
  // 7a-23: nothing left to do means the list is empty: an episode that failed with its part kept stays in it, paused,
  // and is not "finished".
  bool emptyNow;
  {
    RenderLock lock;
    emptyNow = downloads::list().empty();
  }
  x.busy.store(false);
  // 7a-21: done with nothing left to do: the quiet restart (network/NetSession.h) at the next still moment.
  const bool restartComing = !end.audio && !end.slept && !end.passing && emptyNow;
  if (restartComing) net::downloadsFinished("Podcasts' downloads or Update");
  // rc3b: the player screen's earbud connect, held while the update ran, comes back now, or with the quiet restart
  // (it opens the screen again). Sleep: the hold is let go quietly (waking opens the screen again).
  struct HoldEnd {
    bool restartComing;
    bool slept;
  };
  HoldEnd he{restartComing, end.slept};
  radio::bg::onMain(
      [](void* ctx) {
        const HoldEnd& e = *static_cast<const HoldEnd*>(ctx);
        Work& wk = w();
        if (!wk.hold.held()) return;
        if (e.slept) {
          wk.hold = turn::SearchHold{};
          return;
        }
        if (wk.hold.jobsEnded(millis(), e.restartComing)) {
          audio::log::line("podcasts: the update ended: the player screen's earbud connect is given back");
          apps::audio_apps::tellPlayerScreen();
        } else {
          audio::log::line("podcasts: the update ended: the earbud search comes back with the quiet restart");
        }
      },
      &he);
}

bool jobBusy() { return g_work && g_work->busy.load(); }

// 7a-20: how long nothing must have played (and no run be on) before the episodes a play stopped go on.
constexpr uint32_t kAudioQuietMs = 3000;

// rc3: the earbud link as the Update tap's timer reads it (main task). Builds without the radio's network code: none.
turn::Link earbudLink() {
  turn::Link l;
#if CF_RADIO
  l.claimed = leaudio::radioClaimed();
  if (audio::LeLink* link = audio::Output::get().leLink()) {
    audio::LeLinkStatus ls;
    link->status(ls);
    for (const auto& b : ls.bud) {
      using audio::LeBudState;
      l.budHere = l.budHere || b.state == LeBudState::Connecting || b.state == LeBudState::Securing ||
                  b.state == LeBudState::Configuring || b.state == LeBudState::Connected ||
                  b.state == LeBudState::Starting || b.state == LeBudState::Streaming;
    }
  }
#endif
  return l;
}

// rc3: the Update tap's timer, every pass while it runs: an earbud found, or the search stopped after its 5 s.
void tickTurn() {
  Work& x = w();
  if (x.hold.tick(millis())) {
    audio::log::line("podcasts: no quiet restart came after the update: the player screen's earbud connect is given back");
    apps::audio_apps::tellPlayerScreen();
  }
  if (!x.earbuds.active()) return;
  const uint32_t now = millis();
  const uint32_t armedAt = x.earbuds.since();
  switch (x.earbuds.tick(now, earbudLink())) {
    case turn::Act::Started:
      audio::log::line("podcasts: the earbud search began %lu ms after Update: it gets %lu s from now",
                       static_cast<unsigned long>(now - armedAt),
                       static_cast<unsigned long>(turn::EarbudTurn::kSearchMs / 1000));
      break;
    case turn::Act::ArmEnded:
      audio::log::line("podcasts: no earbud search began within %lu ms of Update: no wait",
                       static_cast<unsigned long>(now - armedAt));
      break;
    case turn::Act::StopSearch:
      audio::log::line("podcasts: no earbuds after %lu ms: the search stops for the update (Bluetooth off; it looks "
                       "again after the update's quiet restart)",
                       static_cast<unsigned long>(now - x.earbuds.since()));
      // rc3b: first the link is told no player screen is open, so its connect on open is not armed again while the
      // update runs (a request queued during the search would start a new one 1.5 s after the stop).
      x.hold.stopped();
      apps::audio_apps::tellPlayerScreen();
      audio::log::line("podcasts: the player screen's earbud connect is held until the update ends");
      radio::fast::bluetoothOff();
      break;
    case turn::Act::EarbudComing:
      audio::log::line("podcasts: an earbud is connecting (%lu ms after Update): the update waits for it",
                       static_cast<unsigned long>(now - x.earbuds.since()));
      break;
    case turn::Act::SearchEnded:
      audio::log::line("podcasts: the earbud search ended by itself %lu ms after Update",
                       static_cast<unsigned long>(now - x.earbuds.since()));
      break;
    case turn::Act::None:
    case turn::Act::Waits:
    case turn::Act::Armed:
      break;
  }
}

// The main task, every pass: the list read at start-up (everything paused, 7a-20), and the episodes a play stopped
// going on once nothing has played for kAudioQuietMs (on any screen: nothing opens; 7a-19 looked for the moment the
// audio went from playing to paused only, and missed it while the run was still ending).
void tickJob() {
  if (!radio::card::available()) return;
  tickTurn();
  Work& x = w();
  dl::List& list = downloads::list();
  const bool playing = audio::Player::get().playing();
  if (!x.started) {
    x.started = true;
    downloads::load();
  }
  const uint32_t nowMs = millis();
  if (playing || jobBusy() || !list.any(dl::State::Waiting)) {
    x.quietSinceMs = nowMs;
  } else if (nowMs - x.quietSinceMs >= kAudioQuietMs) {
    {
      RenderLock lock;
      list.audioPaused();
      downloads::save();
    }
    audio::log::line("podcasts: the audio paused: the downloads go on in the background");
    start(net::kJobDownloads);
  }
}

// Sleep, a restart or USB drive: what was coming in, queued or waiting is paused (7a-20: it waits for Download now).
void sleepingJob() {
  RenderLock lock;
  dl::List& list = downloads::list();
  if (!list.any(dl::State::Running) && !list.any(dl::State::Queued) && !list.any(dl::State::Waiting)) return;
  list.afterStartUp();
  downloads::save();
  audio::log::line("podcasts: sleep or restart: the downloads are saved, paused until Download now");
}

const bool g_jobAdded = [] {
  radio::bg::Job job;
  job.name = "podcasts";
  job.run = &runJob;
  job.tick = &tickJob;
  job.sleeping = &sleepingJob;
  job.busy = &jobBusy;
  return radio::bg::add(job);
}();

}  // namespace

void start(const uint8_t jobs) {
  if (!radio::card::available() || jobs == 0) return;
  Work& x = w();
  if (!jobBusy()) {
    sync::beginSession();
    // Update is a tap over what plays (as it always was): it pauses, and plays on at the end.
    audio::Player& player = audio::Player::get();
    if ((jobs & net::kJobFeeds) && player.playing()) {
      player.pause();
      player.saveNow();
      x.resumeAfter = true;
    }
  }
  x.jobs.fetch_or(jobs);
  x.wanted.store(true);
  radio::bg::start();
}

void updateTapped() {
  if (!radio::card::available()) return;
  Work& x = w();
  const turn::Link l = earbudLink();
  switch (x.earbuds.tapped(millis(), l)) {
    case turn::EarbudTurn::Tap::Started:
      audio::log::line("podcasts: Update: the earbud search gets %lu s; no earbud by then and it stops for the update",
                       static_cast<unsigned long>(turn::EarbudTurn::kSearchMs / 1000));
      break;
    case turn::EarbudTurn::Tap::Armed:
      audio::log::line("podcasts: Update tapped before the search began: the timer starts with it (if it begins "
                       "within %lu s)",
                       static_cast<unsigned long>(turn::EarbudTurn::kArmMs / 1000));
      break;
    case turn::EarbudTurn::Tap::NoTimer:
      audio::log::line("podcasts: Update: an earbud is here: no wait");
      break;
  }
}

bool running() { return jobBusy(); }

bool searchHeld() { return g_work && g_work->hold.held(); }

net::Progress progress() {
  Work& x = w();
  taskENTER_CRITICAL(&x.lock);
  const net::Progress p = x.progress;
  taskEXIT_CRITICAL(&x.lock);
  return p;
}

void stopRunning() { w().stopOne.store(true); }

bool timeLeft(uint32_t& seconds) {
  seconds = g_work ? g_work->leftS.load() : radio::dl::kUnknown;
  return seconds != radio::dl::kUnknown && running();
}

uint32_t version() { return g_work ? g_work->version.load() : 0; }

void watch(void (*fn)(void* ctx), void* ctx) {
  Work& x = w();
  x.watchFn = fn;
  x.watchCtx = ctx;
}

}  // namespace work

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
  if (radio::card::available()) {
    // 7a-15: on the radio's Wi-Fi beside the earbud link: no hand-over, no restart; this list is still here after.
    net::runOnRadio(&hooks);
  } else {
    // Does not return when the session ends in its restart.
    net::run(net::Screen::Podcasts, &hooks, show_, arg_);
  }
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
