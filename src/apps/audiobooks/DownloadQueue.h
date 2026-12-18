#pragma once

// 7a-17: Audiobooks' downloads (mock-up "Audiobooks & Find" frames 5b-5f, 6a-6d): the books coming in from LibriVox,
// each in one state, and what a tap, a session, the player and leaving the app do to them. The Podcasts queue's rules
// (apps/podcasts/DownloadList.h), for whole books: a book comes in chapter by chapter, in order, one book at a time.
// Pure: no Arduino, no card, no radio; host-tested (test/audiobooks_find). BookDownloads.h keeps the app's one queue,
// saves it on the card and runs the sessions.
//
// The states, as the rows say them:
//   Queued   "Queued · 0 of 12"            comes in its turn in the run that goes on (or is starting)
//   Running  "Downloading · 4 of 22"       coming in now
//   Waiting  "Waiting for audio to pause"  added while audio played, or stopped by a play: starts by itself when the
//                                          audio pauses, in the same start-up of the reader only
//   Paused   "Paused · 4 of 22"            stopped for anything else (Pause downloads, no network, a chapter that
//                                          failed, no room on the card, a restart, a crash, sleep, USB drive): stays
//                                          paused until the user starts it (Download now, or its page's button)
// Nothing downloads while audio plays (as Podcasts: a station would lose the network for as long as a chapter takes,
// a book or song from the card would have its reading held up by the writes).
// 7a-18: the queue's work runs on the download task (BookDownloads.h), in the background: leaving the app does not
// pause it. 7a-20 (the owner's decision): nothing starts by itself at start-up, at a wake or when the app is opened;
// the one exception is a book a play stopped, which goes on when the audio pauses (Waiting). Step B's "slept" and step
// C's "held" marks are gone: a paused book is simply Paused. A book leaves the queue only when it is on the card,
// cancelled (its X) or deleted.

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace apps::audiobooks::dlq {

enum class State : uint8_t { Queued = 1, Running = 2, Waiting = 3, Paused = 4 };
// Why a paused book stopped, for its row: nothing to say, a chapter that failed, not enough room on the card. (3 was
// 7a-18's "slept": read back as None.)
enum class Why : uint8_t { None = 0, Failed = 1, NoRoom = 2 };
constexpr uint8_t kOldWhySlept = 3;

constexpr int kMax = 8;
constexpr size_t kFolderBytes = 104;  // the book's folder under /audiobooks (librivox::kFolderBytes and its "(n)")
constexpr size_t kTitleBytes = 96;

struct Entry {
  uint32_t id;     // LibriVox's number for the book
  uint16_t done;   // chapters on the card
  uint16_t total;  // chapters in the book
  uint8_t state;   // State
  uint8_t why;     // Why
  uint8_t reserved0;  // 7a-19's "held" mark (7a-20: every paused book waits for the user): ignored, written 0
  uint8_t reserved;
  char folder[kFolderBytes];
  char title[kTitleBytes];
};
static_assert(sizeof(Entry) == 4 + 2 + 2 + 4 + kFolderBytes + kTitleBytes, "Entry has padding");

// How a book's turn in a run ended. 7a-20: the run says why it stopped there and then (until 7a-19 the book stayed
// Running and the run's end looked at the audio again: a play that failed at once left it Running with no run, and
// Download now passed it over).
enum class Outcome : uint8_t {
  Done,      // every chapter is on the card: it leaves the queue
  Failed,    // a chapter failed (network, server, card): paused
  NoRoom,    // not enough room on the card for the rest of it: paused
  ForAudio,  // a play stopped it: it waits for the audio to pause
  Stopped,   // Pause downloads, no network, sleep, a restart, USB drive: paused
};

class Queue {
 public:
  // Download on a book's page.
  enum class Add : uint8_t {
    Starts,   // added: downloads now (a session starts, or the running one takes it in its turn)
    Waits,    // added: waits for the audio to pause
    Already,  // in the queue already: nothing changes
    Full,     // not added: the queue is full
  };
  Add add(const uint32_t id, const char* folder, const char* title, const int done, const int total,
          const bool audioPlaying) {
    if (find(id) >= 0) return Add::Already;
    if (count_ >= kMax) return Add::Full;
    Entry& e = entries_[count_++];
    memset(&e, 0, sizeof(e));
    e.id = id;
    e.done = static_cast<uint16_t>(done < 0 ? 0 : done);
    e.total = static_cast<uint16_t>(total < 0 ? 0 : total);
    e.state = static_cast<uint8_t>(audioPlaying ? State::Waiting : State::Queued);
    snprintf(e.folder, sizeof(e.folder), "%s", folder ? folder : "");
    snprintf(e.title, sizeof(e.title), "%s", title ? title : "");
    return audioPlaying ? Add::Waits : Add::Starts;
  }

  // The X on a row of Downloads, or the book deleted: it leaves the queue. StopRunning: it is the one coming in; the
  // caller stops the transfer (its part goes; the chapters on the card stay with the book).
  enum class Cancel : uint8_t { None, Removed, StopRunning };
  Cancel cancel(const uint32_t id) { return removeAt(find(id)); }
  Cancel cancelFolder(const char* folder) { return removeAt(findFolder(folder)); }

  // Download now (or a paused book's page): every book goes, oldest first. runOn: the download task is on the queue
  // (the book coming in stays Running); off, a book marked Running is queued too, so it is never passed over.
  // Returns how many books are queued now.
  int startAll(const bool runOn) {
    int queued = 0;
    for (int i = 0; i < count_; i++) {
      if (runOn && entries_[i].state == static_cast<uint8_t>(State::Running)) continue;
      set(i, State::Queued);
      queued++;
    }
    return queued;
  }
  // Pause downloads: every book stops where it is, and stays so until the user starts it again.
  void pauseAll() {
    for (int i = 0; i < count_; i++) set(i, State::Paused);
  }

  // The book the session takes next: the first queued one, -1 none.
  int next() const {
    for (int i = 0; i < count_; i++) {
      if (entries_[i].state == static_cast<uint8_t>(State::Queued)) return i;
    }
    return -1;
  }
  // The session begins this one. False: it is not in the queue (cancelled meanwhile).
  bool began(const uint32_t id) {
    const int at = find(id);
    if (at < 0) return false;
    for (int i = 0; i < count_; i++) {
      if (entries_[i].state == static_cast<uint8_t>(State::Running))
        entries_[i].state = static_cast<uint8_t>(State::Queued);
    }
    set(at, State::Running);
    return true;
  }
  // A chapter came: `done` of the book's chapters are on the card.
  void chapterDone(const uint32_t id, const int done) {
    const int at = find(id);
    if (at >= 0 && done >= 0) entries_[at].done = static_cast<uint16_t>(done);
  }
  void finished(const uint32_t id, const Outcome outcome) {
    const int at = find(id);
    if (at < 0) return;
    switch (outcome) {
      case Outcome::Done:
        removeAt(at);
        return;
      case Outcome::Failed:
        set(at, State::Paused, Why::Failed);
        return;
      case Outcome::NoRoom:
        set(at, State::Paused, Why::NoRoom);
        return;
      case Outcome::ForAudio:
        set(at, State::Waiting);
        return;
      case Outcome::Stopped:
        set(at, State::Paused);
        return;
    }
  }

  // The run stopped before the queue was done: the books still queued wait for the audio (audioWon: a play stopped
  // it) or are paused. A run that ran out of books calls nothing (one queued just now goes in the next run).
  void sessionEnded(const bool audioWon) {
    for (int i = 0; i < count_; i++) {
      const auto s = static_cast<State>(entries_[i].state);
      if (s == State::Running || s == State::Queued) set(i, audioWon ? State::Waiting : State::Paused);
    }
  }
  // The audio that a play started has paused or stopped (nothing has played for a moment). True: start a run now.
  bool audioPaused() {
    bool any = false;
    for (int i = 0; i < count_; i++) {
      if (entries_[i].state != static_cast<uint8_t>(State::Waiting)) continue;
      set(i, State::Queued);
      any = true;
    }
    return any;
  }
  // A restart, a crash, sleep or USB drive interrupted the queue (read back at start-up, or as sleep begins): whatever
  // was coming in, queued or waiting is paused, its why kept. Nothing goes on by itself.
  void interrupted() {
    for (int i = 0; i < count_; i++) {
      const auto s = static_cast<State>(entries_[i].state);
      if (s != State::Paused) set(i, State::Paused, static_cast<Why>(entries_[i].why));
    }
  }

  int count() const { return count_; }
  bool empty() const { return count_ == 0; }
  const Entry& at(const int i) const { return entries_[i]; }
  State stateAt(const int i) const { return static_cast<State>(entries_[i].state); }
  Why whyAt(const int i) const { return static_cast<Why>(entries_[i].why); }
  int find(const uint32_t id) const {
    for (int i = 0; i < count_; i++) {
      if (id && entries_[i].id == id) return i;
    }
    return -1;
  }
  int findFolder(const char* folder) const {
    for (int i = 0; folder && folder[0] && i < count_; i++) {
      if (strcmp(entries_[i].folder, folder) == 0) return i;
    }
    return -1;
  }
  bool any(const State s) const {
    for (int i = 0; i < count_; i++) {
      if (entries_[i].state == static_cast<uint8_t>(s)) return true;
    }
    return false;
  }
  // The share of the book on the card, chapters counted (0..1000), for its bar; `part` is how far the chapter coming
  // in is (0..1000).
  static int permille(const Entry& e, const int part) {
    if (e.total == 0) return 0;
    const int p = part < 0 ? 0 : part > 1000 ? 1000 : part;
    const long v = (static_cast<long>(e.done) * 1000 + p) / e.total;
    return static_cast<int>(v > 1000 ? 1000 : v);
  }
  void clear() { count_ = 0; }

  // --- On the card ------------------------------------------------------------------------------------------------
  static constexpr uint32_t kMagic = 0x31514241u;  // "ABQ1"
  static constexpr uint16_t kVersion = 1;
  struct Saved {
    uint32_t magic;
    uint16_t version;
    uint8_t count;
    uint8_t reserved;
    Entry entries[kMax];
    uint32_t sum;
  };

  void save(Saved& out) const {
    memset(&out, 0, sizeof(out));
    out.magic = kMagic;
    out.version = kVersion;
    out.count = static_cast<uint8_t>(count_);
    for (int i = 0; i < count_; i++) out.entries[i] = entries_[i];
    out.sum = checksum(out);
  }
  static uint32_t checksum(const Saved& s) {
    uint32_t h = 2166136261u;
    const auto* p = reinterpret_cast<const uint8_t*>(&s);
    for (size_t i = 0; i < offsetof(Saved, sum); i++) {
      h ^= p[i];
      h *= 16777619u;
    }
    return h;
  }
  // False (and an empty queue) for anything that is not a queue this build wrote whole.
  bool restore(const Saved& in) {
    count_ = 0;
    if (in.magic != kMagic || in.version != kVersion || in.count > kMax || in.sum != checksum(in)) return false;
    for (int i = 0; i < in.count; i++) {
      const Entry& e = in.entries[i];
      if (e.state < static_cast<uint8_t>(State::Queued) || e.state > static_cast<uint8_t>(State::Paused) ||
          e.why > kOldWhySlept || e.id == 0) {
        return fail();
      }
      if (!memchr(e.folder, '\0', sizeof(e.folder)) || !e.folder[0] || !memchr(e.title, '\0', sizeof(e.title))) {
        return fail();
      }
      // A folder is a plain name under /audiobooks: never a path out of it.
      if (strchr(e.folder, '/') || strcmp(e.folder, ".") == 0 || strcmp(e.folder, "..") == 0) return fail();
      if (find(e.id) >= 0) continue;  // never twice
      entries_[count_] = e;
      if (e.why == kOldWhySlept) entries_[count_].why = static_cast<uint8_t>(Why::None);
      entries_[count_].reserved0 = 0;
      entries_[count_].reserved = 0;
      count_++;
    }
    return true;
  }

 private:
  bool fail() {
    count_ = 0;
    return false;
  }
  void set(const int i, const State s, const Why why = Why::None) {
    entries_[i].state = static_cast<uint8_t>(s);
    entries_[i].why = static_cast<uint8_t>(why);
  }
  Cancel removeAt(const int at) {
    if (at < 0) return Cancel::None;
    const bool running = entries_[at].state == static_cast<uint8_t>(State::Running);
    for (int i = at; i + 1 < count_; i++) entries_[i] = entries_[i + 1];
    count_--;
    return running ? Cancel::StopRunning : Cancel::Removed;
  }

  Entry entries_[kMax] = {};
  int count_ = 0;
};

}  // namespace apps::audiobooks::dlq
