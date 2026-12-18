#pragma once

// CrossFade 4c: when to look for earbuds that dropped off on their own, and when to stop. Pure (no clock, no radio):
// manager.cpp tells it what happened and asks what to do; test/leaudio_radio/reconnect_test.cpp runs it on a made-up
// clock.
//
// Two situations:
//   All   - nothing streams (both buds gone; until 4d also the one whose CIS carried the group). Each try is a search of up to 20 s
//           and a full connection; the tries come 2, 5, 10, 20, 30, 30 ... seconds apart. It ends after `allLimitMs`
//           (LEA AUTO, 120 s unless set otherwise) or kMaxTries tries, whichever comes first.
//   Other - one bud plays and the other is missing (since 4d either one). The playing bud is not disturbed more than it has to be: the
//           manager listens for the missing bud in the background where it can, and otherwise tries 5, 10, 20, 30,
//           30 ... seconds apart. It ends after kOtherLimitMs or kMaxTries tries.
// A drop the user asked for never starts it (manager.cpp calls cancel()). A loss while it is already looking for the
// same thing changes nothing; a loss after it has stopped, or after the earbuds were back, starts it afresh.
//
// Times are milliseconds on a 32-bit clock that may wrap (millis()).

#include <cstdint>

namespace leaudio {

class Reconnect {
 public:
  enum class Do : uint8_t {
    Nothing,
    TryAll,    // search for the earbuds and set the stream up again
    TryOther,  // ask the missing bud back next to the playing one
    GiveUp,    // the limit is reached: say so (returned once)
  };
  enum class Kind : uint8_t { All, Other };

  static constexpr uint8_t kMaxTries = 8;
  static constexpr uint32_t kOtherLimitMs = 10u * 60u * 1000u;
  static constexpr uint32_t kGapsAllMs[5] = {2000, 5000, 10000, 20000, 30000};
  static constexpr uint32_t kGapsOtherMs[4] = {5000, 10000, 20000, 30000};

  // 4d.1: for this long after a loss, "everything plays" is not believed: the stream's own state may not have caught up
  // with the loss yet (4d hardware run 2: the poll in the same pass as the loss still saw both buds and ended the
  // search it had just started; nothing was ever looked for).
  static constexpr uint32_t kSettleMs = 1500;

  // A bud's link dropped although nobody asked for it. otherPlays: the other bud still streams.
  void lost(const uint32_t now, const bool otherPlays, const uint32_t allLimitMs) {
    allLimitMs_ = allLimitMs;
    lostAt_ = now;
    const Kind kind = otherPlays ? Kind::Other : Kind::All;
    if (active_ && kind == kind_) return;  // already looking: a bud that drops again mid-try does not reset the count
    begin(now, kind);
  }

  // The earbuds were let go on purpose (Disconnect, the wired output, sleep, Wi-Fi, Forget), or asked for afresh.
  void cancel() {
    active_ = false;
    gaveUp_ = false;
  }

  // Every pass of the manager. somePlays: a stream runs; allPlay: nothing is missing any more.
  Do poll(const uint32_t now, const bool somePlays, const bool allPlay) {
    if (!active_) return Do::Nothing;
    if (allPlay) {
      if (since(now, lostAt_) < static_cast<int32_t>(kSettleMs)) return Do::Nothing;  // not caught up with the loss yet
      active_ = false;
      return Do::Nothing;
    }
    const Kind kind = somePlays ? Kind::Other : Kind::All;
    if (kind != kind_) begin(now, kind);  // the first bud is back (or went too): the other one's own count
    if (tries_ >= kMaxTries || since(now, startedAt_) >= static_cast<int32_t>(limitMs())) {
      active_ = false;
      gaveUp_ = true;
      return Do::GiveUp;
    }
    if (since(now, nextAt_) < 0) return Do::Nothing;
    return kind_ == Kind::All ? Do::TryAll : Do::TryOther;
  }

  // A try has ended without everything being back (poll() says so otherwise).
  void tried(const uint32_t now) {
    if (!active_) return;
    if (tries_ < 255) tries_++;
    nextAt_ = now + gap(kind_, tries_);
  }

  bool active() const { return active_; }  // looking, or waiting for the next try
  bool gaveUp() const { return gaveUp_; }  // stopped at the limit; stays until cancel() or the next loss
  Kind kind() const { return kind_; }
  uint8_t tries() const { return tries_; }
  // Seconds left before it stops (0 when not active).
  uint32_t secondsLeft(const uint32_t now) const {
    if (!active_) return 0;
    const int32_t left = static_cast<int32_t>(limitMs()) - since(now, startedAt_);
    return left > 0 ? static_cast<uint32_t>(left) / 1000u : 0;
  }

  // The wait before try number `tries` (0: the first one after the loss).
  static uint32_t gap(const Kind kind, const uint8_t tries) {
    if (kind == Kind::All) return kGapsAllMs[tries < 5 ? tries : 4];
    return kGapsOtherMs[tries < 4 ? tries : 3];
  }

 private:
  static int32_t since(const uint32_t now, const uint32_t then) { return static_cast<int32_t>(now - then); }
  uint32_t limitMs() const { return kind_ == Kind::All ? allLimitMs_ : kOtherLimitMs; }
  void begin(const uint32_t now, const Kind kind) {
    active_ = true;
    gaveUp_ = false;
    kind_ = kind;
    tries_ = 0;
    startedAt_ = now;
    nextAt_ = now + gap(kind, 0);
  }

  bool active_ = false;
  bool gaveUp_ = false;
  Kind kind_ = Kind::All;
  uint8_t tries_ = 0;
  uint32_t startedAt_ = 0;
  uint32_t nextAt_ = 0;
  uint32_t lostAt_ = 0;
  uint32_t allLimitMs_ = 120000;
};

// CrossFade 4d.1: why nothing is looking for the missing bud while the other one plays; nullptr when something is (the
// background scan, or tries on the Other schedule). manager.cpp logs the reason, so a run can no longer be silent about
// a missing bud that is not looked for (4d run 2 was, for 45 and 54 s).
struct LookState {
  bool expectTwo;     // a pair (or a coordinated set): there is a second bud to miss
  bool userLetGo;     // the earbuds were let go on purpose (Disconnect, wired output, sleep, Wi-Fi, Forget)
  bool wifi;          // Wi-Fi is on
  bool stopAsked;     // a stop or shutdown is pending
  bool searchActive;  // Reconnect::active()
  bool gaveUp;        // Reconnect::gaveUp()
  bool missingBusy;   // the missing slot's CIS is not idle (still stopping, or stuck)
};
inline const char* whyNotLooking(const LookState& s) {
  if (!s.expectTwo) return nullptr;  // a single device: nothing is missing
  if (s.userLetGo) return "the earbuds were let go on purpose (no reconnecting after Disconnect, sleep, Wi-Fi, Forget)";
  if (s.wifi) return "Wi-Fi is on";
  if (s.stopAsked) return "a stop or shutdown is pending";
  if (!s.searchActive)
    return s.gaveUp ? "the search ended at its limit (a play or Connect starts it again)"
                    : "no search is running (none was started, or it was ended)";
  if (s.missingBusy) return "its CIS is not idle yet (still stopping, or stuck)";
  return nullptr;
}

// CrossFade 4d: either slot's bud may be the one that drops and comes back next to the other. Slot 0 is the left slot
// (its CIS created the group), slot 1 the right; a slot normally holds the bud of its side (CSIS Set Member Rank 1 left,
// 2 right), but the right bud takes the left slot when it came alone. The rank a slot asks for when its bud rejoins
// next to the other slot's bud (otherRank 0: not read): the other side's if the other slot holds this slot's side.
inline int joinWantRank(const int slot, const uint8_t otherRank) {
  const int mine = slot == 0 ? 1 : 2;
  const int theirs = slot == 0 ? 2 : 1;
  return otherRank == mine ? theirs : mine;
}
// Which stored address (manager.cpp keeps them by rank: 0 left, 1 right) the missing bud of `slot` has.
inline int joinAddrIndex(const int slot, const uint8_t otherRank) { return joinWantRank(slot, otherRank) - 1; }

// CrossFade 4d fallback: a bud that is back but finds no room next to the playing one (its new link landed where its
// CIS cannot go) gets the group started again as before 4d: both stop, the right slot's bud is let go and joins again.
// That costs a few seconds of silence, so it is done at most once per kGapMs; a later try within that time leaves the
// one bud playing.
class Regroup {
 public:
  static constexpr uint32_t kGapMs = 120000;
  bool allowed(const uint32_t now) const { return !done_ || static_cast<int32_t>(now - at_) >= static_cast<int32_t>(kGapMs); }
  void taken(const uint32_t now) {
    done_ = true;
    at_ = now;
  }
  uint32_t secondsSince(const uint32_t now) const { return done_ ? (now - at_) / 1000u : 0; }
  void reset() { done_ = false; }

 private:
  bool done_ = false;
  uint32_t at_ = 0;
};

// 5i: the earbud radio's idle switch-off (manager.cpp, 4c.1). `lastSound` is stored by the audio task on every frame,
// so it may be a few ms newer than a `now` the manager sampled just before: that is no time gone, not 49 days.
inline uint32_t elapsedMs(const uint32_t now, const uint32_t last) {
  const int32_t d = static_cast<int32_t>(now - last);
  return d < 0 ? 0u : static_cast<uint32_t>(d);
}
// True when the radio should switch itself off: `limitMs` (below 2^31) without sound, and no stream that still has
// frames waiting to go out.
inline bool idleOffDue(const uint32_t now, const uint32_t lastSound, const uint32_t limitMs, const bool streamHasFrames) {
  return !streamHasFrames && elapsedMs(now, lastSound) > limitMs;
}

// 6c: what is asked of the earbud link, for linkAskStands().
enum class LinkAsk : uint8_t {
  Connect,  // Connect in Settings > Audio (also its pair-only form, and the one after the restart for the earbuds)
  Choose,   // a device chosen from the list: remembered, paired if new, connected
  Search,   // the device list's search
  Play,     // a play on the earbuds
  Console,  // a console command that starts the radio (LEA GO, PAIR, DEVICES, CHOOSE, SCAN ALL, ...)
  Forget,   // the chosen device forgotten
  LetGo,    // Disconnect, Cancel, the link switched off
};
inline const char* linkAskName(const LinkAsk ask) {
  switch (ask) {
    case LinkAsk::Connect:
      return "Connect";
    case LinkAsk::Choose:
      return "a device chosen from the list";
    case LinkAsk::Search:
      return "the device search";
    case LinkAsk::Play:
      return "a play on the earbuds";
    case LinkAsk::Console:
      return "the console command";
    case LinkAsk::Forget:
      return "Forget";
    case LinkAsk::LetGo:
      return "letting the earbuds go";
  }
  return "?";
}
// Whether it is acted on. While the wired USB-C output is the chosen one nothing connects the earbuds or searches for
// them (6c: on hardware a Connect then gave no sound, and the wired USB host had the port); forgetting the chosen
// device and letting the link go still work.
inline bool linkAskStands(const LinkAsk ask, const bool wiredChosen) {
  return !wiredChosen || ask == LinkAsk::Forget || ask == LinkAsk::LetGo;
}

// Whether a play asked of the earbud link is acted on. Not while the wired USB-C output is the chosen one, and not
// in the pass that shut the link down: the stream that the shutdown stops makes the player ask for the earbuds once
// more, and acting on it brought them straight back (5o, 2026-12-04).
inline bool playAskStands(const bool asked, const bool wiredChosen, const bool linkOffThisPass) {
  return asked && linkAskStands(LinkAsk::Play, wiredChosen) && !linkOffThisPass;
}

// What a stream start needs of internal RAM (bytes free, and the largest free block). The first stream of a play
// pays for the LC3 encoder states and what the controller sets up for the CIG: 21 KB went between "Stream start"
// and the first earbud streaming in the 6b hardware run (41,688 -> 20,700). The second earbud joins what is already
// there: its start took the lowest free value down by 244 bytes in the same run (20,520 -> 20,276). Asking it for
// the first one's 20 KB refused the right earbud for 832 bytes in 6a and passed by 220 in 6b.
struct StreamNeed {
  uint32_t free;
  uint32_t largest;
};
inline StreamNeed streamNeed(const bool otherLaneStreams) {
  // 7a-22: the first earbud's block is 4 KB too (it was 8 KB, 4b's figure for the encoder task's 8 KB stack and the
  // LC3 states; both are in PSRAM since 6f and 6t-2). After Wi-Fi's first use the heap had 34 KB free in pieces of
  // 7.2-7.7 KB and every play was refused (7a-20 and 7a-21 hardware runs). The 20 KB free stays.
  return otherLaneStreams ? StreamNeed{12u * 1024u, 4u * 1024u} : StreamNeed{20u * 1024u, 4u * 1024u};
}
inline bool streamRamEnough(const uint32_t free, const uint32_t largest, const bool otherLaneStreams) {
  const StreamNeed n = streamNeed(otherLaneStreams);
  return free >= n.free && largest >= n.largest;
}

// 7a-11: a stream start short of memory asks for some back (the radio's idle Wi-Fi, LeAudioRadio.h memoryHeld()) only
// for the first earbud - nothing streams yet, so nothing would play - and only when something says it can give some
// back at once. A second earbud joining needs far less and the first one plays meanwhile: it is refused as before.
inline bool memoryWorthAsking(const bool otherLaneStreams, const bool heldElsewhere) {
  return !otherLaneStreams && heldElsewhere;
}

// 7a-15: the same for the Bluetooth radio's start (manager.cpp ensureRadio()): it needs `need` bytes of internal RAM
// free and a block of `largestNeed`; checkOn false is the console's "no check" (LEA RAMMIN 0). Short, with memory held
// that can be given back at once (the radio's idle Wi-Fi), it asks for that first and looks again (Ask); short with
// none held, it is refused at once (Refuse), as before.
enum class RadioStart : uint8_t { Go, Ask, Refuse };
inline RadioStart radioStartPlan(const uint32_t free, const uint32_t largest, const uint32_t need,
                                 const uint32_t largestNeed, const bool checkOn, const bool heldElsewhere) {
  if (!checkOn || (free >= need && largest >= largestNeed)) return RadioStart::Go;
  return heldElsewhere ? RadioStart::Ask : RadioStart::Refuse;
}

}  // namespace leaudio
