#pragma once

#include <cstdint>

#include "RadioService.h"

// What the main task and the radio's reader task (RadioDevice.cpp) share, and the rules for changing it. The main
// task posts starts and stops, joins Wi-Fi and drives the player; the reader opens and reads the station. The caller
// holds the lock (a spinlock, held for a few field copies, never across a network call). Host tests:
// test/radio_handoff.
namespace radio::handoff {

// Off: nothing to read. Join: the main task joins Wi-Fi while the reader waits. Logo, Open, Stream, Wait: the reader's
// (Logo: the station's logo looked for on the card; 7a-11: one that is not there is fetched while the sound plays).
enum class Stage : uint8_t { Off, Join, Logo, Open, Stream, Wait };
// What the main task asks of the reader. One at a time: a newer one replaces one not taken yet.
enum class Cmd : uint8_t { None, Start, Stop };

struct State {
  Cmd cmd = Cmd::None;
  uint32_t gen = 0;          // bumps with every command: the reader's work for an earlier one changes nothing more
  uint32_t cmdAtMs = 0;      // when the command was posted
  Stage stage = Stage::Off;  // set with each command, then moved on by the task whose turn it is
  Phase phase = Phase::Idle;
  bool failed = false;       // given up on (takeFailed())
  bool changed = false;      // the song or the logo changed (takeChanged())
  bool logoDue = false;      // the logo is on the card: its picture is made on the main task
  bool logoFetched = false;  // ... and it was fetched just now
  bool dropped = false;      // Wi-Fi dropped under the reader: the main task turns it off on its turn
  bool leaseWanted = false;  // the main task waits to use the network itself
  bool leaseGiven = false;   // the reader has closed its connections and waits for the lease to end

  // --- The main task ---
  void start(const uint32_t nowMs) {
    post(Cmd::Start, nowMs);
    stage = Stage::Join;
    phase = Phase::Connecting;
    failed = false;
  }
  // False: nothing to stop (stopped, and not after a failure), or a stop is on its way already.
  bool stop(const uint32_t nowMs) {
    if (cmd == Cmd::Stop || (cmd == Cmd::None && stage == Stage::Off && phase != Phase::Failed)) return false;
    post(Cmd::Stop, nowMs);
    stage = Stage::Off;
    phase = Phase::Idle;
    return true;
  }
  // Wi-Fi and the reader's connections are the main task's to use: the reader has taken the last command and has no
  // work in hand (Off, or Join, where it waits for the main task). A lease given is the other way. 7a-13: in Off the
  // reader may be fetching logos ahead of time (aheadMayRun()); the main task takes a lease before it touches the
  // network there.
  bool mainsTurn() const { return cmd == Cmd::None && (stage == Stage::Off || stage == Stage::Join); }
  bool joinDue() const { return mainsTurn() && stage == Stage::Join; }
  void joined() {
    if (joinDue()) stage = Stage::Logo;
  }
  void joinFailed() {
    if (!joinDue()) return;
    stage = Stage::Off;
    phase = Phase::Failed;
    failed = true;
  }
  // The asked-for station's bytes are being read: the player may start on them.
  bool reading() const { return cmd == Cmd::None && stage == Stage::Stream; }
  // What the player shows while the station is read.
  void showing(const bool live) {
    if (reading()) phase = live ? Phase::Live : Phase::Buffering;
  }
  bool takeDropped() { return mainsTurn() && take(dropped); }
  bool takeLogo(bool& fetched) {
    fetched = logoFetched;
    logoFetched = false;
    return take(logoDue);
  }
  bool takeChanged() { return take(changed); }
  bool takeFailed() { return take(failed); }

  // --- The reader task ---
  // Its long waits end early for this: a command to take, or the main task waiting for a lease.
  bool giveWay() const { return cmd != Cmd::None || leaseWanted; }
  // The command it acted on (its connections closed, its state set) is taken; a newer one stays.
  void taken(const uint32_t g) {
    if (g == gen) cmd = Cmd::None;
  }
  // Work begun for command g may still change what is shared.
  bool current(const uint32_t g) const { return cmd == Cmd::None && gen == g; }
  bool commit(const uint32_t g, const Stage s) {
    if (!current(g)) return false;
    stage = s;
    return true;
  }
  bool commit(const uint32_t g, const Stage s, const Phase p) {
    if (!commit(g, s)) return false;
    phase = p;
    return true;
  }
  bool fail(const uint32_t g) {
    if (!commit(g, Stage::Off, Phase::Failed)) return false;
    failed = true;
    return true;
  }
  void logoReady(const uint32_t g, const bool fetchedNow) {
    if (!current(g)) return;
    logoDue = true;
    logoFetched = logoFetched || fetchedNow;
  }
  bool leaseAsked() const { return leaseWanted && !leaseGiven; }
  // True once the main task has ended the lease: the reader goes on.
  bool leaseOver() {
    if (leaseWanted) return false;
    leaseGiven = false;
    return true;
  }

 private:
  void post(const Cmd c, const uint32_t nowMs) {
    cmd = c;
    gen++;
    cmdAtMs = nowMs;
    logoDue = false;
    logoFetched = false;
  }
  static bool take(bool& flag) {
    const bool was = flag;
    flag = false;
    return was;
  }
};

// 7a-11: the radio's Wi-Fi may be turned off for the earbuds (their first stream start is short of internal RAM):
// it is the radio's own and on, no station is wanted (Off: no join, logo, stream or wait), and no network session
// runs (a download, sync or the web server may be using the same Wi-Fi).
inline bool wifiGivable(const bool ownWifi, const bool wifiOn, const Stage stage, const bool netSession) {
  return ownWifi && wifiOn && stage == Stage::Off && !netSession;
}

// 7a-19: Find (lists, book pages, covers: a request on the main task) borrows the network from a station that plays:
// the reader closes its connection, the buffered sound plays on, and the station is opened again after. 7a-18b's
// owner test heard short skips. A borrow is made only while the sound in hand covers it (kBorrowNeedMs: a request
// beside the earbuds takes 1 to 4 s, the station's reopening 1 to 3 s more); with less, a request waits for the
// station to fill (kBorrowWaitMs at most, the screen's input read meanwhile), then the network is said to be busy and
// the screen keeps its loading state and asks again kBorrowRetryMs later; a cover is not asked for until it may.
// drains: the station's sound is being played (the engine on it, not paused); a station still filling before it plays,
// or paused, loses nothing it would play.
constexpr uint32_t kBorrowNeedMs = 10000;
constexpr uint32_t kBorrowWaitMs = 4000;
constexpr uint32_t kBorrowRetryMs = 1500;
enum class Borrow : uint8_t { Go, Wait, NotNow };
inline Borrow borrowPlan(const bool drains, const uint32_t bufferedMs, const uint32_t waitedMs) {
  if (!drains || bufferedMs >= kBorrowNeedMs) return Borrow::Go;
  return waitedMs < kBorrowWaitMs ? Borrow::Wait : Borrow::NotNow;
}

// 7a-23: a borrow that has begun is cut off when the station's sound in hand falls under kBorrowFloorMs, whatever
// step it is in (7a-22: a handshake that failed twice in 25 s ran a station with 16 s in hand dry). Half of
// kBorrowNeedMs: what the station's reopening after the borrow takes (1 to 3 s, above) with 2 s to spare. A station
// that is not being played (drains false) loses nothing and never cuts it.
constexpr uint32_t kBorrowFloorMs = kBorrowNeedMs / 2;
inline bool borrowCut(const bool drains, const uint32_t bufferedMs) { return drains && bufferedMs < kBorrowFloorMs; }
// The most a borrow may still take, from what is in hand now: the time limit of a connection's connect, handshake
// and answer's head, the steps whose waits cannot all be cut. 0: none left.
inline uint32_t borrowLeftMs(const uint32_t bufferedMs) {
  return bufferedMs > kBorrowFloorMs ? bufferedMs - kBorrowFloorMs : 0;
}

// 7a-24: the station's sound as a borrow sees it. None: no station to protect (none, or paused by a press). Plays:
// its sound is being played and drains (the engine on it, running). Silent: wanted, and nothing of it is heard (it
// fills before it plays, waits for a refill, or its decoder gave up on a gap and has not been told to start again).
// 7a-23 at 477-482 s: the decoder had ended at 464.6 s (it starved 20 s after a borrow cut at 5 s) while the player,
// its main task held by the update, still counted the bytes in hand (10094 ms) as sound that plays; the borrow went on
// and its end found the engine off ("0 ms after"). It ran nothing dry; the station had been silent since 464.6 s.
enum class StationSound : uint8_t { None, Plays, Silent };

// 7a-24 (item 4c), 7a-27: an update's borrow (Home's widgets on the radio's Wi-Fi beside a station) needs a larger
// cushion than Find's. Floor: at Find's 5 s the station's reopening alone used it all (7a-23 at 447 s: cut at 4947 ms,
// dry by 452 s), so an update's borrow is cut at 9 s (not to be lowered). Need: what a station settles at differs by
// station, not by Wi-Fi: the bytes in its ring settle at 0 s (France Inter, Cadena 100, NTS), 1 s (Classic FM), 4 s
// (Radio Paradise), 6-7 s (Your Classical, KEXP), 12-13 s (SomaFM, BBC in pieces, Capital) or 25-65 s (WDCB, NPR),
// and the decoded sound adds about 8 s when its ring is full: from about 8 s to over 60 s in hand. 7a-24's 15 s came
// from one BBC sample; Your Classical (direct MP3) holds 14.0-14.5 s (7a-26, 16 readings) and every request of two
// updates was refused. 13 s leaves 4 s per request above the floor: 28 update borrows (7a-24, 7a-25) cost the station
// 1.8 s at the median and 3.9 s at the 90th percentile (3 over 3 s, 2 over 4 s; the floor cuts those). A direct
// station is reopened after each borrow and its server's burst refills it (7a-19c: 12.8 s in hand grew to 49 s over
// successive borrows). It waits for the station kUpdateBorrowWaitMs at most, and not at all when the station's recent
// peak (StationPeak) is under the need: waiting cannot bring it there. A silent station that is wanted is not borrowed
// from at all (the network is what it needs to play again), and a borrow is cut when the station falls silent under it.
constexpr uint32_t kUpdateBorrowNeedMs = 13000;
constexpr uint32_t kUpdateBorrowFloorMs = 9000;
constexpr uint32_t kUpdateBorrowWaitMs = 12000;

// 7a-27: the highest sound in hand seen while the station played, over the last 30 s of its play (two halves of 15 s:
// the peak covers the last 15 to 30 s). Known once it has played 30 s without a break; a break (it fell silent, was
// paused, another station) begins it again. Sampled wherever the sound in hand is read.
constexpr uint32_t kPeakWindowMs = 30000;
struct StationPeak {
  bool playing = false;
  uint32_t sinceMs = 0;  // when this run of play began
  uint32_t halfMs = 0;   // when the current half began
  uint32_t cur = 0;      // the highest in the current half
  uint32_t prev = 0;     // the highest in the half before
  void reset() { *this = StationPeak{}; }
  void note(const uint32_t now, const uint32_t inHandMs) {
    if (!playing) {
      playing = true;
      sinceMs = halfMs = now;
      cur = prev = 0;
    }
    const uint32_t half = kPeakWindowMs / 2;
    if (now - halfMs >= 2 * half) {  // nothing seen for a whole window: the old halves say nothing now
      prev = 0;
      cur = 0;
      halfMs = now;
    } else if (now - halfMs >= half) {
      prev = cur;
      cur = 0;
      halfMs = now;
    }
    if (inHandMs > cur) cur = inHandMs;
  }
  bool known(const uint32_t now) const { return playing && now - sinceMs >= kPeakWindowMs; }
  uint32_t peak() const { return cur > prev ? cur : prev; }
};

// NotNow at once when the station plays, its recent peak is known and under the need (7a-26: Transit waited 12004 ms
// beside a station that never held 15 s). A station whose peak is not known yet (it began less than 30 s ago) waits.
inline bool peakTooLow(const StationSound s, const bool peakKnown, const uint32_t peakMs) {
  return s == StationSound::Plays && peakKnown && peakMs < kUpdateBorrowNeedMs;
}
inline Borrow updateBorrowPlan(const StationSound s, const uint32_t bufferedMs, const uint32_t waitedMs,
                               const uint32_t maxWaitMs, const bool peakKnown = false, const uint32_t peakMs = 0) {
  if (s == StationSound::None) return Borrow::Go;
  if (s == StationSound::Plays && bufferedMs >= kUpdateBorrowNeedMs) return Borrow::Go;
  if (peakTooLow(s, peakKnown, peakMs)) return Borrow::NotNow;
  return waitedMs < maxWaitMs ? Borrow::Wait : Borrow::NotNow;
}
inline bool updateBorrowCut(const StationSound s, const uint32_t bufferedMs) {
  if (s == StationSound::Silent) return true;
  return s == StationSound::Plays && bufferedMs < kUpdateBorrowFloorMs;
}
inline uint32_t updateBorrowLeftMs(const uint32_t bufferedMs) {
  return bufferedMs > kUpdateBorrowFloorMs ? bufferedMs - kUpdateBorrowFloorMs : 0;
}
// One update's borrows wait for the station once: after a request found it short for its whole wait, the update's
// next ones go now or not at all (five requests beside a station still filling would hold the screen a minute). 7a-27:
// per update, begun fresh by each update (a tap): 7a-26 at 174.2 s gave the Calendar page's update no wait because the
// Transit page's had given up 53 s before (a 60 s window that reached across updates).
struct UpdateWaits {
  bool gaveUp = false;
  void begin() { gaveUp = false; }
  void waitedInVain() { gaveUp = true; }
  uint32_t maxWaitMs(const uint32_t wantedWaitMs) const { return gaveUp ? 0 : wantedWaitMs; }
};

// 7a-24 (item 5): a station's earbud stream is started before Wi-Fi (memory). While the earbud manager is still
// connecting one of them (looked for, connecting, securing, configuring), the stream is not asked for yet: the connect
// is waited for, kFirstConnectWaitMs at most from the first look (7a-23 at 151 s: asked with the right earbud still
// configuring, the stream did not start in 3 s, Wi-Fi was joined beside the connect and the play was then refused for
// memory). Wait: ask again; Start: the stream is asked for now; Skip: nothing to start (streaming already, or none
// connected when the wait is over): Wi-Fi is joined and the play holds its place.
constexpr uint32_t kFirstConnectWaitMs = 15000;
enum class FirstPlan : uint8_t { Wait, Start, Skip };
inline FirstPlan streamFirstPlan(const int connected, const int connecting, const bool streaming,
                                 const uint32_t sinceMs) {
  if (streaming) return FirstPlan::Skip;
  if (connecting > 0 && sinceMs < kFirstConnectWaitMs) return FirstPlan::Wait;
  return connected > 0 ? FirstPlan::Start : FirstPlan::Skip;
}

// 7a-24 (item 6b): the first piece of a station just opened that got no answer is asked for again at once, once, on a
// new connection (7a-22 at 478 s: a piece on a kept connection waited out its time, and the next try went through the
// list again: 13 s and 16 s of silence). Not after a piece has come (the usual retries), not for a cut or a time
// limit's end.
inline bool pieceAgainAtOnce(const bool noPieceYet, const bool alreadyAgain, const bool noAnswer) {
  return noPieceYet && !alreadyAgain && noAnswer;
}

// 7a-24 (item 6a): Wi-Fi joined again without the scan. The access point joined before in this start-up (its name,
// BSSID and channel kept) is joined straight on its channel while that name is still saved; failing within
// kQuickJoinMs (or refused before), the usual step-by-step join (scan, strongest first) follows. The scan beside the
// earbud link took 8.8 s of a join's 11.3 s (7a-23 at 166 s and 194 s).
constexpr uint32_t kQuickJoinMs = 8000;
inline bool quickJoinFirst(const bool remembered, const bool stillSaved, const bool failedBefore) {
  return remembered && stillSaved && !failedBefore;
}
inline bool quickJoinOver(const uint32_t sinceMs, const bool refused) { return refused || sinceMs >= kQuickJoinMs; }

// 7a-20 (item 1a): what the radio's Wi-Fi gives the earbuds' radio when it asks for internal RAM (its Bluetooth start
// or a first stream start, short of it; LeAudioRadio.h memoryHeld()). Idle: nothing uses it (wifiGivable() and no
// download, network session or join). Download: a download on the download task, which steps aside at its next piece.
// PausedStation: a station paused (7a-19 at 481 s: Settings > Connect was refused while one was paused with its buffer
// full, because only a station that was off counted): it is let go as a pause of over
// five minutes lets it go, and play opens it again. A station that plays, a network session, and the main task's own
// requests keep it.
enum class Give : uint8_t { Nothing, Idle, Download, PausedStation };
inline Give memoryGive(const bool ownWifi, const bool wifiOn, const Stage stage, const bool netSession,
                       const bool downloadBusy, const bool mainHolds, const bool joinAsked, const bool stationPaused) {
  if (!ownWifi || !wifiOn || netSession) return Give::Nothing;
  if (stage == Stage::Off) {
    if (!downloadBusy && !joinAsked) return Give::Idle;
    return downloadBusy && !mainHolds ? Give::Download : Give::Nothing;
  }
  return stationPaused && !downloadBusy && !mainHolds && !joinAsked ? Give::PausedStation : Give::Nothing;
}

// 7a-20 (item 1b): Wi-Fi turns itself off kQuietOffMs after its last use by a download or Find when nothing else needs
// it: no station wanted (playing or paused), none used in the last kIdleOffMs (the 3-minute rule stays for stations,
// so a change of station does not join again), no download or join, no network session, no request of the main
// task's, and no Find screen showing (a Find screen counts as use on every pass). 20 s: longer than a Find request's
// gaps and a hop from Find to Downloads and back (a few seconds), short enough that the earbuds, a play or the
// heap's tidy-up (a quiet restart at the next idle moment) do not wait on an idle Wi-Fi for minutes.
constexpr uint32_t kQuietOffMs = 20000;
inline bool quietOff(const bool ownWifi, const bool wifiOn, const Stage stage, const bool netBusy, const bool mainHolds,
                     const uint32_t sinceUseMs, const bool stationRecent) {
  return ownWifi && wifiOn && stage == Stage::Off && !netBusy && !mainHolds && !stationRecent &&
         sinceUseMs >= kQuietOffMs;
}

// 7a-20 (item 3): a join for the main task (a station, Find), a pass at a time. StreamFirst: the earbuds' stream is
// being started first (a station; memory), ask again. Use: Wi-Fi is joined: used as it is. Wait: a join is under way
// (a download's): it is waited for and used, never begun again. Begin: none, the step-by-step join begins.
enum class JoinPlan : uint8_t { StreamFirst, Use, Wait, Begin };
inline JoinPlan joinPlan(const bool online, const bool joining, const bool streamFirstBusy) {
  if (streamFirstBusy) return JoinPlan::StreamFirst;
  if (online) return JoinPlan::Use;
  return joining ? JoinPlan::Wait : JoinPlan::Begin;
}

// 7a-21: a cover step (a picture fetched, a thumbnail made) beside the sound. Never within kCoverStrainQuietMs of a strain
// of the sound (a slow decode chunk, late earbud frames: audio wins). Beside sound from the card, kCoverGapMs from the end
// of one to the next (7a-20). Beside a station, no gap: each list cover is a borrow of the station's network, made only
// while its sound in hand covers it (borrowPlan(): 10 s at least), so the next goes as soon as the sound allows (7a-20:
// covers took 1.4-7 s each with 12-25 s in hand, and the fixed 4 s gap made a page of seven take over a minute). The
// tapped page's own picture is never spaced. Nothing playing: no pace.
constexpr uint32_t kCoverGapMs = 4000;
constexpr uint32_t kCoverStrainQuietMs = 10000;
inline bool coverMayGo(const bool playing, const bool station, const bool pageCover, const uint32_t sinceStrainMs,
                       const uint32_t sinceLastStepMs) {
  if (!playing) return true;
  if (sinceStrainMs < kCoverStrainQuietMs) return false;
  return pageCover || station || sinceLastStepMs >= kCoverGapMs;
}

// 7a-13: the logos of Favorites and recently played stations are fetched ahead of time on the radio's own Wi-Fi only
// while it is idle in the way wifiGivable() means (and joined), nothing has been asked of the radio for kAheadQuietMs
// (a station changed by Forward or Back passes through Off), and the card may be written (cardOk: a song read from
// the card has sound in hand). It never keeps Wi-Fi on: the 3-minute rule runs as before.
constexpr uint32_t kAheadQuietMs = 3000;
inline bool aheadMayRun(const bool ownWifi, const bool joined, const Stage stage, const bool netSession,
                        const uint32_t quietMs, const bool cardOk) {
  return wifiGivable(ownWifi, joined, stage, netSession) && quietMs >= kAheadQuietMs && cardOk;
}

}  // namespace radio::handoff
