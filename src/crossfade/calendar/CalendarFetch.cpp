#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include <Arduino.h>
#include <CalTime.h>
#include <HalStorage.h>
#include <IcsParser.h>
#include <InflateStream.h>
#include <Logging.h>
#include <esp_heap_caps.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <new>
#include <string>

#include "CalendarData.h"
#include "CalendarStore.h"
#include "crossfade/about/CfVersion.h"
#include "network/HttpDownloader.h"
#include "radio/RadioTypes.h"
#if CF_RADIO
#include "network/NetSession.h"
#include "radio/CardDownload.h"
#include "radio/RadioDevice.h"
#include "radio/RadioHandoff.h"
#endif

// Fetching the calendars: each feed is downloaded to a temporary file on the card (HttpDownloader, as every other
// download of the firmware), then read back in small pieces through lib/Calendar's streaming parser, so a feed of
// several megabytes never sits in RAM. Some servers answer gzip-compressed whatever was asked for (Apple's
// calendars.icloud.com does); such a file is inflated piece by piece on the way to the parser.
//
// Memory while it runs, all taken at the start and freed at the end (PSRAM first): the new event list
// (kMaxEvents x 168 bytes = 67 KB), the parser (about 12 KB), two 2 KB buffers; for a gzip feed also miniz's
// inflate state and 32 KB window. The TLS connection is HttpDownloader's own.
//
// Not handled: a feed that asks for a password (HTTP 401) fails; an address may carry its key only in itself.
//
// The simulator has no network: there fetchAll() reads /data/calendars-sim/<n>.ics from the card for the n-th
// calendar of the subscriptions file in place of the download, and everything after is the same code.

namespace cf::calendar {

namespace {

constexpr const char* kTmpPath = "/.crosspoint/crossfade/calendar.tmp";
constexpr const char* kDir = "/.crosspoint/crossfade";
constexpr size_t kChunk = 2048;
constexpr size_t kMaxFeedBytes = 16u * 1024 * 1024;

void* psramAlloc(const size_t size) {
  void* p = heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  return p ? p : malloc(size);
}

// "calendar.google.com" from an address, for the log. The rest of an address, and a user name and password written
// into it, are a private key and are never logged.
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

#ifndef SIMULATOR
bool tlsMemoryOk() {
  return heap_caps_get_free_size(MALLOC_CAP_INTERNAL) >= HttpDownloader::MIN_TLS_FREE_HEAP &&
         heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) >= HttpDownloader::MIN_TLS_MAX_ALLOC;
}
#endif

#if CF_RADIO
// 7a-23: a feed comes through the radio's connections (their TLS memory in PSRAM) on the radio's Wi-Fi session beside
// the audio (net::widgetsOnRadioWifi()), and whenever the internal RAM is short of the general client's floor.
bool radioRoute() { return net::widgetsOnRadioWifi() || (radio::card::available() && !tlsMemoryOk()); }

#endif

// Everything a fetch allocates, in one block.
struct Work {
  cal::Occurrence items[kMaxEvents];
  uint8_t in[kChunk];
  uint8_t out[kChunk];
  char feedNames[kMaxCalendars][24];
  store::Plan plan;
};

struct GzipSource {
  HalFile* file;
  uint8_t* buffer;
};

size_t gzipFill(void* context, const uint8_t** data) {
  GzipSource& source = *static_cast<GzipSource*>(context);
  const int n = source.file->read(source.buffer, kChunk);
  *data = source.buffer;
  return n > 0 ? static_cast<size_t>(n) : 0;
}

// Steps over a gzip member's header (RFC 1952); false when it is not one.
bool skipGzipHeader(HalFile& file) {
  uint8_t h[10];
  if (file.read(h, sizeof(h)) != static_cast<int>(sizeof(h)) || h[0] != 0x1F || h[1] != 0x8B || h[2] != 8) return false;
  const uint8_t flags = h[3];
  if (flags & 0x04) {  // extra field
    uint8_t len[2];
    if (file.read(len, 2) != 2) return false;
    int skip = len[0] | (len[1] << 8);
    while (skip-- > 0) {
      if (file.read() < 0) return false;
    }
  }
  for (const uint8_t bit : {uint8_t{0x08}, uint8_t{0x10}}) {  // file name, comment: zero-terminated
    if (!(flags & bit)) continue;
    int c;
    do {
      c = file.read();
      if (c < 0) return false;
    } while (c != 0);
  }
  if (flags & 0x02) {  // header checksum
    uint8_t crc[2];
    if (file.read(crc, 2) != 2) return false;
  }
  return true;
}

// Reads the file at `path` through the parser. False when it could not be read to its end.
bool parseFile(const char* path, cal::IcsParser& parser, Work& work) {
  HalFile file;
  if (!Storage.openFileForRead("CAL", path, file)) return false;
  uint8_t magic[2] = {0, 0};
  const int got = file.read(magic, 2);
  file.seekSet(0);
  bool ok = true;
  if (got == 2 && magic[0] == 0x1F && magic[1] == 0x8B) {
    InflateStream inflate;
    GzipSource source{&file, work.in};
    ok = skipGzipHeader(file) && inflate.init(true);
    if (ok) {
      inflate.setFill(&gzipFill, &source);
      for (;;) {
        size_t produced = 0;
        const InflateStream::Status status = inflate.readAtMost(work.out, kChunk, &produced);
        if (produced) parser.feed(reinterpret_cast<const char*>(work.out), produced);
        if (status == InflateStream::Status::Done) break;
        if (status == InflateStream::Status::Error) {
          ok = false;
          break;
        }
        delay(0);  // a large feed takes a while: let the other tasks run
      }
    }
    if (!ok) LOG_ERR("CAL", "A compressed feed could not be unpacked");
  } else {
    for (;;) {
      const int n = file.read(work.in, kChunk);
      if (n <= 0) break;
      parser.feed(reinterpret_cast<const char*>(work.in), static_cast<size_t>(n));
      delay(0);
    }
  }
  file.close();
  parser.finish();
  return ok;
}

enum class One : uint8_t { Ok, Failed, NotCalendar, LowMemory, Stopped };

// 7b2: the update's own keepGoing (CosmosFetch.cpp: it reads Back and Home), asked before each feed and as a feed comes
// in. Once it says stop, the feed under way is dropped (never parsed: its temporary file goes) and the rest are not
// tried; their saved events and states stay as they were.
bool (*g_keepGoing)(void*) = nullptr;
void* g_keepContext = nullptr;
bool g_stopped = false;
bool stopNow() {
  if (!g_stopped && g_keepGoing && !g_keepGoing(g_keepContext)) g_stopped = true;
  return g_stopped;
}
bool stopPoll(void*) { return stopNow(); }

#if CF_RADIO
// 7a-28: calendars too large to fetch beside a station (radio/CardRules.h markTooLarge()), by their address's id
// (cal::Subscription::id: the address itself is never written), with the most bytes that came in one borrow. Kept on
// the card ("<id> <bytes>" a line), so a restart does not try them beside a station again.
constexpr const char* kLargePath = "/.crosspoint/crossfade/calendar-large.txt";
struct LargeMark {
  uint32_t id = 0;
  uint32_t bytes = 0;
};
constexpr int kLargeMax = 12;
LargeMark g_large[kLargeMax];
int g_largeCount = -1;  // -1: not read yet

void largeLoad() {
  if (g_largeCount >= 0) return;
  g_largeCount = 0;
  if (!Storage.exists(kLargePath)) return;
  HalFile f;
  if (!Storage.openFileForRead("CAL", kLargePath, f)) return;
  char buf[384];
  const int n = f.read(reinterpret_cast<uint8_t*>(buf), sizeof(buf) - 1);
  f.close();
  if (n <= 0) return;
  buf[n] = '\0';
  for (char* line = strtok(buf, "\n"); line && g_largeCount < kLargeMax; line = strtok(nullptr, "\n")) {
    unsigned long id = 0;
    unsigned long bytes = 0;
    if (sscanf(line, "%lx %lu", &id, &bytes) == 2 && id != 0) {
      g_large[g_largeCount++] = {static_cast<uint32_t>(id), static_cast<uint32_t>(bytes)};
    }
  }
}

void largeSave() {
  Storage.ensureDirectoryExists(kDir);
  if (g_largeCount <= 0) {
    if (Storage.exists(kLargePath)) Storage.remove(kLargePath);
    return;
  }
  HalFile f = Storage.open(kLargePath, O_WRONLY | O_CREAT | O_TRUNC);
  if (!f) return;
  for (int i = 0; i < g_largeCount; ++i) {
    char line[32];
    const int n = snprintf(line, sizeof(line), "%08lx %lu\n", static_cast<unsigned long>(g_large[i].id),
                           static_cast<unsigned long>(g_large[i].bytes));
    f.write(reinterpret_cast<const uint8_t*>(line), static_cast<size_t>(n));
  }
  f.close();
}

LargeMark* largeFind(const uint32_t id) {
  largeLoad();
  for (int i = 0; i < g_largeCount; ++i) {
    if (g_large[i].id == id) return &g_large[i];
  }
  return nullptr;
}

void largeMark(const uint32_t id, const uint32_t bytes) {
  LargeMark* m = largeFind(id);
  if (!m) {
    if (g_largeCount >= kLargeMax) return;
    m = &g_large[g_largeCount++];
    m->id = id;
    m->bytes = 0;
  }
  if (bytes > m->bytes) m->bytes = bytes;
  largeSave();
}

void largeClear(const uint32_t id) {
  for (int i = 0; i < g_largeCount; ++i) {
    if (g_large[i].id != id) continue;
    g_large[i] = g_large[--g_largeCount];
    largeSave();
    return;
  }
}

// The feed to kTmpPath through radio/CardDownload.h (its writes wait for the audio's ring as a download's do). Logs as
// the downloader's path does; the address is never logged (its host only). One::Ok when the whole feed is there.
One radioFeed(const cal::Subscription& sub, const char* name, const char* host, int& http) {
  using radio::card::Result;
  radio::card::Request rq;
  rq.url = sub.url;
  rq.path = kTmpPath;
  rq.maxBytes = kMaxFeedBytes;
  // 7a-27: a calendar larger than one borrow comes in pieces, one borrow each (CardRules.h nextPiece(): cut at the
  // station's floor, its part kept and resumable by size or by version with ranges, kCalendarPiecesMax borrows at
  // most). The part is gone on from only with If-Range on the version it was begun from (a changed calendar comes
  // whole and begins again), it is put in place as the feed only once it came whole, and what is left of another
  // calendar or try is removed first (one temporary file serves them all).
  rq.resume = true;
  rq.byPieces = true;
  rq.cancel = &stopPoll;  // 7b2: Back or Home ends it (asked every few ms)
  radio::card::dropPart(kTmpPath);
  // 7a-24 (item 4b), 7a-25: beside a station each piece borrows the network as the other parts do: it waits for the
  // station's cushion within the borrow's bound (RadioHandoff.h updateBorrowPlan()), and one that cannot be had in that
  // time is left for the next update (its saved events are kept). The page that did not ask for the calendars has
  // shown its own part before this (CosmosFetch.cpp).
  radio::card::Outcome o;
  for (int piece = 1;; ++piece) {
    o = radio::card::download(rq);
    const radio::card::Piece next = radio::card::nextPiece(o.result == Result::Done, o.floorCut, o.partKept,
                                                           o.resumable, o.begunAgain, piece);
    if (next != radio::card::Piece::Next || g_stopped) {
      if (piece > 1 || o.floorCut) {
        LOG_INF("CAL", "%s: %s after %d piece%s, %llu bytes (%s)", name,
                next == radio::card::Piece::Done ? "whole" : "not whole", piece, piece == 1 ? "" : "s",
                static_cast<unsigned long long>(o.bytes),
                next == radio::card::Piece::Done ? "put in place"
                : o.begunAgain                   ? "the server sent it whole again: it changed, or takes no range"
                : o.floorCut && !o.resumable     ? "the server names no version or takes no range: it cannot come in "
                                                   "pieces"
                : o.floorCut                     ? "the most pieces for one update: left for the next"
                                                 : radio::card::resultName(o.result));
      }
      break;
    }
    LOG_INF("CAL", "%s: piece %d cut to keep the station playing after %llu bytes in all: the rest in the next borrow",
            name, piece, static_cast<unsigned long long>(o.bytes));
  }
  http = o.httpStatus;
  if (o.result == Result::Done) return One::Ok;
  radio::card::dropPart(kTmpPath);  // never parsed, never kept for another update
  if (o.result == Result::Cancelled) {
    Storage.remove(kTmpPath);
    LOG_INF("CAL", "%s: stopped (the page was left): its saved events stay", name);
    return One::Stopped;
  }
  // 7a-28: cut for the station and unable to come in pieces: not tried beside a station again (fetchOne()).
  if (radio::card::markTooLarge(false, o.floorCut, o.resumable)) {
    largeMark(sub.id, static_cast<uint32_t>(o.bytes > UINT32_MAX ? UINT32_MAX : o.bytes));
    LOG_INF("CAL", "%s: marked too large to fetch beside a station (%llu bytes came in one borrow, no ranges)", name,
            static_cast<unsigned long long>(o.bytes));
  }
  if (o.result == Result::Busy) {
    LOG_INF("CAL", "%s: left for the next update (%s: the station's sound in hand did not allow it in time)", name,
            host);
    return One::Failed;
  }
  if (o.result == Result::LowMemory) {
    LOG_ERR("CAL", "%s: HTTP 0, 0 bytes, not fetched (%s: not enough internal RAM for a secure connection, the "
                   "radio's Wi-Fi)", name, host);
    return One::LowMemory;
  }
  LOG_ERR("CAL", "%s: HTTP %d, not fetched (%s: %s; the radio's Wi-Fi: %s)", name, http, host,
          o.result == Result::Refused ? (http == 401 || http == 403 ? "the address is not accepted (it asks for a sign-in)"
                                                                    : "the server refused")
          : o.result == Result::CardError ? "could not write to the card"
          : o.result == Result::TooLarge  ? "more than 16 MB"
          : o.floorCut                    ? "it was answering; cut to keep the station playing"
                                          : "no answer",
          o.reason[0] ? o.reason : radio::card::resultName(o.result));
  Storage.remove(kTmpPath);
  return One::Failed;
}
#endif

// The calendar's name for the log: the file's own, the feed's, or "Calendar 2". Never any of its address.
void logName(const int index, char* out, const size_t cap) {
  bool enabled = true;
  if (!calendarInfo(index, out, static_cast<int>(cap), enabled)) snprintf(out, cap, "Calendar %d", index + 1);
}

// The proof of the time arithmetic in the log, without the event's title:
// "[CAL] Work: event at 2026-12-04 11:00 America/New_York -> 2026-12-04 16:00 UTC -> local 11:00".
struct Trace {
  const char* name;
  int left;  // lines still allowed in this update
};
constexpr int kTraceEvents = 12;

void traceOccurrence(void* context, const char* written, const bool hasUtc, const int64_t utc, const int64_t wall) {
  auto& t = *static_cast<Trace*>(context);
  if (t.left <= 0) return;
  --t.left;
  const int second = cal::secondOfDay(wall);
  if (!hasUtc) {
    LOG_INF("CAL", "%s: event at %s -> shown as written -> local %02d:%02d", t.name, written, second / 3600,
            second % 3600 / 60);
    return;
  }
  int y, m, d;
  cal::civilFromDays(cal::dayOf(utc), y, m, d);
  const int u = cal::secondOfDay(utc);
  LOG_INF("CAL", "%s: event at %s -> %04d-%02d-%02d %02d:%02d UTC -> local %02d:%02d", t.name, written, y, m, d, u / 3600,
          u % 3600 / 60, second / 3600, second % 3600 / 60);
}

// Downloads and parses calendar `index` into `list`. On failure the list may hold some of its events: the caller
// removes them.
One fetchOne(const int index, Work& work, cal::EventList& list, const int64_t windowStart, const int windowDays,
             uint32_t& unknownZoneTimes, int& traceLeft) {
  const cal::Subscription& sub = work.plan.subs[index];
  char host[64];
  hostOf(sub.url, host, sizeof(host));
  char name[24];
  logName(index, name, sizeof(name));
  int http = 0;  // the simulator reads a file: no answer
  const unsigned long t0 = millis();
#ifdef SIMULATOR
  char path[48];
  snprintf(path, sizeof(path), "/data/calendars-sim/%d.ics", index + 1);
  if (!Storage.exists(path)) {
    LOG_ERR("CAL", "%s: HTTP 0, 0 bytes, not fetched (no %s on the card: the simulator reads feeds from there)", name,
            path);
    return One::Failed;
  }
#else
  const char* path = kTmpPath;
#if CF_RADIO
  // 7a-23: through the radio's connections beside the audio (radioRoute()); else the downloader, as before.
  const bool viaRadio = radioRoute();
  if (viaRadio) {
    // 7a-28: a calendar marked too large for one borrow is left at once beside a station (radio/CardRules.h).
    const LargeMark* large = largeFind(sub.id);
    if (radio::card::skipBesideStation(large != nullptr, radio::device::stationWanted())) {
      LOG_INF("CAL", "%s: too large to fetch beside a station (%lu bytes came in one borrow, no ranges): left for an "
                     "update without audio", name, static_cast<unsigned long>(large->bytes));
      return One::Failed;
    }
    Storage.ensureDirectoryExists(kDir);
    Storage.remove(kTmpPath);
    const One got = radioFeed(sub, name, host, http);
    if (got != One::Ok) return got;
  }
#else
  constexpr bool viaRadio = false;
#endif
  if (!viaRadio) {
    if (!tlsMemoryOk()) {
      LOG_ERR("CAL", "%s: HTTP 0, 0 bytes, not fetched (%s: not enough internal RAM for TLS: free %u, largest %u)", name, host,
              static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
              static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)));
      return One::LowMemory;
    }
    Storage.ensureDirectoryExists(kDir);
    Storage.remove(kTmpPath);
    // A feed is text: one that passes kMaxFeedBytes is something else (or endless), and is given up.
    bool tooBig = false;
    // The address is a private key: the downloader's own log lines name its host only.
    const HttpDownloader::PrivateAddresses hidden;
    const HttpDownloader::AgentOverride agent(cf::about::userAgent());  // CrossFade's own request
    const HttpDownloader::StopPoll poll(&stopPoll, nullptr);           // 7b2: Back or Home ends it
    const HttpDownloader::DownloadError error = HttpDownloader::downloadToFile(
        sub.url, kTmpPath,
        [&tooBig](const size_t downloaded, size_t) {
          if (downloaded > kMaxFeedBytes) tooBig = true;
        },
        &tooBig);
    http = HttpDownloader::lastStatus();
    if (error != HttpDownloader::OK && g_stopped) {
      Storage.remove(kTmpPath);
      LOG_INF("CAL", "%s: stopped (the page was left): its saved events stay", name);
      return One::Stopped;
    }
    if (error != HttpDownloader::OK) {
      // HTTP 0: no answer at all (name lookup, connection, TLS or a timeout).
      LOG_ERR("CAL", "%s: HTTP %d, 0 bytes, not fetched (%s: %s%s%s)", name, http, host,
              error == HttpDownloader::HTTP_ERROR     ? (http == 0 ? "no answer" : "the server refused")
              : error == HttpDownloader::FILE_ERROR   ? "could not write to the card"
              : error == HttpDownloader::UNAUTHORIZED ? "the address is not accepted (it asks for a sign-in)"
                                                      : "stopped",
              tooBig ? ": more than 16 MB" : "", HttpDownloader::lastAnswerRedirected() ? ", after a redirect" : "");
      Storage.remove(kTmpPath);
      return One::Failed;
    }
  }
#endif
  const unsigned long t1 = millis();
  void* memory = psramAlloc(sizeof(cal::IcsParser));
  if (!memory) {
    LOG_ERR("CAL", "No memory for the parser");
    return One::Failed;
  }
  auto* parser = new (memory)
      cal::IcsParser(list, windowStart, windowDays, &store::localOffset, nullptr, static_cast<uint8_t>(index));
  Trace trace{name, traceLeft};
  parser->setTrace(&traceOccurrence, &trace, traceLeft);
  size_t bytes = 0;
  bool gzip = false;
  {
    HalFile sized;
    if (Storage.openFileForRead("CAL", path, sized)) {
      bytes = sized.fileSize();
      uint8_t magic[2] = {0, 0};
      gzip = sized.read(magic, 2) == 2 && magic[0] == 0x1F && magic[1] == 0x8B;
      sized.close();
    }
  }
  const bool read = parseFile(path, *parser, work);
  const cal::IcsStats stats = parser->stats();
  snprintf(work.feedNames[index], sizeof(work.feedNames[index]), "%s", parser->calendarName());
  parser->~IcsParser();
  free(memory);
  traceLeft = trace.left;
#ifndef SIMULATOR
  Storage.remove(kTmpPath);
#endif
  // "<name>: HTTP 200, 48213 bytes, 12 events in window, 3 skipped (2 cancelled, 1 without a start); ..."
  const unsigned skipped = static_cast<unsigned>(stats.cancelled + stats.malformed);
  const char* what = !read ? "unreadable" : !stats.sawCalendar ? "not a calendar" : stats.sawEnd ? "ok" : "cut short";
  const bool good = read && stats.sawCalendar && stats.sawEnd;
#if CF_RADIO
  // 7a-28: fetched whole without a station: the mark stays unless its size shows it fits what one borrow brought.
  if (good) {
    const LargeMark* large = largeFind(sub.id);
    if (large && !radio::device::stationWanted() && !radio::card::keepTooLarge(bytes, large->bytes)) {
      LOG_INF("CAL", "%s: %u bytes fit one borrow: no longer left out beside a station", name,
              static_cast<unsigned>(bytes));
      largeClear(sub.id);
    }
  }
#endif
  // Two lines: a log line is cut at about 250 characters.
  if (good) {
    LOG_INF("CAL", "%s: HTTP %d, %u bytes%s, %u events in window, %u skipped (%u cancelled, %u without a start)", name,
            http, static_cast<unsigned>(bytes), gzip ? " (gzip)" : "", static_cast<unsigned>(stats.added), skipped,
            static_cast<unsigned>(stats.cancelled), static_cast<unsigned>(stats.malformed));
  } else {
    LOG_ERR("CAL", "%s: HTTP %d, %u bytes%s, %s: its events are not taken (%u in window, %u skipped)", name, http,
            static_cast<unsigned>(bytes), gzip ? " (gzip)" : "", what, static_cast<unsigned>(stats.added), skipped);
  }
  LOG_INF("CAL", "%s: %s, %u events read, %u bad lines, %u long lines, %u unknown-zone times, %u rules not handled; %s, "
                 "download %lu ms, parse %lu ms",
          name, what, static_cast<unsigned>(stats.events), static_cast<unsigned>(stats.badLines),
          static_cast<unsigned>(stats.longLines), static_cast<unsigned>(stats.unknownZoneTimes),
          static_cast<unsigned>(stats.unsupportedRules), host, t1 - t0, millis() - t1);
  // A zone no one knows is named, once: its times are shown as written, not guessed.
  for (int i = 0; i < stats.unknownZoneCount; ++i) {
    LOG_ERR("CAL", "%s: unknown zone \"%s\" on %u events, shown as written", name, stats.unknownZones[i].id,
            static_cast<unsigned>(stats.unknownZones[i].events));
  }
  if (good && stats.events > 0 && stats.added == 0) {
    LOG_INF("CAL", "%s: none of its %u events falls in the next %d days", name, static_cast<unsigned>(stats.events),
            windowDays - 1);
  }
  // A sign-in page or an error text is not a calendar; a calendar cut short is not trusted either.
  if (read && !stats.sawCalendar) return One::NotCalendar;
  if (!good) return One::Failed;
  unknownZoneTimes += stats.unknownZoneTimes;
  return One::Ok;
}

FetchResult run(Work& work) {
  store::plan(work.plan);
  const store::Plan& plan = work.plan;
  if (plan.count == 0) return FetchResult::NotConfigured;
  int wanted = 0;
  for (int i = 0; i < plan.count; ++i) wanted += plan.enabled[i] ? 1 : 0;
  if (wanted == 0) return FetchResult::NothingEnabled;
  int64_t now;
  if (!store::nowWall(now)) {
    LOG_ERR("CAL", "Not updated: the clock is not set, so the days to fetch are not known");
    return FetchResult::NoClock;
  }
  {
    int y, m, d;
    cal::civilFromDays(cal::dayOf(now), y, m, d);
    // The offset at this moment: `now` is wall time, which is near enough to pick the side of a clock change.
    const int minutes = static_cast<int>(store::localOffset(now, nullptr) / 60);
    char zone[48];
    const store::ZoneSource source = store::zoneSource(zone, sizeof(zone));
    LOG_INF("CAL", "Updating %d of %d calendars for %04d-%02d-%02d and the %d days after", wanted, plan.count, y, m, d,
            plan.days);
    const int hh = static_cast<int>(now % cal::kDay / 3600), mm = static_cast<int>(now % 3600 / 60);
    switch (source) {
      case store::ZoneSource::Chosen:
        LOG_INF("CAL", "Local time %02d:%02d, UTC%c%d:%02d: the time zone set in Clock settings (%s)", hh, mm,
                minutes < 0 ? '-' : '+', abs(minutes) / 60, abs(minutes) % 60, zone);
        break;
      case store::ZoneSource::PlaceZone:
        LOG_INF("CAL", "Local time %02d:%02d, UTC%c%d:%02d: the weather place's zone (%s); no time zone is set in Clock "
                       "settings",
                hh, mm, minutes < 0 ? '-' : '+', abs(minutes) / 60, abs(minutes) % 60, zone);
        break;
      case store::ZoneSource::PlaceOffset:
        LOG_ERR("CAL", "Local time %02d:%02d, UTC%c%d:%02d: the weather place's offset today (its zone \"%s\" is not in "
                       "the built-in table: a clock change in the coming days is not followed)",
                hh, mm, minutes < 0 ? '-' : '+', abs(minutes) / 60, abs(minutes) % 60, zone);
        break;
      case store::ZoneSource::None:
        LOG_ERR("CAL", "Local time %02d:%02d, taken as UTC: no time zone is set in Clock settings and there is no "
                       "weather place, so times given in UTC or in a zone are shown in UTC",
                hh, mm);
        break;
    }
  }
  const int64_t windowStart = static_cast<int64_t>(cal::dayOf(now)) * cal::kDay;
  const int windowDays = plan.days + 1;  // today and the days after it
  const int64_t windowEnd = windowStart + static_cast<int64_t>(windowDays) * cal::kDay;

  cal::EventList list(work.items, kMaxEvents);
  int fetched = 0;
  bool lowMemory = false;
  uint32_t unknownZoneTimes = 0;
  int traceLeft = kTraceEvents;
  char failedName[24] = "";
  One outcome[kMaxCalendars] = {};
  for (int i = 0; i < plan.count; ++i) {
    if (!plan.enabled[i]) continue;
    const One one = stopNow() ? One::Stopped : fetchOne(i, work, list, windowStart, windowDays, unknownZoneTimes, traceLeft);
    outcome[i] = one;
    if (one == One::Stopped) {
      // Not taken: what it had stays, and so does its state in Settings > Calendars.
      list.removeIf([i](const cal::Occurrence& o) { return o.calendar == i; });
      store::keepOld(plan.subs[i].id, static_cast<uint8_t>(i), list, windowStart, windowEnd);
      continue;
    }
    if (one == One::Ok) {
      ++fetched;
      continue;
    }
    lowMemory = lowMemory || one == One::LowMemory;
    // Whatever a failed feed added goes; the events it had before stay.
    list.removeIf([i](const cal::Occurrence& o) { return o.calendar == i; });
    store::keepOld(plan.subs[i].id, static_cast<uint8_t>(i), list, windowStart, windowEnd);
    if (!failedName[0]) {
      bool enabled = true;
      if (!calendarInfo(i, failedName, sizeof(failedName), enabled)) failedName[0] = '\0';
    }
  }
  list.sort();
  // How each calendar came out, for Settings > Calendars: its events in the window (of those kept).
  for (int i = 0; i < plan.count; ++i) {
    if (!plan.enabled[i] || outcome[i] == One::Stopped) continue;
    int events = 0;
    for (int k = 0; k < list.count(); ++k) events += list.data()[k].calendar == i ? 1 : 0;
    store::setStatus(plan, i,
                     outcome[i] == One::Ok            ? CalendarState::Fetched
                     : outcome[i] == One::NotCalendar ? CalendarState::NotACalendar
                                                      : CalendarState::CouldNotFetch,
                     events);
  }
  if (fetched == 0 && g_stopped) {
    // Left before any came: nothing changes, not even the last result.
    LOG_INF("CAL", "Not updated: stopped (the page was left) before any calendar came");
    return FetchResult::Busy;
  }
  if (fetched == 0) {
    const FetchResult result = lowMemory ? FetchResult::LowMemory : FetchResult::Failed;
    LOG_ERR("CAL", "Not updated: none of the %d calendars could be fetched", wanted);
    store::setResult(result, nullptr);
    return result;
  }
  if (list.dropped() > 0) {
    LOG_INF("CAL", "%d events more than the %d kept: the latest were left out", list.dropped(), kMaxEvents);
  }
  store::commit(plan, list.data(), list.count(), now, work.feedNames, unknownZoneTimes);
  const FetchResult result = fetched == wanted ? FetchResult::Ok : FetchResult::Partial;
  LOG_INF("CAL", "Updated: %d of %d calendars fetched, %d events kept for the next %d days", fetched, wanted,
          list.count(), plan.days);
  store::setResult(result, failedName);
  return result;
}

}  // namespace

FetchResult fetchAll(bool (*keepGoing)(void* context), void* context) {
  load();
  reloadSubscriptions();
  if (fetching()) return FetchResult::Busy;
  store::setFetching(true);
  g_keepGoing = keepGoing;
  g_keepContext = context;
  g_stopped = false;
  FetchResult result;
  auto* work = static_cast<Work*>(psramAlloc(sizeof(Work)));
  if (!work) {
    LOG_ERR("CAL", "No memory for a fetch (%u bytes)", static_cast<unsigned>(sizeof(Work)));
    result = FetchResult::LowMemory;
    store::setResult(result, nullptr);
  } else {
    new (work) Work();
    result = run(*work);
    if (result != FetchResult::Ok && result != FetchResult::Partial && result != FetchResult::Failed &&
        result != FetchResult::LowMemory && !(result == FetchResult::Busy && g_stopped)) {
      store::setResult(result, nullptr);
    }
    // The plan holds the addresses (private keys): wiped before the block is freed.
    memset(static_cast<void*>(work), 0, sizeof(Work));
    free(work);
  }
  g_keepGoing = nullptr;
  g_keepContext = nullptr;
  store::setFetching(false);
  return result;
}

}  // namespace cf::calendar

#endif  // CROSSFADE_AUDIO
