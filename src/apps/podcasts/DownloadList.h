#pragma once

// The Podcasts app's downloads (6i): the episodes in its Downloading group, each in one state, and what a tap, the
// Wi-Fi session, the player and leaving the app do to them. Pure: no Arduino, no card, no radio; host-tested
// (test/podcast_downloads). PodcastDownloads.h keeps the one list of the app, saves it in /podcasts/downloads.bin and
// hands its entries to the session's own queue (net::downloads()).
//
// The states, as the rows say them:
//   Queued   "Queued"                      downloads in its turn in the session that runs (or is starting)
//   Running  "Downloading · 40%"           coming in now
//   Waiting  "Waiting for audio to pause"  added while audio played, or stopped for audio: starts when it pauses
//   Paused   "Paused · 40%"                a session ended before it was done (the app was left, no network, a
//                                          failure that kept its part): goes on with the next session, which starts
//                                          when the user next opens Podcasts with nothing playing
//
// The group holds at most kMax entries (a session's record carries that many across a restart). A tap on a row that
// does not fit is refused (Tap::Full) and the row says so; nothing else changes.

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "network/NetPlan.h"

namespace apps::podcasts::dl {

enum class State : uint8_t { Queued = 1, Running = 2, Waiting = 3, Paused = 4 };

constexpr int kMax = net::kMaxDownloads;

struct Entry {
  net::DownloadRef ref;
  uint8_t state;
  uint8_t reserved[3];
};

// How one try in a session ended.
enum class Outcome : uint8_t {
  Done,         // the file is on the card
  Failed,       // the server or the network failed it
  Interrupted,  // the session stopped (the app was left, audio was asked for): sessionEnded() says what it becomes
};

class List {
 public:
  // A tap on a row's download control (the arrow, or the filled arrow of a row in the group).
  enum class Tap : uint8_t {
    Starts,   // added: downloads now (a session starts, or the running one takes it)
    Waits,    // added: waits for the audio to pause
    Removed,  // it was waiting, queued or paused: taken out of the group (a part on the card stays)
    Ignored,  // it is coming in now: the row's own control does not stop it (the X in On device does)
    Full,     // not added: the group is full
  };
  Tap tap(const char* folder, const uint32_t id, const bool audioPlaying) {
    const int at = find(folder, id);
    if (at >= 0) {
      if (entries_[at].state == static_cast<uint8_t>(State::Running)) return Tap::Ignored;
      removeAt(at);
      return Tap::Removed;
    }
    if (count_ >= kMax) return Tap::Full;
    Entry& e = entries_[count_++];
    e = Entry{};
    snprintf(e.ref.folder, sizeof(e.ref.folder), "%s", folder ? folder : "");
    e.ref.id = id;
    e.state = static_cast<uint8_t>(audioPlaying ? State::Waiting : State::Queued);
    return audioPlaying ? Tap::Waits : Tap::Starts;
  }

  // The X on a row of the Downloading group: it leaves the group and its part is deleted. StopRunning: it is the
  // one coming in; the caller stops the transfer and deletes the part once it has stopped.
  enum class Cancel : uint8_t { None, Removed, StopRunning };
  Cancel cancel(const char* folder, const uint32_t id) {
    const int at = find(folder, id);
    if (at < 0) return Cancel::None;
    const bool running = entries_[at].state == static_cast<uint8_t>(State::Running);
    removeAt(at);
    return running ? Cancel::StopRunning : Cancel::Removed;
  }

  // A session starts downloading (a tap with nothing playing, Download now, the audio paused, Podcasts opened): every
  // entry goes, oldest first.
  void startAll() {
    for (int i = 0; i < count_; i++) entries_[i].state = static_cast<uint8_t>(State::Queued);
  }

  // The session begins this one. False: it is not in the group (cancelled meanwhile): the session skips it.
  bool began(const char* folder, const uint32_t id) {
    const int at = find(folder, id);
    if (at < 0) return false;
    for (int i = 0; i < count_; i++) {
      if (entries_[i].state == static_cast<uint8_t>(State::Running))
        entries_[i].state = static_cast<uint8_t>(State::Queued);
    }
    entries_[at].state = static_cast<uint8_t>(State::Running);
    return true;
  }

  // A try ended. partKept: a part of the file is on the card (a failure that kept it pauses; one that did not, a 4xx
  // that deleted it, leaves the group: the row offers the download again).
  void finished(const char* folder, const uint32_t id, const Outcome outcome, const bool partKept) {
    const int at = find(folder, id);
    if (at < 0) return;
    switch (outcome) {
      case Outcome::Done:
        removeAt(at);
        return;
      case Outcome::Failed:
        if (partKept) {
          entries_[at].state = static_cast<uint8_t>(State::Paused);
        } else {
          removeAt(at);
        }
        return;
      case Outcome::Interrupted:
        return;  // still Running: sessionEnded() decides
    }
  }

  // The session is over (or never got going). What was coming in or queued is paused; audioWon: the user asked for
  // audio during it (a play), and those wait for the audio to pause instead.
  void sessionEnded(const bool audioWon) {
    for (int i = 0; i < count_; i++) {
      const auto s = static_cast<State>(entries_[i].state);
      if (s == State::Running || s == State::Queued) {
        entries_[i].state = static_cast<uint8_t>(audioWon ? State::Waiting : State::Paused);
      }
    }
  }

  // The user opened Podcasts (not the return of a session's restart). True: start a session now (nothing plays and
  // the group is not empty; every entry is queued). Audio playing: queued ones wait for it, paused ones stay paused.
  bool opened(const bool audioPlaying) {
    if (count_ == 0) return false;
    if (audioPlaying) {
      for (int i = 0; i < count_; i++) {
        if (entries_[i].state == static_cast<uint8_t>(State::Queued) ||
            entries_[i].state == static_cast<uint8_t>(State::Running)) {
          entries_[i].state = static_cast<uint8_t>(State::Waiting);
        }
      }
      return false;
    }
    startAll();
    return true;
  }

  // The audio was playing and has paused or stopped (seen as that change, never as a state: a play that is still
  // connecting the earbuds is not "paused"). True: start a session now (something was waiting for it).
  bool audioPaused() {
    if (!any(State::Waiting)) return false;
    startAll();
    return true;
  }

  // Read back at start-up: no session can be running then, so whatever one was doing is paused.
  void afterStartUp() {
    for (int i = 0; i < count_; i++) {
      const auto s = static_cast<State>(entries_[i].state);
      if (s == State::Running || s == State::Queued) entries_[i].state = static_cast<uint8_t>(State::Paused);
    }
  }

  // An entry whose episode is gone from the card's index, or already downloaded: dropped.
  void drop(const char* folder, const uint32_t id) {
    const int at = find(folder, id);
    if (at >= 0) removeAt(at);
  }

  int count() const { return count_; }
  bool empty() const { return count_ == 0; }
  const Entry& at(const int i) const { return entries_[i]; }
  State stateAt(const int i) const { return static_cast<State>(entries_[i].state); }
  int find(const char* folder, const uint32_t id) const {
    for (int i = 0; i < count_; i++) {
      if (net::sameDownload(entries_[i].ref, folder, id)) return i;
    }
    return -1;
  }
  bool contains(const char* folder, const uint32_t id) const { return find(folder, id) >= 0; }
  // The state of an episode in the group; false: not in it.
  bool stateOf(const char* folder, const uint32_t id, State& out) const {
    const int at = find(folder, id);
    if (at < 0) return false;
    out = static_cast<State>(entries_[at].state);
    return true;
  }
  bool any(const State s) const {
    for (int i = 0; i < count_; i++) {
      if (entries_[i].state == static_cast<uint8_t>(s)) return true;
    }
    return false;
  }
  void clear() { count_ = 0; }

  // --- On the card ------------------------------------------------------------------------------------------------
  static constexpr uint32_t kMagic = 0x314C4450u;  // "PDL1"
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

  // FNV-1a over everything before the sum (the layout has no padding).
  static uint32_t checksum(const Saved& s) {
    uint32_t h = 2166136261u;
    const auto* p = reinterpret_cast<const uint8_t*>(&s);
    for (size_t i = 0; i < offsetof(Saved, sum); i++) {
      h ^= p[i];
      h *= 16777619u;
    }
    return h;
  }

  // False (and an empty list) for anything that is not a list this build wrote whole.
  bool restore(const Saved& in) {
    count_ = 0;
    if (in.magic != kMagic || in.version != kVersion || in.count > kMax || in.sum != checksum(in)) return false;
    for (int i = 0; i < in.count; i++) {
      const Entry& e = in.entries[i];
      if (e.state < static_cast<uint8_t>(State::Queued) || e.state > static_cast<uint8_t>(State::Paused)) return fail();
      if (memchr(e.ref.folder, '\0', sizeof(e.ref.folder)) == nullptr || e.ref.folder[0] == '\0') return fail();
      if (find(e.ref.folder, e.ref.id) >= 0) continue;  // never twice
      entries_[count_++] = e;
    }
    return true;
  }

 private:
  bool fail() {
    count_ = 0;
    return false;
  }
  void removeAt(const int at) {
    for (int i = at; i + 1 < count_; i++) entries_[i] = entries_[i + 1];
    count_--;
  }

  Entry entries_[kMax] = {};
  int count_ = 0;
};

static_assert(sizeof(Entry) == sizeof(net::DownloadRef) + 4, "Entry has padding");

}  // namespace apps::podcasts::dl
