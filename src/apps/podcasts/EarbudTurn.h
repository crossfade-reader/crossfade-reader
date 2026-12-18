#pragma once

#include <cstdint>

// rc3, the owner's design (take turns, never Wi-Fi beside a search): a tap on Update in Podcasts gives the earbud
// search that is on kSearchMs. An earbud found by then (connecting, securing, configuring or connected): nothing
// changes, the update waits for it as before (radio/DownloadRules.h EarbudsGate). None: the search is stopped once
// (leaudio::off(), the call "Download faster" makes) and the update runs alone at full speed; the search comes back
// with the quiet restart after the update (network/NetSession.cpp restartTick(): the player screen opens again). An
// earbud already here at the tap: no timer. No search on yet (Update tapped in the 1.5 s before the player screen's
// connect begins): armed for kArmMs; a search that begins inside it gets its kSearchMs from then; none: no timer. Only Podcasts' own Update tap starts it:
// not Audiobooks or Music, not jobs that start by themselves. Pure: host-tested in test/podcast_downloads.
namespace apps::podcasts::turn {

// The earbud link as the timer reads it (main task).
struct Link {
  bool claimed = false;  // leaudio::radioClaimed(): the link holds or wants the radio (starting, searching, connected)
  bool budHere = false;  // an earbud found: connecting, securing, configuring, connected, starting or streaming
};

enum class Act : uint8_t {
  None,          // no timer
  Armed,         // tapped before a search began: waiting kArmMs for one
  Started,       // the search began while armed: its kSearchMs count from now
  ArmEnded,      // armed, and no search began (or an earbud was here): no timer
  Waits,         // the search has its seconds still
  StopSearch,    // kSearchMs and no earbud: leaudio::off() now (once)
  EarbudComing,  // an earbud was found: the update waits for it (nothing to do)
  SearchEnded,   // the search ended by itself first (nothing to do)
};

class EarbudTurn {
 public:
  static constexpr uint32_t kSearchMs = 5000;
  // connectOnOpen begins 1.5 s after the player screen opens (leaudio open_connect_pure.h kStartDelayMs), the radio's
  // claim a moment later.
  static constexpr uint32_t kArmMs = 3000;

  enum class Tap : uint8_t { NoTimer, Started, Armed };
  // The Update tap: a search on starts the timer; none yet arms it; an earbud here: nothing.
  Tap tapped(const uint32_t nowMs, const Link& l) {
    running_ = l.claimed && !l.budHere;
    armed_ = !l.claimed && !l.budHere;
    t0_ = nowMs;
    return running_ ? Tap::Started : armed_ ? Tap::Armed : Tap::NoTimer;
  }
  // Main task, every pass while active(). Waits and Armed go on; Started begins the search's count; the rest end it.
  Act tick(const uint32_t nowMs, const Link& l) {
    if (armed_) {
      if (l.budHere || nowMs - t0_ >= kArmMs) {
        armed_ = false;
        return Act::ArmEnded;
      }
      if (!l.claimed) return Act::Armed;
      armed_ = false;
      running_ = true;
      t0_ = nowMs;  // the search began: its kSearchMs from here
      return Act::Started;
    }
    if (!running_) return Act::None;
    if (l.budHere) {
      running_ = false;
      return Act::EarbudComing;
    }
    if (!l.claimed) {
      running_ = false;
      return Act::SearchEnded;
    }
    if (nowMs - t0_ >= kSearchMs) {
      running_ = false;
      return Act::StopSearch;
    }
    return Act::Waits;
  }
  bool running() const { return running_; }
  bool active() const { return running_ || armed_; }
  uint32_t since() const { return t0_; }

 private:
  bool running_ = false;
  bool armed_ = false;
  uint32_t t0_ = 0;
};

// rc3b (crossfade-rc3.log 112.3-113.9 s: the search stopped for the update began again 1.5 s later, the Podcasts
// screen's own connect request having waited in the link's queue): while an Update that stopped the search runs, the
// link is told no player screen is open (leaudio::playerScreen(false): its connect on open is not armed, open_connect_pure.h
// startDue()), and told again once the update's jobs end. When the quiet restart after them is coming it opens the
// screen again itself; if it has not come within kRestartWaitMs (the reader is being used, or a restart was made
// too lately), the hold ends then.
class SearchHold {
 public:
  static constexpr uint32_t kRestartWaitMs = 5000;
  void stopped() {
    held_ = true;
    pending_ = false;
  }
  // The update's jobs ended (done, cancelled, failed, a play, sleep). True: give the screen back now.
  bool jobsEnded(const uint32_t nowMs, const bool restartComing) {
    if (!held_) return false;
    if (restartComing) {
      pending_ = true;
      atMs_ = nowMs;
      return false;
    }
    held_ = pending_ = false;
    return true;
  }
  // Every pass: true once, when the restart that was coming has not come in kRestartWaitMs.
  bool tick(const uint32_t nowMs) {
    if (!held_ || !pending_ || nowMs - atMs_ < kRestartWaitMs) return false;
    held_ = pending_ = false;
    return true;
  }
  bool held() const { return held_; }

 private:
  bool held_ = false;
  bool pending_ = false;
  uint32_t atMs_ = 0;
};

}  // namespace apps::podcasts::turn
