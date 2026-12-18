#include "CardDownload.h"

#include "RadioTypes.h"

#if CF_RADIO || CF_RADIO_SIM

#include <Arduino.h>
#include <HalStorage.h>
#include <strings.h>

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#ifndef SIMULATOR
#include <esp_heap_caps.h>
#endif

#include <algorithm>
#include <atomic>
#include <mutex>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "BackgroundTask.h"
#include "FastDownload.h"
#include "audio/AudioLog.h"
#include "audio/AudioPlayer.h"
#include "audio/CoverArt.h"
#if CF_RADIO
#include "RadioDevice.h"
#endif

#endif

namespace radio::card {

const char* resultName(const Result r) {
  switch (r) {
    case Result::Done:
      return "done";
    case Result::Cancelled:
      return "cancelled";
    case Result::NoWifi:
      return "no Wi-Fi";
    case Result::Busy:
      return "network busy";
    case Result::LowMemory:
      return "internal RAM short";
    case Result::TooLarge:
      return "too large";
    case Result::Refused:
      return "refused";
    case Result::Failed:
      return "failed";
    case Result::CardError:
      return "card error";
    case Result::NotAvailable:
      return "not in this build";
    case Result::Yielded:
      return "the network was wanted";
  }
  return "?";
}

#if CF_RADIO || CF_RADIO_SIM

namespace {

// One write to the card; the audio's ring is looked at before each (as the covers write 4 KB pieces).
constexpr size_t kWriteBytes = 8 * 1024;
// The ring kept under its mark for this long while sound plays from the card: the transfer stops, its part kept.
constexpr uint32_t kCardWaitMs = 30000;
// 7a-18: a download whose settings change again and again (or that keeps giving way to the main task) is not followed
// for ever: past this many new connections it ends as a failure, its part kept.
constexpr int kMaxReconnects = 24;
// 7a-19: the longest a download on the download task waits for the earbud link to settle before a connection (the
// main task's gate, RadioDevice.h earbudsWait(), is bounded at 45 s; this is its own bound).
constexpr uint32_t kEarbudsWaitMs = 50000;

uint32_t internalFree() {
#ifdef SIMULATOR
  return 0;
#else
  return static_cast<uint32_t>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
#endif
}

#if CF_RADIO

StreamResult stream(const StreamAsk& a, bool /*download*/) { return device::fetchStream(a); }
bool joinNow(char* why, const size_t cap) { return device::joinWifi(why, cap); }
bool wantedNow() { return device::networkWanted(); }
bool earbudsWaitNow() { return device::earbudsWait(); }

#else  // the simulator

// The simulator's stand-in, as Find's (apps/podcasts/FindNet.cpp): /sim-find/index.txt has a line a request,
// "<part of the address>\t<file in /sim-find>[\t<ms the whole answer takes>]"; the first line whose part is in the
// address answers, honouring a Range. A download of sound (.mp3, .m4a) with no line gets kSimBytes of zeros over
// CF_SIM_DOWNLOAD_MS (8 s by default), so an episode row's states can be looked at without one.
// CF_SIM_DOWNLOAD_FAIL_AT=<percent>: the first answer of a run that gets there ends as a dropped connection does (its
// part kept, to be gone on from).
constexpr const char* kSimIndex = "/sim-find/index.txt";
constexpr uint64_t kSimBytes = 400 * 1024;

bool simLookup(const char* url, char* file, const size_t cap, uint32_t& ms) {
  file[0] = '\0';
  ms = 0;
  HalFile index = Storage.open(kSimIndex, O_RDONLY);
  if (!index) return false;
  char line[400];
  size_t n = 0;
  char c;
  bool more = true;
  while (more && !file[0]) {
    more = index.read(&c, 1) == 1;
    if (more && c != '\n') {
      if (n + 1 < sizeof(line)) line[n++] = c;
      continue;
    }
    line[n] = '\0';
    n = 0;
    char* tab = strchr(line, '\t');
    if (!tab || line[0] == '#') continue;
    *tab = '\0';
    char* name = tab + 1;
    char* tab2 = strchr(name, '\t');
    if (tab2) *tab2 = '\0';
    if (line[0] && strstr(url, line)) {
      snprintf(file, cap, "/sim-find/%s", name);
      ms = tab2 ? static_cast<uint32_t>(atoi(tab2 + 1)) : 0;
    }
  }
  index.close();
  return file[0] != '\0';
}

StreamResult stream(const StreamAsk& a, const bool download) {
  StreamResult r;
  char file[96];
  uint32_t ms = 0;
  const bool listed = simLookup(a.url, file, sizeof(file), ms);
  HalFile f;
  uint64_t size = kSimBytes;
  if (listed) {
    f = Storage.open(file, O_RDONLY);
    if (!f) {
      snprintf(r.error, sizeof(r.error), "the simulator's file is missing");
      return r;
    }
    size = f.fileSize64();
  } else if (download && (strcasestr(a.url, ".mp3") || strcasestr(a.url, ".m4a"))) {
    const char* env = getenv("CF_SIM_DOWNLOAD_MS");
    ms = env ? static_cast<uint32_t>(std::max(1ul, strtoul(env, nullptr, 10))) : 8000;
  } else {
    audio::log::line("download: the simulator has no answer for %.80s", a.url);
    r.end = End::Refused;
    r.code = 404;
    snprintf(r.error, sizeof(r.error), "answered 404");
    return r;
  }
  uint64_t from = 0;
  if (const char* range = a.extra ? strstr(a.extra, "bytes=") : nullptr) from = strtoull(range + 6, nullptr, 10);
  if (from > 0 && from >= size) {
    r.end = End::Refused;
    r.code = 416;
    snprintf(r.error, sizeof(r.error), "answered 416");
    return r;
  }
  // rc3: the file's version as a server's ETag (its size): a feed's conditional request that names it gets 304.
  char simTag[40];
  snprintf(simTag, sizeof(simTag), "\"sim-%llu\"", static_cast<unsigned long long>(size));
  if (const char* inm = listed && a.extra ? strcasestr(a.extra, "If-None-Match: ") : nullptr) {
    if (strncmp(inm + 15, simTag, strlen(simTag)) == 0) {
      r.end = End::Refused;
      r.code = 304;
      snprintf(r.error, sizeof(r.error), "answered 304");
      return r;
    }
  }
  Answer answer;
  if (listed) snprintf(answer.etag, sizeof(answer.etag), "%s", simTag);
  answer.code = from > 0 ? 206 : 200;
  answer.length = static_cast<int64_t>(size - from);
  if (from > 0) {
    answer.rangeFirst = static_cast<int64_t>(from);
    answer.rangeTotal = static_cast<int64_t>(size);
  }
  r.code = answer.code;
  r.end = End::Stopped;
  // 7a-18: SIM_BLUETOOTH set (FastDownload.cpp's stand-in): beside "Bluetooth" the answer takes its time as said, with
  // it off a quarter of that, so the row that turns it off can be seen to help.
  if (getenv("SIM_BLUETOOTH") && a.mode == dl::Mode::Fast) ms /= 4;
  // The caller's last piece is settled before the stand-in lets go of its buffers, however it ends.
  struct Settle {
    const StreamAsk& a;
    ~Settle() {
      if (a.settle) a.settle(a.ctx);
    }
  } settle{a};
  if (a.head && !a.head(a.ctx, answer)) return r;
  if (listed && from > 0) f.seek(from);
  static uint8_t* const bufs = static_cast<uint8_t*>(malloc(kPieceBytes * 2));
  if (!bufs) {
    r.end = End::NoMemory;
    return r;
  }
  int turn = 0;
  static bool failedOnce = false;
  const char* failAt = getenv("CF_SIM_DOWNLOAD_FAIL_AT");
  const uint64_t failBytes = failAt && !failedOnce ? size * strtoull(failAt, nullptr, 10) / 100 : UINT64_MAX;
  // Every 20 ms the share of the whole answer that its time gives (the input is read between: cut()).
  const size_t pieceCap = a.pieceBytes > 0 && a.pieceBytes < kPieceBytes ? a.pieceBytes : kPieceBytes;
  const uint64_t step = ms ? std::max<uint64_t>(1, size * 20 / ms) : pieceCap;
  for (uint64_t at = from; at < size;) {
    if (a.cut && a.cut(a.ctx)) {
      r.end = End::Cut;
      return r;
    }
    const size_t n = static_cast<size_t>(std::min<uint64_t>({step, pieceCap, size - at}));
    uint8_t* const buf = bufs + (a.twoPieces ? turn * kPieceBytes : 0);
    turn ^= 1;
    if (listed) {
      if (f.read(buf, n) != static_cast<int>(n)) {
        r.end = End::Short;
        return r;
      }
    } else {
      memset(buf, 0, n);
    }
    if (a.body && !a.body(a.ctx, buf, n)) return r;
    r.bytes += n;
    at += n;
    if (at >= failBytes && at < size) {
      failedOnce = true;
      r.end = End::Short;
      return r;
    }
    delay(20);
  }
  r.end = End::Whole;
  return r;
}

bool joinNow(char*, size_t) { return true; }
bool wantedNow() { return false; }
bool earbudsWaitNow() { return false; }

// The device takes one request at a time under the radio's lease (RadioDevice.cpp); the stand-in has none, so its
// requests (the download task's and the main task's) take turns here, as they would there.
std::recursive_mutex g_simTurns;

#endif

// "feeds.example.com" from an address, for the log: the rest of an address may carry a private key.
void hostOf(const char* url, char* out, const size_t cap) {
  const char* p = strstr(url, "://");
  p = p ? p + 3 : url;
  size_t end = 0;
  while (p[end] && p[end] != '/' && p[end] != '?' && p[end] != '#' && p[end] != ':') end++;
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

void removeIf(const char* path) {
  if (Storage.exists(path)) Storage.remove(path);
}

uint64_t sizeOf(const char* path) {
  HalFile f = Storage.open(path, O_RDONLY);
  return f ? f.fileSize64() : 0;
}

// One download's state, shared by its callbacks (the calling task) and the card's writer.
struct Job {
  const Request* rq = nullptr;
  char part[300] = "";
  char len[310] = "";
  char tag[310] = "";      // 7a-27: "<path>.part.tag": the version the part was begun from (Request::byPieces)
  char heldTag[72] = "";   // its contents
  bool tagged = false;     // the part may be gone on from by its version
  bool begunAgain = false; // a request from the part's end got the whole file
  HalFile file;
  uint64_t from = 0;       // asked for from this byte (the part's size)
  uint64_t heldTotal = 0;  // the size the part was begun for
  uint64_t total = 0;      // the whole file's size, as this answer says it
  // Bytes in the part now. Written by the card's writer, read by the network side only once the writer has let go
  // of its piece (Writer::busy, an atomic, orders the two): plain 64-bit fields, no lock (a 64-bit atomic would pull
  // the library's locked helpers into IRAM).
  uint64_t have = 0;
  bool changed = false;
  bool tooLarge = false;
  std::atomic<bool> cardError{false};
  std::atomic<bool> cardBusy{false};
  bool cancelled = false;
  std::atomic<bool> waitSaid{false};
  // 7a-18: the settings of the connection open now, and whether they no longer fit (Bluetooth went off or came on).
  dl::Mode mode = dl::Mode::BesideBluetooth;
  bool modeChanged = false;
  // 7a-18: the writer stops at its next write (the transfer was cancelled or failed).
  std::atomic<bool> stopWrites{false};
  uint64_t inFlight = 0;  // the piece the writer has now
  // 7a-18: where the time went, for the log (microseconds): the answer's head waited for, the audio ring waited for
  // before writes, the card's writes, and the network's waits for the card (the writer still on the piece before).
  uint32_t askedAtUs = 0;
  uint64_t openUs = 0;
  uint64_t ringUs = 0;  // the writer's, as `have`
  uint64_t cardUs = 0;
  uint64_t stallUs = 0;
  std::atomic<uint32_t> writes{0};
  uint64_t written = 0;
  uint32_t lowest = 0;  // the lowest internal RAM free seen (0: none)
  int connections = 0;
};

bool cancelNow(Job& j) {
  if (!j.cancelled && j.rq->cancel && j.rq->cancel(j.rq->ctx)) j.cancelled = true;
  return j.cancelled;
}

void noteRam(Job& j, const uint32_t freeNow) {
  if (freeNow && (j.lowest == 0 || freeNow < j.lowest)) j.lowest = freeNow;
}

// ---- The card's writer (7a-18) ----
// A task of its own writes a piece to the card while the network side reads the next one: measured on the Picco, the
// writes between reads cost about a fifth of a fast download's speed (295 KB/s against 377). One piece at a time; the
// network side waits for it before it hands over the next, and before it lets go of the request's buffers (settle).
// Its stack is in PSRAM (it makes no flash call: the card is SD); core 0, where it mostly waits for the card.
struct Writer {
  TaskHandle_t task = nullptr;
  bool tried = false;
  std::atomic<bool> busy{false};  // it has a piece: set by the network side, cleared by the writer when written
  Job* job = nullptr;
  const uint8_t* p = nullptr;
  size_t n = 0;
};
Writer g_writer;

// Before a write: sound read from the card has its ring three quarters full first (audio::CoverGate, as the covers):
// a write holds the card. Nothing waits when no sound plays from the card; a station plays from memory. False: the
// transfer stopped, or the ring stayed low for kCardWaitMs.
bool cardReady(Job& j) {
  uint32_t waited = 0;
  while (!audio::cover::cardWorkAllowed()) {
    if (j.stopWrites.load()) return false;
    if (waited >= kCardWaitMs) {
      j.cardBusy.store(true);
      return false;
    }
    delay(20);
    waited += 20;
  }
  if (waited >= 200 && !j.waitSaid.exchange(true)) {
    audio::log::line("download: waited %u ms for the audio ring before writing to the card",
                     static_cast<unsigned>(waited));
  }
  return true;
}

void writePiece(Job& j, const uint8_t* p, const size_t n) {
  for (size_t at = 0; at < n;) {
    const size_t w = std::min(kWriteBytes, n - at);
    const uint32_t ringFrom = static_cast<uint32_t>(micros());
    const bool ready = !j.stopWrites.load() && cardReady(j);
    const uint32_t cardFrom = static_cast<uint32_t>(micros());
    j.ringUs += cardFrom - ringFrom;
    if (!ready) return;
    const bool wrote = j.file.write(p + at, w) == w;
    j.cardUs += static_cast<uint32_t>(micros()) - cardFrom;
    j.writes.fetch_add(1);
    if (!wrote) {
      j.cardError.store(true);
      return;
    }
    at += w;
    j.have += w;
    j.written += w;
  }
}

void writerTask(void*) {
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    if (!g_writer.busy.load()) continue;
    writePiece(*g_writer.job, g_writer.p, g_writer.n);
    g_writer.job = nullptr;
    g_writer.busy.store(false);
  }
}

bool writerReady() {
  if (g_writer.task || g_writer.tried) return g_writer.task != nullptr;
  g_writer.tried = true;
#ifdef SIMULATOR
  const bool made = xTaskCreate(writerTask, "card_wr", 6 * 1024, nullptr, 1, &g_writer.task) == pdPASS;
#else
  const bool made = xTaskCreatePinnedToCoreWithCaps(writerTask, "card_wr", 6 * 1024, nullptr, 1, &g_writer.task, 0,
                                                    MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) == pdPASS;
#endif
  if (!made) {
    g_writer.task = nullptr;
    audio::log::line("download: no card writer task (no memory): pieces are written in turn");
  }
  return g_writer.task != nullptr;
}

// The piece the writer has is on the card (or failed). A look every 2 ms: a piece takes tens of ms to write. The main
// task keeps the player going while it waits (the next song is queued from there): the transfer is its own then.
void waitWriter(Job& j) {
  if (!g_writer.busy.load()) return;
  const uint32_t t0 = static_cast<uint32_t>(micros());
  const bool mainTask = !bg::onTask();
  uint32_t tickAt = millis();
  while (g_writer.busy.load()) {
    delay(2);
    if (mainTask && millis() - tickAt >= 20) {
      tickAt = millis();
      audio::Player::get().tick();
      // 7a-21: the screen's input is read while a write holds the card (a Find cover's writes took 2.9 s in 7a-20,
      // the main loop deaf meanwhile): a press is kept by the request's cancel() and ends it at its next piece.
      if (j.rq && j.rq->cancel) j.rq->cancel(j.rq->ctx);
    }
  }
  j.stallUs += static_cast<uint32_t>(micros()) - t0;
  j.inFlight = 0;
}

void handToWriter(Job& j, const uint8_t* p, const size_t n) {
  if (!writerReady()) {
    writePiece(j, p, n);  // no writer: in turn, as before 7a-18
    return;
  }
  g_writer.job = &j;
  g_writer.p = p;
  g_writer.n = n;
  j.inFlight = n;
  g_writer.busy.store(true);
  xTaskNotifyGive(g_writer.task);
}

void onSettle(void* ctx) { waitWriter(*static_cast<Job*>(ctx)); }

void saveTotal(const Job& j) {
  if (j.total == 0 || j.total > UINT32_MAX) {
    removeIf(j.len);  // no size to check a later try against: it begins again
    return;
  }
  // As network/HttpDownloader.cpp writes it: four bytes, the size the part is begun for.
  const uint32_t t32 = static_cast<uint32_t>(j.total);
  HalFile t = Storage.open(j.len, O_WRONLY | O_CREAT | O_TRUNC);
  if (t) t.write(reinterpret_cast<const uint8_t*>(&t32), sizeof(t32));
}

// 7a-27: the version the part is begun from, when the answer named one and takes ranges (CardRules.h taggable()):
// a part of a file whose size is not said is gone on from by it (If-Range). Otherwise none is kept.
void saveTag(Job& j, const Answer& a) {
  j.tagged = false;
  j.heldTag[0] = '\0';
  if (!j.rq->byPieces || !taggable(a)) {
    removeIf(j.tag);
    return;
  }
  HalFile t = Storage.open(j.tag, O_WRONLY | O_CREAT | O_TRUNC);
  if (!t) return;
  const size_t n = strlen(a.version);
  j.tagged = t.write(reinterpret_cast<const uint8_t*>(a.version), n) == static_cast<int>(n);
  if (j.tagged) snprintf(j.heldTag, sizeof(j.heldTag), "%s", a.version);
}

void dropPartOf(Job& j) {
  removeIf(j.part);
  removeIf(j.len);
  removeIf(j.tag);
  j.tagged = false;
  j.heldTag[0] = '\0';
}

// Asked every few ms by the request: the caller's stop, or settings that no longer fit (DownloadRules.h atPiece()).
bool onCut(void* ctx) {
  Job& j = *static_cast<Job*>(ctx);
  const dl::Step step = dl::atPiece(j.mode, fast::modeNow(), cancelNow(j));
  if (step == dl::Step::Reopen) j.modeChanged = true;
  if (step != dl::Step::GoOn) j.stopWrites.store(j.cancelled);
  return step != dl::Step::GoOn;
}

bool onHead(void* ctx, const Answer& a) {
  Job& j = *static_cast<Job*>(ctx);
  j.openUs += static_cast<uint32_t>(micros() - j.askedAtUs);
  Take t = take(j.from, j.heldTotal, a, j.total);
  // 7a-27: a part gone on from by its version: the 206 must name the same one when it names one.
  if (t == Take::Append && j.tagged && !versionAgrees(j.heldTag, a)) t = Take::Changed;
  if (t == Take::Changed) {
    j.changed = true;
    return false;
  }
  if (t == Take::Fresh && j.from > 0) j.begunAgain = true;
  if (tooLarge(j.total, j.rq->maxBytes)) {
    j.tooLarge = true;
    return false;
  }
  if (t == Take::Append) {
    j.file = Storage.open(j.part, O_WRONLY | O_APPEND);
    j.have = j.from;
  } else {
    // The whole file: asked for so, or a Range the server did not honour (the part begins again).
    j.file = Storage.open(j.part, O_WRONLY | O_CREAT | O_TRUNC);
    j.have = 0;
    if (j.file && j.rq->resume) {
      saveTotal(j);
      saveTag(j, a);
    }
  }
  if (!j.file) {
    j.cardError.store(true);
    return false;
  }
  if (j.rq->progress) j.rq->progress(j.rq->ctx, j.have, j.total);
  return true;
}

bool onBody(void* ctx, const uint8_t* p, const size_t n) {
  Job& j = *static_cast<Job*>(ctx);
  // The piece before this one is on the card first: its buffer is the one read into next.
  waitWriter(j);
  noteRam(j, internalFree());
  if (j.cardError.load() || j.cardBusy.load()) return false;
  const uint64_t have = j.have;  // the writer has none in hand: read before it takes this one
  if (tooLarge(have + n, j.rq->maxBytes)) {
    j.tooLarge = true;
    return false;
  }
  j.stopWrites.store(false);
  handToWriter(j, p, n);
  if (j.rq->progress) j.rq->progress(j.rq->ctx, have + n, j.total);
  return true;
}

// What the stream's end means, when the job itself did not stop it.
Result resultOf(const End e) {
  switch (e) {
    case End::Whole:
      return Result::Done;
    case End::Cut:
      return Result::Cancelled;
    case End::NoWifi:
      return Result::NoWifi;
    case End::Busy:
      return Result::Busy;
    case End::LowMemory:
      return Result::LowMemory;
    case End::Refused:
      return Result::Refused;
    case End::Yielded:
      return Result::Yielded;
    case End::Short:
    case End::Stalled:
    case End::Stopped:
    case End::NoAnswer:
    case End::NoMemory:
    case End::Floor:
      break;
  }
  return Result::Failed;
}

// 7a-18: the main task has the network (a download on the download task gave it way): wait for it to be done, the
// caller's cancel asked meanwhile. False: cancelled. 7a-19: or the earbuds' radio had Wi-Fi let go for it.
bool waitForNetwork(Job& j) {
  const uint32_t t0 = millis();
  bool earbuds = false;
  while (wantedNow()) {
    earbuds = earbuds || earbudsWaitNow();
    if (cancelNow(j)) return false;
    delay(50);
  }
  audio::log::line("download: gave the network way to %s for %lu ms: going on from %llu bytes",
                   earbuds ? "the earbuds' radio" : "the main task", static_cast<unsigned long>(millis() - t0),
                   static_cast<unsigned long long>(j.have));
  return true;
}

// 7a-19: on the download task, before a connection: the earbud link settles (starting, looking for the earbuds, or
// Wi-Fi just let go for its start): wait (kEarbudsWaitMs at most), so the connection gets the settings that fit once it
// has (fast when no earbuds were found). cancel: asked meanwhile. False: cancelled.
template <typename Cancelled>
bool waitForEarbuds(Cancelled cancelled) {
  if (!bg::onTask() || !earbudsWaitNow()) return true;
  const uint32_t t0 = millis();
  while (earbudsWaitNow() && millis() - t0 < kEarbudsWaitMs) {
    if (cancelled()) return false;
    delay(100);
  }
  audio::log::line("download: waited %lu ms for the earbud link (starting, or looking for the earbuds)%s: goes on %s",
                   static_cast<unsigned long>(millis() - t0), earbudsWaitNow() ? ", NOT settled" : "",
                   dl::modeName(fast::modeNow()));
  return true;
}

struct FetchJob {
  const Fetch* f = nullptr;
  uint64_t bytes = 0;
  bool tooLarge = false;
  bool cancelled = false;
};

}  // namespace

bool available() { return true; }

bool networkWanted() { return wantedNow(); }

bool join(char* why, const size_t cap) {
  if (cap) why[0] = '\0';
  return joinNow(why, cap);
}

Outcome download(const Request& rq) {
  Outcome out;
  if (!rq.url || !rq.path || !rq.path[0]) {
    out.result = Result::Failed;
    snprintf(out.reason, sizeof(out.reason), "no address or path");
    return out;
  }
  Job j;
  j.rq = &rq;
  snprintf(j.part, sizeof(j.part), "%s.part", rq.path);
  snprintf(j.len, sizeof(j.len), "%s.len", j.part);
  snprintf(j.tag, sizeof(j.tag), "%s.tag", j.part);
  if (rq.resume) {
    // A part of an earlier try is gone on from when the size it was begun for is on the card too.
    HalFile t = Storage.open(j.len, O_RDONLY);
    uint32_t held = 0;
    if (t && t.read(reinterpret_cast<uint8_t*>(&held), sizeof(held)) == static_cast<int>(sizeof(held))) {
      j.heldTotal = held;
    }
    // 7a-27: or the version it was begun from (Request::byPieces).
    if (rq.byPieces) {
      HalFile v = Storage.open(j.tag, O_RDONLY);
      if (v) {
        const int n = v.read(reinterpret_cast<uint8_t*>(j.heldTag), sizeof(j.heldTag) - 1);
        j.heldTag[n > 0 ? n : 0] = '\0';
        j.tagged = n > 0;
      }
    }
    j.from = resumeFromTagged(sizeOf(j.part), j.heldTotal, j.tagged);
    if (j.from == 0) j.heldTotal = 0;
  }
  if (j.from == 0) {
    // Nothing to go on from (or not asked to): what an earlier try left goes now, not when the answer comes.
    dropPartOf(j);
  }
  const uint64_t startFrom = j.from;
  StreamResult s;
  const uint32_t startedMs = millis();
  noteRam(j, internalFree());
  bool fastSeen = false;
  bool besideSeen = false;
  int wholeAgain = 0;
  bool slowRetried = false;  // 7a-23: asked once more for a server that did not answer in time (slowRetryDue())
  char host[64];
  hostOf(rq.url, host, sizeof(host));
  for (;;) {
    if (!waitForEarbuds([&j]() { return cancelNow(j); })) break;
    char range[48 + sizeof(j.heldTag) + 16];
    rangeLine(j.from, range, sizeof(range));
    // 7a-27: a part gone on from by its version: the rest only if it is still that version (else the whole file).
    if (j.from > 0 && j.tagged && j.heldTag[0]) {
      const size_t used = strlen(range);
      snprintf(range + used, sizeof(range) - used, "If-Range: %s\r\n", j.heldTag);
    }
    StreamAsk a;
    a.url = rq.url;
    a.extra = range;
    a.partial = j.from > 0;
    a.ctx = &j;
    a.cut = &onCut;
    a.head = &onHead;
    a.body = &onBody;
    a.twoPieces = true;
    a.settle = &onSettle;
    a.headWaitMs = slowRetried ? kSlowHeadWaitMs : 0;
    j.mode = fast::modeNow();
    a.mode = j.mode;
    (j.mode == dl::Mode::Fast ? fastSeen : besideSeen) = true;
    j.changed = false;
    j.modeChanged = false;
    j.askedAtUs = static_cast<uint32_t>(micros());
    j.connections++;
    {
#if CF_RADIO_SIM
      std::lock_guard<std::recursive_mutex> turn(g_simTurns);
#endif
      s = stream(a, true);
    }
    waitWriter(j);  // settle() did, unless the request ended before its first piece
    if (j.file) j.file.close();
    noteRam(j, s.lowestInternal);
    const bool stoppedHere = j.cancelled || j.tooLarge || j.cardError.load() || j.cardBusy.load();
    const bool reopen = !stoppedHere && (j.modeChanged || s.end == End::Yielded);
    if (reopen && j.connections < kMaxReconnects) {
      if (s.end == End::Yielded && !waitForNetwork(j)) break;
      if (j.modeChanged) {
        audio::log::line("download: Bluetooth went %s: the rest comes %s (%llu bytes on the card)",
                         fast::modeNow() == dl::Mode::Fast ? "off" : "on", dl::modeName(fast::modeNow()),
                         static_cast<unsigned long long>(j.have));
      }
      // The rest from the part, as a later try would (the size it was begun for is on the card); a file the server
      // did not say the size of, or one not kept as a part, comes again whole.
      const uint64_t have = j.have;
      if (rq.resume && have > 0 && (j.total > have || (j.total == 0 && j.tagged))) {
        j.from = have;
        j.heldTotal = j.total;
      } else {
        dropPartOf(j);
        j.from = j.heldTotal = 0;
        j.have = 0;
      }
      continue;
    }
    // 7a-23: a server that sent no answer in the usual wait gets one more try with a longer one, on the download task
    // (a chapter, an episode: a main-task request keeps its screen waiting meanwhile); only then does the file fail.
    if (!stoppedHere && bg::onTask() && slowRetryDue(s.end, s.headLate, slowRetried)) {
      slowRetried = true;
      audio::log::line("download: %s in time (%s): asked once more, waiting up to %lu s for the answer",
                       s.error[0] ? s.error : "no answer", host, static_cast<unsigned long>(kSlowHeadWaitMs / 1000));
      continue;
    }
    const bool again = j.changed || (s.end == End::Refused && rangeRefused(j.from, s.code));
    if (!again || wholeAgain++ >= 1) break;
    // The server's file is not the one the part was begun from: the part goes, and the file is asked for whole.
    audio::log::line("download: the part on the card (%llu bytes) is not of this file any more: asked for whole",
                     static_cast<unsigned long long>(j.from));
    dropPartOf(j);
    j.from = j.heldTotal = 0;
    j.have = 0;
  }
  Result res = j.cancelled          ? Result::Cancelled
               : j.tooLarge         ? Result::TooLarge
               : j.cardError.load() ? Result::CardError
               : j.cardBusy.load()  ? Result::Failed
               : s.end == End::Yielded || j.modeChanged ? Result::Failed
                                                        : resultOf(s.end);
  if (j.changed && res == Result::Failed) snprintf(out.reason, sizeof(out.reason), "the file changed on the server");
  if (j.cardBusy.load()) snprintf(out.reason, sizeof(out.reason), "the audio kept the card busy");
  if (j.connections >= kMaxReconnects && (j.modeChanged || s.end == End::Yielded)) {
    snprintf(out.reason, sizeof(out.reason), "%d connections: given up for now", j.connections);
  }
  const uint64_t have = j.have;
  if (res == Result::Done) {
    if (!complete(true, have, j.total)) {
      res = Result::Failed;
      snprintf(out.reason, sizeof(out.reason), "%llu of %llu bytes came", static_cast<unsigned long long>(have),
               static_cast<unsigned long long>(j.total));
    } else if (!Storage.replaceFile(j.part, rq.path)) {
      res = Result::CardError;
      snprintf(out.reason, sizeof(out.reason), "the file could not be put in place");
    } else {
      removeIf(j.len);
      removeIf(j.tag);
    }
  }
  if (res != Result::Done) {
    // A part stays for the next try, unless there is none to be (no resume, too large, the address refused).
    if (!rq.resume || res == Result::TooLarge || (res == Result::Refused && dropPartAfter(s.code))) {
      dropPartOf(j);
    }
    if (!out.reason[0]) snprintf(out.reason, sizeof(out.reason), "%s", s.error[0] ? s.error : endName(s.end));
  }
  out.result = res;
  out.mode = j.mode;
  out.httpStatus = s.code;
  out.total = j.total;
  out.bytes = res == Result::Done ? have : sizeOf(j.part);
  out.partKept = res != Result::Done && out.bytes > 0;
  out.resumable = out.partKept && resumeFromTagged(out.bytes, j.total, j.tagged) > 0;
  out.floorCut = s.end == End::Floor;
  out.begunAgain = j.begunAgain;
  if (slowRetried) {
    audio::log::line("download: the second try with the longer wait for %s: %s%s%s", host, resultName(res),
                     out.reason[0] ? ", " : "", out.reason);
  }
  // The path last: a long one is what a full log line cuts.
  audio::log::line("download: %s from %s%s%s (HTTP %d, %llu of %llu bytes) to %s", resultName(res), host,
                   out.reason[0] ? ": " : "", out.reason, out.httpStatus, static_cast<unsigned long long>(out.bytes),
                   static_cast<unsigned long long>(out.total), rq.path);
  // 7a-18: the settings, the bytes this call brought, its time and speed, and where the time went. Network: all but
  // the waits for the card's writer (the connection, its handshake and the answer's head - "opening" - included);
  // the card's writes and the audio ring's waits ran beside it, on the writer.
  const uint64_t allUs = static_cast<uint64_t>(millis() - startedMs) * 1000;
  const uint64_t netUs = allUs > j.stallUs ? allUs - j.stallUs : 0;
  const uint64_t brought = j.written;
  const auto ms = [](const uint64_t us) { return static_cast<unsigned long>(us / 1000); };
  const auto rate = [](const uint64_t bytes, const uint64_t us) {
    return static_cast<unsigned long>(us ? bytes * 1000000ull / us : 0);
  };
  audio::log::line("download: mode %s%s | %llu bytes in %lu.%lu s = %lu B/s (from byte %llu, %d connection%s) | "
                   "lowest internal RAM %lu",
                   fastSeen && besideSeen ? "fast and beside Bluetooth" : dl::modeName(j.mode),
                   fastSeen && besideSeen ? " (it changed)" : "", static_cast<unsigned long long>(brought),
                   static_cast<unsigned long>(allUs / 1000000), static_cast<unsigned long>(allUs / 100000 % 10),
                   rate(brought, allUs), static_cast<unsigned long long>(startFrom), j.connections,
                   j.connections == 1 ? "" : "s", static_cast<unsigned long>(j.lowest));
  audio::log::line("download: time: network %lu ms (opening %lu; %lu B/s while on it), card %lu ms in %lu writes "
                   "(%lu B/s while writing; the network waited %lu ms for it), audio ring %lu ms",
                   ms(netUs), ms(j.openUs), rate(brought, netUs > j.openUs ? netUs - j.openUs : 0),
                   ms(j.cardUs), static_cast<unsigned long>(j.writes.load()), rate(brought, j.cardUs),
                   ms(j.stallUs), ms(j.ringUs));
  return out;
}

void dropPart(const char* path) {
  if (!path || !path[0]) return;
  char p[320];
  for (const char* tail : {".part", ".part.len", ".part.tag"}) {
    snprintf(p, sizeof(p), "%s%s", path, tail);
    removeIf(p);
  }
}

Outcome fetch(const Fetch& f) {
  Outcome out;
  FetchJob j;
  j.f = &f;
  StreamAsk a;
  a.url = f.url;
  a.extra = f.extra ? f.extra : "";
  a.method = f.method;
  a.send = f.send;
  a.sendLen = f.sendLen;
  a.pieceBytes = f.pieceBytes;
  if (f.head) {
    a.head = [](void* ctx, const Answer& ans) {
      const FetchJob& fj = *static_cast<FetchJob*>(ctx);
      fj.f->head(fj.f->ctx, ans);
      return true;
    };
  }
  a.ctx = &j;
  a.cut = [](void* ctx) {
    FetchJob& fj = *static_cast<FetchJob*>(ctx);
    if (!fj.cancelled && fj.f->cancel && fj.f->cancel(fj.f->ctx)) fj.cancelled = true;
    return fj.cancelled;
  };
  a.body = [](void* ctx, const uint8_t* p, const size_t n) {
    FetchJob& fj = *static_cast<FetchJob*>(ctx);
    if (tooLarge(fj.bytes + n, fj.f->maxBytes)) {
      fj.tooLarge = true;
      return false;
    }
    fj.bytes += n;
    if (fj.f->body && !fj.f->body(fj.f->ctx, p, n)) {
      fj.cancelled = true;  // the caller's own reason (a feed that is not XML)
      return false;
    }
    return true;
  };
  // A feed or a page goes over a connection with the settings of the moment; one that changes midway is read on (it
  // is not long, and a parser cannot go back to the start of it).
  // 7a-19: on the download task, after the earbud link has settled.
  if (!waitForEarbuds([&j]() {
        if (!j.cancelled && j.f->cancel && j.f->cancel(j.f->ctx)) j.cancelled = true;
        return j.cancelled;
      })) {
    out.result = Result::Cancelled;
    return out;
  }
  a.mode = fast::modeNow();
#if CF_RADIO_SIM
  std::lock_guard<std::recursive_mutex> turn(g_simTurns);
#endif
  const StreamResult s = (f.url && f.url[0]) ? stream(a, false) : StreamResult{};
  out.mode = a.mode;
  out.result = j.cancelled ? Result::Cancelled : j.tooLarge ? Result::TooLarge : resultOf(s.end);
  out.httpStatus = s.code;
  out.bytes = j.bytes;
  if (out.result != Result::Done) {
    snprintf(out.reason, sizeof(out.reason), "%s", s.error[0] ? s.error : endName(s.end));
  }
  return out;
}

#else  // a build without the radio's network code

bool available() { return false; }

bool networkWanted() { return false; }

bool join(char* why, const size_t cap) {
  snprintf(why, cap, "not in this build");
  return false;
}

Outcome download(const Request&) {
  Outcome out;
  out.result = Result::NotAvailable;
  return out;
}

Outcome fetch(const Fetch&) {
  Outcome out;
  out.result = Result::NotAvailable;
  return out;
}

void dropPart(const char*) {}

#endif

}  // namespace radio::card
