#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include <Arduino.h>
#include <HalStorage.h>
#include <PsramAlloc.h>
#include <freertos/FreeRTOS.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "BookDownloads.h"
#include "activities/RenderLock.h"
#include "apps/AppStorage.h"
#include "audio/AudioLog.h"
#include "audio/AudioPlayer.h"
#include "audio/BookChapterList.h"
#include "audio/BookLibrary.h"
#include "network/NetSession.h"
#include "radio/BackgroundTask.h"
#include "radio/CardDownload.h"
#include "radio/DownloadRules.h"
#include "radio/FastDownload.h"

namespace apps::audiobooks::downloads {

namespace {

constexpr const char* kApp = "audiobooks";
constexpr const char* kFile = "downloads.bin";
constexpr size_t kListMax = 160 * 1024;                // a chapter list (600 chapters with their addresses: ~130 KB)
constexpr uint64_t kRoomMargin = 16ull * 1024 * 1024;  // free space kept on the card beyond a book's rest
constexpr uint64_t kCoverMax = 150 * 1024;             // the audio apps' picture limit
constexpr int kCoverTries = 3;                          // 7a-19: a book's cover asked for at most this often a run

dlq::Queue* g_queue = nullptr;
bool g_loaded = false;
std::atomic<uint32_t> g_version{0};
std::atomic<int> g_chapterPermille{0};

dlq::Queue& theQueue() {
  if (!g_queue) {
    void* mem = psram::alloc(sizeof(dlq::Queue));
    if (!mem) std::abort();  // a few KB of PSRAM: never short in practice
    g_queue = new (mem) dlq::Queue();
  }
  return *g_queue;
}

bool writeText(const char* path, const std::string& text) {
  char tmp[300];
  snprintf(tmp, sizeof(tmp), "%s.tmp", path);
  {
    HalFile f = Storage.open(tmp, O_WRONLY | O_CREAT | O_TRUNC);
    if (!f) return false;
    const bool ok = f.write(reinterpret_cast<const uint8_t*>(text.data()), text.size()) == text.size();
    f.close();
    if (!ok) {
      Storage.remove(tmp);
      return false;
    }
  }
  return Storage.replaceFile(tmp, path);
}

bool copyFile(const char* from, const char* to, const uint64_t max) {
  HalFile in = Storage.open(from, O_RDONLY);
  if (!in || in.fileSize64() == 0 || in.fileSize64() > max) return false;
  char tmp[300];
  snprintf(tmp, sizeof(tmp), "%s.tmp", to);
  HalFile out = Storage.open(tmp, O_WRONLY | O_CREAT | O_TRUNC);
  if (!out) return false;
  uint8_t buf[512];
  bool ok = true;
  for (;;) {
    const int n = in.read(buf, sizeof(buf));
    if (n <= 0) break;
    if (out.write(buf, static_cast<size_t>(n)) != static_cast<size_t>(n)) {
      ok = false;
      break;
    }
  }
  out.close();
  if (!ok) {
    Storage.remove(tmp);
    return false;
  }
  return Storage.replaceFile(tmp, to);
}

// The chapter list in /audiobooks/<folder> (PSRAM: a long book's is over 100 KB). False: none, or not one.
bool readList(const char* folder, audio::ListedBook& out) {
  char path[300];
  snprintf(path, sizeof(path), "%s/%s/%s", audio::kBooksDir, folder, audio::kBookChapterList);
  HalFile f = Storage.open(path, O_RDONLY);
  if (!f) return false;
  const size_t size = static_cast<size_t>(f.fileSize64());
  if (size == 0 || size > kListMax) return false;
  char* text = static_cast<char*>(psram::alloc(size + 1));
  if (!text) return false;
  const bool ok = f.read(text, size) == static_cast<int>(size);
  f.close();
  text[ok ? size : 0] = '\0';
  psram::Scope psramFirst;
  const bool parsed = ok && audio::parseChapterList(text, out);
  free(text);
  return parsed;
}

// The LibriVox book the folder holds (its chapter list says), 0: none or not a download.
uint32_t librivoxIn(const char* folder) {
  audio::ListedBook listed;
  return readList(folder, listed) ? listed.librivox : 0;
}

// The chapters of a listed book whose files are on the card (they come in order: the first missing one ends them).
int chaptersOnCard(const char* folder, const audio::ListedBook& listed) {
  char path[400];
  int n = 0;
  for (const audio::ListedChapter& c : listed.chapters) {
    snprintf(path, sizeof(path), "%s/%s/%s", audio::kBooksDir, folder, c.file.c_str());
    if (!Storage.exists(path)) break;
    n++;
  }
  return n;
}

uint64_t folderBytes(const char* path, const int depth) {
  HalFile dir = Storage.open(path, O_RDONLY);
  if (!dir || !dir.isDirectory()) return 0;
  uint64_t total = 0;
  char name[256];
  for (HalFile e = dir.openNextFile(); e; e = dir.openNextFile()) {
    if (!e.isDirectory()) {
      total += e.fileSize64();
      continue;
    }
    if (depth >= 2) continue;
    e.getName(name, sizeof(name));
    const std::string sub = std::string(path) + "/" + name;
    e.close();
    total += folderBytes(sub.c_str(), depth + 1);
  }
  return total;
}

}  // namespace

// ---- The queue ----------------------------------------------------------------------------------------------------

void load() {
  if (g_loaded) return;
  g_loaded = true;
  dlq::Queue& q = theQueue();
  void* mem = psram::alloc(sizeof(dlq::Queue::Saved));
  if (!mem) return;
  auto* saved = static_cast<dlq::Queue::Saved*>(mem);
  if (apps::storage::load(kApp, kFile, saved, sizeof(*saved))) {
    if (q.restore(*saved)) {
      q.interrupted();  // 7a-20: nothing goes on by itself; each paused book waits for Download now
      audio::log::line("audiobook downloads: %d books in the queue, paused until Download now", q.count());
    } else {
      audio::log::line("audiobook downloads: the saved queue was not read (not this build's)");
    }
  }
  free(mem);
}

dlq::Queue& queue() { return theQueue(); }

void save() {
  g_version.fetch_add(1);
  dlq::Queue& q = theQueue();
  if (q.empty()) {
    apps::storage::remove(kApp, kFile);
    return;
  }
  void* mem = psram::alloc(sizeof(dlq::Queue::Saved));
  if (!mem) return;
  auto* saved = static_cast<dlq::Queue::Saved*>(mem);
  q.save(*saved);
  apps::storage::save(kApp, kFile, saved, sizeof(*saved));
  free(mem);
}

uint32_t version() { return g_version.load(); }
int chapterPermille() { return g_chapterPermille.load(); }

Added add(const librivox::Book& book, const char* pageCover, const bool audioPlaying, char* folder, const size_t cap) {
  if (cap) folder[0] = '\0';
  if (!book.downloadable()) return Added::NotOffered;
  dlq::Queue& q = theQueue();
  if (q.find(book.id) >= 0) return Added::Already;
  if (q.count() >= dlq::kMax) return Added::Full;
  Storage.mkdir(audio::kBooksDir);
  // Its folder: the one a download of it was begun in (its chapter list names the book), else the first name free.
  char name[dlq::kFolderBytes];
  char path[300];
  bool found = false;
  for (int n = 1; n <= 9 && !found; n++) {
    librivox::folderName(book.author, book.title, book.id, n, name, sizeof(name));
    snprintf(path, sizeof(path), "%s/%s", audio::kBooksDir, name);
    if (!Storage.exists(path)) {
      found = Storage.mkdir(path);
      if (!found) break;
    } else if (librivoxIn(name) == book.id) {
      found = true;
    }
  }
  if (!found) {
    audio::log::line("audiobook downloads: no folder for the book could be made");
    return Added::CardError;
  }
  // The chapter list first: the book is known whole before any of it is on the card.
  char list[340];
  snprintf(list, sizeof(list), "%s/%s", path, audio::kBookChapterList);
  {
    psram::Scope psramFirst;  // the list's text (a few KB, more for a long book)
    if (!writeText(list, librivox::chapterList(book))) {
      audio::log::line("audiobook downloads: the chapter list could not be written in %s", path);
      return Added::CardError;
    }
  }
  char cover[340];
  snprintf(cover, sizeof(cover), "%s/cover.jpg", path);
  if (pageCover && pageCover[0] && !Storage.exists(cover)) copyFile(pageCover, cover, kCoverMax);
  // How much of it is on the card already (a download cancelled before, now asked for again).
  int done = 0;
  {
    psram::Scope psramFirst;
    audio::ListedBook listed;
    if (readList(name, listed)) done = chaptersOnCard(name, listed);
  }
  const dlq::Queue::Add a = q.add(book.id, name, book.title, done, book.chapterCount(), audioPlaying);
  snprintf(folder, cap, "%s", name);
  audio::log::line("audiobook downloads: %s (LibriVox %lu, %d chapters, %d on the card) %s", name,
                   static_cast<unsigned long>(book.id), book.chapterCount(), done,
                   a == dlq::Queue::Add::Waits ? "waits for the audio to pause" : "queued");
  save();
  switch (a) {
    case dlq::Queue::Add::Starts:
      return Added::Starts;
    case dlq::Queue::Add::Waits:
      return Added::Waits;
    case dlq::Queue::Add::Already:
      return Added::Already;
    case dlq::Queue::Add::Full:
      return Added::Full;
  }
  return Added::Full;
}


// ---- The work on the download task (7a-18) ---------------------------------------------------------------------

namespace {

constexpr int kChanges = 8;

// What the download task and the main task share besides the queue (PSRAM: made once, kept).
struct Work {
  std::atomic<bool> wanted{false};    // start() asked: the task's next turn looks at the queue
  std::atomic<bool> busy{false};      // the task is on the queue
  std::atomic<bool> stopOne{false};   // the book coming in stops (its X, deleted)
  std::atomic<bool> pause{false};     // Pause downloads
  std::atomic<uint32_t> leftS{radio::dl::kUnknown};  // its time left, or kUnknown while not known
  portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;  // the fields below
  char running[dlq::kFolderBytes] = "";        // the folder coming in now
  char changed[kChanges][dlq::kFolderBytes] = {};  // the last changes, by seq % kChanges
  uint32_t seq = 0;
  char pendingDelete[300] = "";  // a book deleted while it came in (main task only)
  // The download task's: the speed of the book coming in.
  radio::dl::RateMeter rate;
  radio::dl::Mode rateMode = radio::dl::Mode::BesideBluetooth;
  uint64_t lastHave = 0;       // the chapter's bytes at its last progress
  bool chapterBegins = false;  // its first progress is where it starts (a part goes on from its end)
  // 7a-20: the card's figures (what the audiobooks take, what is free), counted once on this task and kept (lock).
  std::atomic<bool> figuresWanted{false};
  bool figuresTried = false;  // counted (or tried) since the start-up or the last deletion
  bool figuresKnown = false;
  uint64_t booksBytes = 0;
  uint64_t freeBytes = 0;
  uint64_t bookRestBytes = 0;  // the chapters after the one coming in, by their lengths
  uint32_t quietSinceMs = 0;   // main task: since when nothing has played with a book waiting for the audio
  bool started = false;        // main task: the queue was read at start-up
};
Work* g_work = nullptr;

Work& work() {
  if (!g_work) {
    void* mem = psram::alloc(sizeof(Work));
    if (!mem) std::abort();  // a few KB of PSRAM: never short in practice
    g_work = new (mem) Work();
  }
  return *g_work;
}

void setRunning(const char* folder) {
  Work& w = work();
  taskENTER_CRITICAL(&w.lock);
  snprintf(w.running, sizeof(w.running), "%s", folder ? folder : "");
  taskEXIT_CRITICAL(&w.lock);
}

bool runningIs(const char* folder) {
  Work& w = work();
  taskENTER_CRITICAL(&w.lock);
  const bool is = w.running[0] && strcmp(w.running, folder) == 0;
  taskEXIT_CRITICAL(&w.lock);
  return is;
}

void noteChanged(const char* folder) {
  Work& w = work();
  taskENTER_CRITICAL(&w.lock);
  snprintf(w.changed[w.seq % kChanges], sizeof(w.changed[0]), "%s", folder);
  w.seq++;
  taskEXIT_CRITICAL(&w.lock);
  g_version.fetch_add(1);
}

enum class Stop : uint8_t { None, Book, Pause, Audio, Sleep };

// Asked every few ms during a transfer (the download task): what ends the chapter coming in now.
Stop stopNow() {
  Work& w = work();
  if (radio::bg::sleepAsked()) return Stop::Sleep;
  if (w.pause.load()) return Stop::Pause;
  if (radio::bg::audioWanted()) return Stop::Audio;  // play wins
  if (w.stopOne.load()) return Stop::Book;
  return Stop::None;
}

// The chapter's progress: the bar, and the speed and time left of the book.
void onProgress(const uint64_t have, const uint64_t total) {
  Work& w = work();
  const int pm = total > 0 ? static_cast<int>(std::min<uint64_t>(1000, have * 1000 / total)) : 0;
  g_chapterPermille.store(pm);
  const uint32_t now = millis();
  // A change of settings (Bluetooth turned off for speed) starts the measure again: the speed before says nothing of
  // the speed after.
  const radio::dl::Mode mode = radio::fast::modeNow();
  if (!w.rate.running() || mode != w.rateMode) {
    w.rate.restart(now);
    w.rateMode = mode;
  } else if (!w.chapterBegins && have >= w.lastHave) {
    w.rate.add(have - w.lastHave, now);  // the bytes that came; the next chapter's carry on the same measure
  }
  w.chapterBegins = false;
  w.lastHave = have;
  const uint64_t left = w.bookRestBytes + (total > have ? total - have : 0);
  w.leftS.store(w.rate.known(now) ? radio::dl::secondsLeft(left, w.rate.bytesPerSecond(now)) : radio::dl::kUnknown);
}

bool fetchCover(const char* folder, const char* url) {
  char path[300];
  snprintf(path, sizeof(path), "%s/%s/cover.jpg", audio::kBooksDir, folder);
  if (Storage.exists(path) || !url || !url[0]) return true;
  radio::card::Request rq;
  rq.url = url;
  rq.path = path;
  rq.resume = false;
  rq.maxBytes = kCoverMax;
  rq.cancel = [](void*) { return stopNow() != Stop::None; };
  const radio::card::Outcome o = radio::card::download(rq);
  if (o.result != radio::card::Result::Done) return false;
  // A JPEG, or nothing (the covers are made from JPEGs).
  HalFile f = Storage.open(path, O_RDONLY);
  uint8_t head[2] = {};
  const bool jpeg = f && f.read(head, 2) == 2 && head[0] == 0xFF && head[1] == 0xD8;
  f.close();
  if (!jpeg) Storage.remove(path);
  return jpeg;
}

// ---- The card's figures (7a-20) ----
// The free space is counted from the card's whole FAT (SdFat keeps no count; 4.4 to 5.3 s on the owner's 32 GB card,
// the card held meanwhile, 7a-19 logs): on the main loop it froze the screen (A3, 7a-18b: 5.8 s as Audiobooks opened;
// 7a-19: 7.7 s at start-up while a run counted it). Now it is counted on the download task only, once per start-up
// (or after a book is deleted), when a run first needs it or the Downloads page asks; the figure is kept and the
// chapters that come are taken off it. Download task.
void countFigures(const char* why) {
  Work& w = work();
  const uint32_t t0 = millis();
  const uint64_t books = folderBytes(audio::kBooksDir, 0);
  const uint32_t walkMs = millis() - t0;
  uint64_t used = 0;
  const uint64_t total = Storage.sdTotalBytes();
  const bool known = total > 0 && Storage.sdUsedBytes(used) && used <= total;
  taskENTER_CRITICAL(&w.lock);
  w.figuresTried = true;
  w.figuresKnown = known;
  w.booksBytes = books;
  w.freeBytes = known ? total - used : 0;
  taskEXIT_CRITICAL(&w.lock);
  g_version.fetch_add(1);
  audio::log::line("audiobook downloads: the card's figures counted on the download task (%s) in %lu ms (the "
                   "audiobooks' folders %lu ms): audiobooks %llu MB, %s%llu MB free; kept",
                   why, static_cast<unsigned long>(millis() - t0), static_cast<unsigned long>(walkMs),
                   static_cast<unsigned long long>(books >> 20), known ? "" : "NOT KNOWN, ",
                   static_cast<unsigned long long>(known ? (total - used) >> 20 : 0));
}

bool keptFree(uint64_t& free) {
  Work& w = work();
  taskENTER_CRITICAL(&w.lock);
  const bool known = w.figuresKnown;
  free = w.freeBytes;
  taskEXIT_CRITICAL(&w.lock);
  return known;
}

// A chapter came: its bytes are taken off the free figure and put on the audiobooks'.
void figuresWrote(const uint64_t bytes) {
  Work& w = work();
  taskENTER_CRITICAL(&w.lock);
  w.freeBytes = w.freeBytes > bytes ? w.freeBytes - bytes : 0;
  w.booksBytes += bytes;
  taskEXIT_CRITICAL(&w.lock);
}

// What ended a book's turn besides its own outcome: the whole run stops (no network, short of memory) or not.
bool g_runStops = false;
// 7a-20: what stopped the book coming in (Audio, Pause, Sleep), as runBook() saw it: the run's end acts on that, not on
// a second look (a play that failed at once had left the book Running with no run, 7a-19 log at 486 s).
Stop g_stoppedBy = Stop::None;

// One book: its chapters not on the card yet, in order. Ends at the first that does not come whole.
dlq::Outcome runBook(const uint32_t id) {
  dlq::Queue& q = theQueue();
  Work& w = work();
  char folder[dlq::kFolderBytes];
  {
    RenderLock lock;
    const int at = q.find(id);
    if (at < 0) return dlq::Outcome::Done;
    snprintf(folder, sizeof(folder), "%s", q.at(at).folder);
  }
  setRunning(folder);
  audio::ListedBook listed;  // its strings in PSRAM (readList())
  if (!readList(folder, listed) || listed.chapters.empty()) {
    audio::log::line("audiobook downloads: %s has no chapter list: failed", folder);
    return dlq::Outcome::Failed;
  }
  const int total = static_cast<int>(listed.chapters.size());
  int done = chaptersOnCard(folder, listed);
  // Room on the card for the rest of it (its length at 8 KB a second), with a margin.
  uint64_t rest = 0;
  for (int k = done; k < total; k++) {
    rest += static_cast<uint64_t>(listed.chapters[k].lengthMs) / 1000 * librivox::kBytesPerSecond;
  }
  {
    // 7a-20: the kept figure (counted once per start-up on this task, countFigures()).
    uint64_t free = 0;
    if (!keptFree(free)) countFigures("a book's room");
    if (keptFree(free)) {
      if (free < rest + kRoomMargin) {
        audio::log::line("audiobook downloads: %s: %llu MB to come, %llu MB free on the card: not started", folder,
                         static_cast<unsigned long long>(rest >> 20), static_cast<unsigned long long>(free >> 20));
        return dlq::Outcome::NoRoom;
      }
    } else {
      audio::log::line("audiobook downloads: the card's free space is not known: going on");
    }
  }
  // 7a-19 (B4): a cover not fetched now (the network, a stop) is tried again after each chapter (kCoverTries a book at
  // most); the book's list entry is read again when it comes (BookLibrary.cpp: its picture joins the signature).
  int coverTries = 1;
  bool haveCover = fetchCover(folder, listed.cover.c_str());
  {
    RenderLock lock;
    q.chapterDone(id, done);
  }
  audio::log::line("audiobook downloads: %s: %d of %d chapters on the card, about %llu MB to come", folder, done, total,
                   static_cast<unsigned long long>(rest >> 20));
  w.rate.stop();
  while (done < total) {
    const audio::ListedChapter& c = listed.chapters[done];
    char path[400];
    snprintf(path, sizeof(path), "%s/%s/%s", audio::kBooksDir, folder, c.file.c_str());
    if (Storage.exists(path)) {
      done++;  // on the card already (a chapter after one that was missing)
      continue;
    }
    if (c.url.empty()) {
      audio::log::line("audiobook downloads: chapter %d of %s has no address: failed", done + 1, folder);
      return dlq::Outcome::Failed;
    }
    // The chapters after this one, for the time left (their lengths at LibriVox's rate).
    w.bookRestBytes = 0;
    for (int k = done + 1; k < total; k++) {
      w.bookRestBytes += static_cast<uint64_t>(listed.chapters[k].lengthMs) / 1000 * librivox::kBytesPerSecond;
    }
    g_chapterPermille.store(0);
    w.chapterBegins = true;
    Stop stop = Stop::None;
    radio::card::Request rq;
    char url[512];  // 7a-21: www.archive.org's redirect hop skipped (LibriVox.h directUrl())
    rq.url = librivox::directUrl(c.url.c_str(), url, sizeof(url)) ? url : c.url.c_str();
    rq.path = path;
    rq.resume = true;
    rq.maxBytes = librivox::kMaxFileBytes;
    rq.ctx = &stop;
    rq.cancel = [](void* p) {
      Stop& st = *static_cast<Stop*>(p);
      if (st == Stop::None) st = stopNow();
      return st != Stop::None;
    };
    rq.progress = [](void*, const uint64_t have, const uint64_t whole) { onProgress(have, whole); };
    const uint32_t t0 = millis();
    const radio::card::Outcome o = radio::card::download(rq);
    if (o.result == radio::card::Result::Done) {
      done++;
      g_chapterPermille.store(0);
      audio::log::line("audiobook downloads: chapter %d of %d of %s: %llu KB in %lu s (%s)", done, total, folder,
                       static_cast<unsigned long long>(o.bytes >> 10),
                       static_cast<unsigned long>((millis() - t0) / 1000), radio::dl::modeName(o.mode));
      {
        RenderLock lock;
        q.chapterDone(id, done);
        save();
      }
      figuresWrote(o.bytes);
      if (!haveCover && coverTries < kCoverTries && stopNow() == Stop::None) {
        coverTries++;
        haveCover = fetchCover(folder, listed.cover.c_str());
        audio::log::line("audiobook downloads: %s: its cover %s (try %d of %d)", folder,
                         haveCover ? "came" : "did not come", coverTries, kCoverTries);
      }
      noteChanged(folder);
      continue;
    }
    if (o.result == radio::card::Result::Cancelled) {
      if (stop == Stop::Book) {
        // Its X, or the book deleted: the chapter coming in goes (those on the card stay with the book).
        char part[420];
        snprintf(part, sizeof(part), "%s.part", path);
        if (Storage.exists(part)) Storage.remove(part);
        snprintf(part, sizeof(part), "%s.part.len", path);
        if (Storage.exists(part)) Storage.remove(part);
        audio::log::line("audiobook downloads: %s cancelled at chapter %d of %d", folder, done + 1, total);
        noteChanged(folder);
        return dlq::Outcome::Done;  // it has left the queue already: nothing more is done with it
      }
      audio::log::line("audiobook downloads: %s paused at chapter %d of %d (%s)", folder, done + 1, total,
                       stop == Stop::Audio   ? "a play was asked for: it goes on when the audio pauses"
                       : stop == Stop::Sleep ? "sleep or restart: it waits for Download now"
                                             : "Pause downloads");
      g_stoppedBy = stop;
      return stop == Stop::Audio ? dlq::Outcome::ForAudio : dlq::Outcome::Stopped;
    }
    using radio::card::Result;
    if (o.result == Result::NoWifi || o.result == Result::LowMemory || o.result == Result::Busy) {
      // Not the book's fault: the run stops here, the books paused, to go on when the app is next opened (or with
      // Download now). Short of memory reads as a pause too: it passes.
      audio::log::line("audiobook downloads: chapter %d of %s not fetched (%s: %s): the queue pauses", done + 1,
                       folder, radio::card::resultName(o.result), o.reason);
      g_runStops = true;
      return dlq::Outcome::Stopped;
    }
    audio::log::line("audiobook downloads: chapter %d of %s failed (%s): the book is paused", done + 1, folder,
                     radio::card::resultName(o.result));
    return dlq::Outcome::Failed;
  }
  audio::log::line("audiobook downloads: %s is on the card (%d chapters)", folder, total);
  noteChanged(folder);
  return dlq::Outcome::Done;
}

// The download task's turn.
void runJob() {
  Work& w = work();
  uint64_t keptNow = 0;
  if (w.figuresWanted.exchange(false) && !keptFree(keptNow)) countFigures("the Downloads page");
  if (!w.wanted.exchange(false)) return;
  dlq::Queue& q = theQueue();
  {
    RenderLock lock;
    if (q.next() < 0) return;
  }
  w.busy.store(true);
  w.pause.store(false);
  g_runStops = false;
  g_stoppedBy = Stop::None;
  audio::log::line("audiobook downloads: the queue goes on in the background (%d books)", q.count());
  int books = 0;
  Stop why = Stop::None;
  while ((why = stopNow()) == Stop::None || why == Stop::Book) {
    w.stopOne.store(false);
    uint32_t id = 0;
    {
      RenderLock lock;
      const int i = q.next();
      if (i < 0) break;
      id = q.at(i).id;
      if (!q.began(id)) continue;
      save();
    }
    const dlq::Outcome out = runBook(id);
    books++;
    {
      RenderLock lock;
      q.finished(id, out);
      save();
    }
    setRunning("");
    w.leftS.store(radio::dl::kUnknown);
    if (out == dlq::Outcome::ForAudio || out == dlq::Outcome::Stopped) {
      why = g_stoppedBy;
      break;
    }
  }
  if (why == Stop::Book) why = Stop::None;
  if (why != Stop::None || g_runStops) {
    // What it left: waiting for the audio a play asked for, or paused (Pause downloads, sleep, no network now). A run
    // that ran out of books leaves the rest as it is (one queued just now goes in the next run).
    RenderLock lock;
    q.sessionEnded(why == Stop::Audio);
    save();
  }
  setRunning("");
  w.leftS.store(radio::dl::kUnknown);
  g_chapterPermille.store(0);
  audio::log::line("audiobook downloads: the queue stops (%d books taken, %s)", books,
                   why == Stop::Audio   ? "a play was asked for: what is left waits for the audio to pause"
                   : why == Stop::Sleep ? "sleep or restart: paused until Download now"
                   : why == Stop::Pause ? "Pause downloads"
                   : g_runStops         ? "no network now: paused until Download now"
                                        : "nothing left to do");
  // 7a-23: nothing left to do means the queue is empty: a book whose chapter failed stays in it, paused, and is not
  // "finished" (7a-21 restarted quietly after such a failure).
  bool emptyNow;
  {
    RenderLock lock;
    emptyNow = q.empty();
  }
  w.busy.store(false);
  // 7a-21: the queue ran out with nothing left to do: the quiet restart (network/NetSession.h) at the next still moment.
  if (why == Stop::None && !g_runStops && books > 0 && emptyNow) net::downloadsFinished("the audiobook queue");
}

bool jobBusy() { return g_work && g_work->busy.load(); }

// 7a-20: how long nothing must have played (and no run be on) before the books a play stopped go on.
constexpr uint32_t kAudioQuietMs = 3000;

// The main task, every pass: the queue read at start-up (everything paused), the books a play stopped going on once
// nothing has played for kAudioQuietMs (on any screen: nothing opens; 7a-19 looked for the moment the audio went from
// playing to paused only, and missed it when the run was still ending then), the player's copy of a book that came,
// a deleted book's files.
void tickJob() {
  if (!radio::card::available()) return;
  Work& w = work();
  dlq::Queue& q = theQueue();
  const bool playing = audio::Player::get().playing();
  if (!w.started) {
    w.started = true;
    load();
  }
  const uint32_t nowMs = millis();
  if (playing || jobBusy() || !q.any(dlq::State::Waiting)) {
    w.quietSinceMs = nowMs;
  } else if (nowMs - w.quietSinceMs >= kAudioQuietMs) {
    {
      RenderLock lock;
      q.audioPaused();
      save();
    }
    audio::log::line("audiobook downloads: the audio paused: the queue goes on in the background");
    start();
  }
  // The player's copy of a book a chapter came to (it goes on into it), and a book deleted while it came in.
  static uint32_t playerSeq = 0;
  const uint32_t now = changeSeq();
  char folder[dlq::kFolderBytes];
  for (; playerSeq < now; playerSeq++) {
    if (!changeAt(playerSeq, folder, sizeof(folder))) continue;
    char path[300];
    snprintf(path, sizeof(path), "%s/%s", audio::kBooksDir, folder);
    audio::Player::get().refreshBook(path);
  }
  if (w.pendingDelete[0]) {
    const char* f = strrchr(w.pendingDelete, '/');
    if (!runningIs(f ? f + 1 : w.pendingDelete)) {
      audio::log::line("audiobook downloads: %s, deleted while it came in, goes now", w.pendingDelete);
      audio::deleteBook(w.pendingDelete);
      figuresChanged();
      w.pendingDelete[0] = '\0';
      g_version.fetch_add(1);
    }
  }
}

// Sleep, a restart or USB drive: what was coming in, queued or waiting is paused (7a-20: it waits for Download now).
void sleepingJob() {
  if (!g_queue) return;
  RenderLock lock;
  dlq::Queue& q = theQueue();
  if (!q.any(dlq::State::Running) && !q.any(dlq::State::Queued) && !q.any(dlq::State::Waiting)) return;
  q.interrupted();
  save();
  audio::log::line("audiobook downloads: sleep or restart: the queue is saved, paused until Download now");
}

const bool g_jobAdded = [] {
  radio::bg::Job job;
  job.name = "audiobooks";
  job.run = &runJob;
  job.tick = &tickJob;
  job.sleeping = &sleepingJob;
  job.busy = &jobBusy;
  return radio::bg::add(job);
}();

}  // namespace

void start() {
  if (!radio::card::available()) return;
  work().wanted.store(true);
  radio::bg::start();
}

bool running() { return jobBusy(); }

void stopRunning() { work().stopOne.store(true); }

void pauseAll() {
  dlq::Queue& q = theQueue();
  q.pauseAll();
  save();
  work().pause.store(true);
  audio::log::line("audiobook downloads: Pause downloads: %d books paused", q.count());
}

// The screen's input calls it with the render lock held already (as pauseAll()).
int startAll(const char* why) {
  const int queued = theQueue().startAll(jobBusy());
  save();
  audio::log::line("audiobook downloads: %s: %d books queued%s", why, queued,
                   jobBusy() ? " (the queue is on: it takes them in turn)" : "");
  if (queued > 0) start();
  return queued;
}

bool cardFigures(uint64_t& books, uint64_t& free, bool ask) {
  // Never while sound plays (a book or a song from the card would be starved while the card is held): asked again on a
  // later tick.
  if (ask && audio::Player::get().playing()) ask = false;
  Work& w = work();
  taskENTER_CRITICAL(&w.lock);
  const bool known = w.figuresKnown;
  const bool tried = w.figuresTried || !ask;
  if (ask) w.figuresTried = true;  // asked for once (counted again after a deletion only)
  books = w.booksBytes;
  free = w.freeBytes;
  taskEXIT_CRITICAL(&w.lock);
  if (!tried) {
    w.figuresWanted.store(true);
    radio::bg::start();  // counted on the download task
  }
  return known;
}

void figuresChanged() {
  Work& w = work();
  taskENTER_CRITICAL(&w.lock);
  w.figuresKnown = false;
  w.figuresTried = false;
  taskEXIT_CRITICAL(&w.lock);
}

void deleteWhenLetGo(const char* bookPath) {
  snprintf(work().pendingDelete, sizeof(work().pendingDelete), "%s", bookPath ? bookPath : "");
}

bool deleting(const char* bookPath) {
  return g_work && g_work->pendingDelete[0] && bookPath && strcmp(g_work->pendingDelete, bookPath) == 0;
}

uint32_t changeSeq() {
  Work& w = work();
  taskENTER_CRITICAL(&w.lock);
  const uint32_t s = w.seq;
  taskEXIT_CRITICAL(&w.lock);
  return s;
}

bool changeAt(const uint32_t seq, char* folder, const size_t cap) {
  Work& w = work();
  taskENTER_CRITICAL(&w.lock);
  const bool ok = seq < w.seq && w.seq - seq <= static_cast<uint32_t>(kChanges);
  if (ok) snprintf(folder, cap, "%s", w.changed[seq % kChanges]);
  taskEXIT_CRITICAL(&w.lock);
  return ok;
}

bool timeLeft(uint32_t& seconds) {
  seconds = g_work ? g_work->leftS.load() : radio::dl::kUnknown;
  return seconds != radio::dl::kUnknown;
}

}  // namespace apps::audiobooks::downloads

#endif  // CROSSFADE_AUDIO
