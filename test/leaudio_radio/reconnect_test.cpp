// CrossFade 4c: host test of the earbud link's reconnect timing (src/leaudio/reconnect_pure.h): when it tries, how
// the tries move apart, when it stops, and that a wanted drop never starts it.
//   c++ -std=c++17 -Wall -Wextra -Werror -o reconnect_test reconnect_test.cpp && ./reconnect_test
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "../../src/leaudio/reconnect_pure.h"

using leaudio::Reconnect;
using Do = Reconnect::Do;

static int g_fail = 0;
#define CHECK(x)                                             \
  do {                                                       \
    if (!(x)) {                                              \
      printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x);    \
      g_fail++;                                              \
    }                                                        \
  } while (0)

// Runs the clock in 100 ms steps until poll() answers something, or `ms` have gone.
static Do waitFor(Reconnect& r, uint32_t& now, const uint32_t ms, const bool some, const bool all) {
  for (uint32_t t = 0; t <= ms; t += 100, now += 100) {
    const Do d = r.poll(now, some, all);
    if (d != Do::Nothing) return d;
  }
  return Do::Nothing;
}

static void nothingUntilALoss() {
  Reconnect r;
  uint32_t now = 1000;
  CHECK(!r.active() && !r.gaveUp());
  CHECK(waitFor(r, now, 600000, false, false) == Do::Nothing);  // nothing connected at boot: nothing is tried
  r.cancel();  // Disconnect, the wired output, sleep, Wi-Fi
  CHECK(waitFor(r, now, 600000, false, false) == Do::Nothing);
}

static void bothGoneTriesMoveApartAndStopAtTheLimit() {
  Reconnect r;
  uint32_t now = 5000;
  r.lost(now, false, 120000);
  CHECK(r.active());
  CHECK(r.kind() == Reconnect::Kind::All);
  const uint32_t t0 = now;
  // First try 2 s after the loss; each try here takes 20 s (a search that finds nothing).
  static const uint32_t gaps[] = {2000, 5000, 10000, 20000};
  uint32_t expect = t0;
  int tries = 0;
  for (;;) {
    const Do d = waitFor(r, now, 200000, false, false);
    if (d == Do::GiveUp) break;
    CHECK(d == Do::TryAll);
    CHECK(tries < 4);
    if (tries < 4) {
      expect += gaps[tries];
      CHECK(now >= expect && now <= expect + 100);
    }
    now += 20000;  // the try
    expect = now;
    r.tried(now);
    tries++;
  }
  // 2 + 20 + 5 + 20 + 10 + 20 + 20 + 20 = 117 s: four tries inside 120 s, the fifth would start at 147 s.
  CHECK(tries == 4);
  CHECK(now - t0 >= 120000 && now - t0 <= 120200);
  CHECK(!r.active() && r.gaveUp());
  CHECK(waitFor(r, now, 600000, false, false) == Do::Nothing);  // said once, then quiet
  CHECK(r.gaveUp());
}

static void aLongWindowStillStopsAfterEightTries() {
  Reconnect r;
  uint32_t now = 0;
  r.lost(now, false, 900000);  // LEA AUTO 900
  int tries = 0;
  uint32_t lastGap = 0;
  for (;;) {
    const uint32_t before = now;
    const Do d = waitFor(r, now, 900000, false, false);
    if (d != Do::TryAll) {
      CHECK(d == Do::GiveUp);
      break;
    }
    lastGap = now - before;
    now += 20000;
    r.tried(now);
    tries++;
  }
  CHECK(tries == Reconnect::kMaxTries);
  CHECK(lastGap >= 30000 && lastGap <= 30100);  // 2, 5, 10, 20, then 30 s each
  CHECK(r.gaveUp());
}

static void backAgainEndsItAndTheNextLossStartsAfresh() {
  Reconnect r;
  uint32_t now = 100;
  r.lost(now, false, 120000);
  CHECK(waitFor(r, now, 10000, false, false) == Do::TryAll);
  now += 6000;
  r.tried(now);
  CHECK(r.poll(now, true, true) == Do::Nothing);  // both back
  CHECK(!r.active() && !r.gaveUp());
  CHECK(waitFor(r, now, 600000, true, true) == Do::Nothing);
  r.lost(now, false, 120000);
  CHECK(r.tries() == 0);
  const uint32_t t1 = now;
  CHECK(waitFor(r, now, 10000, false, false) == Do::TryAll);
  CHECK(now - t1 >= 2000 && now - t1 <= 2100);
}

static void aBudDroppingAgainDuringATryDoesNotResetTheCount() {
  Reconnect r;
  uint32_t now = 0;
  r.lost(now, false, 900000);
  for (int i = 0; i < 3; i++) {
    CHECK(waitFor(r, now, 100000, false, false) == Do::TryAll);
    now += 3000;
    r.lost(now, false, 900000);  // it connected and dropped straight away
    r.tried(now);
  }
  CHECK(r.tries() == 3);
}

static void aWantedDropStopsItAtOnce() {
  Reconnect r;
  uint32_t now = 0;
  r.lost(now, false, 120000);
  now += 500;
  r.cancel();
  CHECK(!r.active() && !r.gaveUp());
  CHECK(waitFor(r, now, 600000, false, false) == Do::Nothing);
}

static void oneBudMissingHasItsOwnLimitAndLeavesThePlayingOneAlone() {
  Reconnect r;
  uint32_t now = 0;
  r.lost(now, true, 120000);  // the right bud went, the left one plays
  CHECK(r.kind() == Reconnect::Kind::Other);
  const uint32_t t0 = now;
  CHECK(waitFor(r, now, 10000, true, false) == Do::TryOther);
  CHECK(now - t0 >= 5000 && now - t0 <= 5100);
  // The manager listens in the background and never calls tried(): it stops by time, after 10 minutes.
  uint32_t n = 0;
  Do d = Do::Nothing;
  while ((d = r.poll(now, true, false)) == Do::TryOther && n++ < 100000) now += 100;
  CHECK(d == Do::GiveUp);
  CHECK(now - t0 >= Reconnect::kOtherLimitMs && now - t0 <= Reconnect::kOtherLimitMs + 100);
  CHECK(r.gaveUp());
  // With explicit tries it stops after eight of them.
  Reconnect q;
  now = 0;
  q.lost(now, true, 120000);
  int tries = 0;
  for (;;) {
    d = waitFor(q, now, 700000, true, false);
    if (d != Do::TryOther) break;
    now += 20000;
    q.tried(now);
    tries++;
  }
  CHECK(d == Do::GiveUp);
  CHECK(tries == Reconnect::kMaxTries);
}

static void theFirstBudBackStartsTheOtherOnesOwnCount() {
  Reconnect r;
  uint32_t now = 0;
  r.lost(now, false, 120000);
  CHECK(waitFor(r, now, 10000, false, false) == Do::TryAll);
  now += 8000;
  r.tried(now);  // the left bud is back, the right one is not
  const uint32_t t1 = now;
  CHECK(waitFor(r, now, 10000, true, false) == Do::TryOther);
  CHECK(r.kind() == Reconnect::Kind::Other);
  CHECK(r.tries() == 0);
  CHECK(now - t1 >= 5000 && now - t1 <= 5100);
  CHECK(r.secondsLeft(now) > 590 && r.secondsLeft(now) <= 600);
  // ... and the playing one going too is a loss of everything again.
  r.lost(now, false, 120000);
  CHECK(r.kind() == Reconnect::Kind::All);
  CHECK(r.secondsLeft(now) == 120);
}

static void theClockMayWrap() {
  Reconnect r;
  uint32_t now = 0xFFFFF000u;  // 4 s before millis() wraps
  r.lost(now, false, 120000);
  const uint32_t t0 = now;
  CHECK(waitFor(r, now, 10000, false, false) == Do::TryAll);
  CHECK(static_cast<uint32_t>(now - t0) >= 2000 && static_cast<uint32_t>(now - t0) <= 2100);
  now += 20000;
  r.tried(now);
  CHECK(waitFor(r, now, 10000, false, false) == Do::TryAll);
  CHECK(r.active());
}

// CrossFade 4d: the left slot's bud dropping while the right slot's plays is the same "Other" case as the right one
// dropping: the playing one is left alone, the missing one is asked back on the Other schedule. (manager.cpp now passes
// "some plays" for either slot.) Both going one after the other is a loss of everything.
static void eitherBudMissingIsTheOtherCase() {
  Reconnect r;
  uint32_t now = 1000;
  r.lost(now, true, 120000);  // the left slot's bud went; the right slot's plays on
  CHECK(r.kind() == Reconnect::Kind::Other);
  const uint32_t t0 = now;
  CHECK(waitFor(r, now, 10000, true, false) == Do::TryOther);
  CHECK(now - t0 >= 5000 && now - t0 <= 5100);
  r.tried(now);
  // back: both play again
  CHECK(waitFor(r, now, 1000, true, true) == Do::Nothing);
  CHECK(!r.active());
  // the left slot's bud goes, then the right slot's 300 ms later (both into the case): All, at once
  r.lost(now, true, 120000);
  now += 300;
  r.lost(now, false, 120000);
  CHECK(r.kind() == Reconnect::Kind::All);
  CHECK(waitFor(r, now, 5000, false, false) == Do::TryAll);
  // the second disconnect seen before the first lane had stopped (both say "the other plays"): the poll that sees
  // nothing playing switches to All by itself
  Reconnect s;
  now = 50000;
  s.lost(now, true, 120000);
  s.lost(now + 100, true, 120000);
  CHECK(s.kind() == Reconnect::Kind::Other);
  CHECK(waitFor(s, now, 5000, false, false) == Do::TryAll);
  CHECK(s.kind() == Reconnect::Kind::All);
}

// CrossFade 4d.1, the bug of 4d run 2: the manager told the reconnect "lost, the other plays", and its next poll, in the
// same pass, still reported both buds playing (the stream had not noticed the loss yet). That ended the search at once
// and the missing bud was never looked for. A "both play" that soon after a loss is not believed any more.
static void aStaleBothPlayRightAfterALossDoesNotEndTheSearch() {
  Reconnect r;
  uint32_t now = 107017;
  r.lost(now, true, 120000);
  CHECK(r.active() && r.kind() == Reconnect::Kind::Other);
  CHECK(r.poll(now, true, true) == Do::Nothing);  // the same pass: both lanes still look up
  CHECK(r.active());
  CHECK(r.poll(now + 400, true, true) == Do::Nothing);  // the left lane is still being stopped
  CHECK(r.active());
  // the stream caught up: one plays, the other is missing -> the Other schedule, first try 5 s after the loss
  const Do d = waitFor(r, now, 10000, true, false);
  CHECK(d == Do::TryOther);
  CHECK(now - 107017 >= 5000 && now - 107017 <= 5100);
  r.tried(now);
  // a real return, long after the loss, ends it as before
  now += 20000;
  CHECK(r.poll(now, true, true) == Do::Nothing);
  CHECK(!r.active() && !r.gaveUp());
  // the same for a loss of both: a stale "both play" in the settle time does not end it either
  Reconnect s;
  now = 5000;
  s.lost(now, false, 120000);
  CHECK(s.poll(now + 10, true, true) == Do::Nothing && s.active());
  CHECK(waitFor(s, now, 5000, false, false) == Do::TryAll);
  // a "both play" just past the settle time is believed
  Reconnect t;
  now = 0;
  t.lost(now, true, 120000);
  CHECK(t.poll(Reconnect::kSettleMs, true, true) == Do::Nothing && !t.active());
}

static void whyNothingLooksForTheMissingBud() {
  using leaudio::LookState;
  using leaudio::whyNotLooking;
  LookState looking{true, false, false, false, true, false, false};
  CHECK(whyNotLooking(looking) == nullptr);  // the search runs: background scan or tries
  LookState s = looking;
  s.searchActive = false;  // 4d run 2: ended by the stale poll
  CHECK(whyNotLooking(s) != nullptr && strstr(whyNotLooking(s), "no search is running") != nullptr);
  s.gaveUp = true;
  CHECK(strstr(whyNotLooking(s), "ended at its limit") != nullptr);
  s = looking;
  s.missingBusy = true;
  CHECK(strstr(whyNotLooking(s), "not idle") != nullptr);
  s = looking;
  s.userLetGo = true;
  s.searchActive = false;
  CHECK(strstr(whyNotLooking(s), "let go on purpose") != nullptr);
  s = looking;
  s.wifi = true;
  CHECK(strstr(whyNotLooking(s), "Wi-Fi") != nullptr);
  s = looking;
  s.stopAsked = true;
  CHECK(strstr(whyNotLooking(s), "stop") != nullptr);
  s = looking;
  s.expectTwo = false;  // a single device: nothing is missing
  s.searchActive = false;
  CHECK(whyNotLooking(s) == nullptr);
}

static void theRankEachSlotAsksFor() {
  using leaudio::joinAddrIndex;
  using leaudio::joinWantRank;
  // the right slot (as go_right always did): the right bud, unless the left slot holds the right one
  CHECK(joinWantRank(1, 1) == 2 && joinWantRank(1, 0) == 2 && joinWantRank(1, 2) == 1);
  // 4d, the left slot coming back: the left bud, unless the right slot holds the left one (it connected alone first)
  CHECK(joinWantRank(0, 2) == 1 && joinWantRank(0, 0) == 1 && joinWantRank(0, 1) == 2);
  // stored addresses by rank (0 left, 1 right); manager.cpp's background scan used g_conns[0].rank == 2 ? 0 : 1
  for (uint8_t r0 = 0; r0 <= 2; r0++) CHECK(joinAddrIndex(1, r0) == (r0 == 2 ? 0 : 1));
  for (uint8_t r1 = 0; r1 <= 2; r1++) CHECK(joinAddrIndex(0, r1) == (r1 == 1 ? 1 : 0));
}

static void theRegroupIsRateLimited() {
  leaudio::Regroup g;
  CHECK(g.allowed(0) && g.allowed(123456));
  g.taken(10000);
  CHECK(!g.allowed(10000) && !g.allowed(10000 + leaudio::Regroup::kGapMs - 1));
  CHECK(g.allowed(10000 + leaudio::Regroup::kGapMs));
  CHECK(g.secondsSince(70000) == 60);
  g.reset();  // Connect from the screen, radio off
  CHECK(g.allowed(10001));
  g.taken(0xFFFFF000u);  // across the wrap of millis()
  CHECK(!g.allowed(0x00010000u));
  CHECK(g.allowed(0xFFFFF000u + leaudio::Regroup::kGapMs));
}

// 5i: the idle switch-off. The log: both ears streaming, "nothing played for 10 minutes" 200 s after boot.
static void theIdleSwitchOffIsNotFooledByANewerFrameTime() {
  const uint32_t limit = 10u * 60u * 1000u;
  CHECK(leaudio::elapsedMs(200000, 200003) == 0);            // the audio task stored a newer time after `now` was read
  CHECK(!leaudio::idleOffDue(200000, 200003, limit, false));  // (the old unsigned compare saw 4294967293 ms here)
  CHECK(!leaudio::idleOffDue(200000, 200000, limit, false));
  CHECK(!leaudio::idleOffDue(200000 + limit, 200000, limit, false));     // exactly the limit: not yet
  CHECK(leaudio::idleOffDue(200000 + limit + 1, 200000, limit, false));  // ten minutes without a frame: off
  CHECK(!leaudio::idleOffDue(200000 + limit + 1, 200000, limit, true));  // never with frames waiting in a running stream
  // across the wrap of millis()
  CHECK(leaudio::elapsedMs(0x00000010u, 0xFFFFFFF0u) == 0x20);
  CHECK(!leaudio::idleOffDue(0x00000010u, 0xFFFFFFF0u, limit, false));
  CHECK(leaudio::idleOffDue(0xFFFFFFF0u + limit + 1, 0xFFFFFFF0u, limit, false));
  CHECK(!leaudio::idleOffDue(0xFFFFFFFEu, 0x00000002u, limit, false));  // newer `last` on the far side of the wrap
}

// 5o: Wired USB chosen while music played; the stopping stream asked for the earbuds again and they came back.
static void aPlayDoesNotBringTheEarbudsBackOnceWiredIsChosen() {
  CHECK(leaudio::playAskStands(true, false, false));    // the earbuds are the output: a play looks for them
  CHECK(!leaudio::playAskStands(true, true, false));    // wired is the output: dropped
  CHECK(!leaudio::playAskStands(true, false, true));    // asked while the link was being shut down: dropped
  CHECK(!leaudio::playAskStands(false, false, false));  // nothing asked
}

// 6c: while Wired USB is the chosen output nothing connects the earbuds or searches for them; Forget and letting
// them go still work. With the earbuds chosen everything goes ahead.
static void wiredRefusesConnectAndSearchButNotForget() {
  using leaudio::LinkAsk;
  const LinkAsk refused[] = {LinkAsk::Connect, LinkAsk::Choose, LinkAsk::Search, LinkAsk::Play, LinkAsk::Console};
  for (const LinkAsk a : refused) {
    CHECK(!leaudio::linkAskStands(a, true));
    CHECK(leaudio::linkAskStands(a, false));
    CHECK(strcmp(leaudio::linkAskName(a), "?") != 0);  // each refusal is logged by name
  }
  CHECK(leaudio::linkAskStands(LinkAsk::Forget, true));
  CHECK(leaudio::linkAskStands(LinkAsk::LetGo, true));
  CHECK(leaudio::linkAskStands(LinkAsk::Forget, false));
  CHECK(leaudio::linkAskStands(LinkAsk::LetGo, false));
}

// 6a refused the right earbud for 832 bytes; 6b passed by 220. The first stream keeps its 20 KB.
static void theSecondEarbudNeedsLessMemoryThanTheFirst() {
  CHECK(!leaudio::streamRamEnough(19648, 10228, false));  // a first stream into 19.6 KB: refused, as before
  CHECK(leaudio::streamRamEnough(20480, 8192, false));
  CHECK(leaudio::streamRamEnough(33948, 7156, false));   // 7a-22: 7a-20's refused play (34 KB free, pieces of 7 KB)
  CHECK(!leaudio::streamRamEnough(33948, 4095, false));  // still a floor: no 4 KB block
  CHECK(leaudio::streamRamEnough(19648, 10228, true));    // 6a's right earbud, the left one streaming: starts
  CHECK(leaudio::streamRamEnough(20700, 11764, true));    // 6b's
  CHECK(!leaudio::streamRamEnough(12287, 11764, true));   // still a floor: under 12 KB, or no 4 KB block
  CHECK(!leaudio::streamRamEnough(16000, 4095, true));
}

// 7a-11: memory is asked back (the radio's idle Wi-Fi) only for the first earbud, and only when some is held.
static void onlyTheFirstEarbudAsksForMemoryBack() {
  CHECK(leaudio::memoryWorthAsking(false, true));    // nothing streams yet: the play would not be heard
  CHECK(!leaudio::memoryWorthAsking(false, false));  // nothing held that could be given back: refused at once
  CHECK(!leaudio::memoryWorthAsking(true, true));    // a second earbud joining: the first one plays meanwhile
  CHECK(!leaudio::memoryWorthAsking(true, false));
}

// 7a-15: the Bluetooth radio's start asks for the radio's idle Wi-Fi only when it would be refused for memory and some
// is held; the console's "no check" never asks. 7a-14 log: 76304 free of 76800 needed, largest 32756 of 12288.
static void theRadioStartAsksForMemoryOnlyWhenShortAndSomeIsHeld() {
  using leaudio::RadioStart;
  using leaudio::radioStartPlan;
  constexpr uint32_t kNeed = 76800, kLargest = 12288;
  CHECK(radioStartPlan(76304, 32756, kNeed, kLargest, true, true) == RadioStart::Ask);      // the 7a-14 case
  CHECK(radioStartPlan(76304, 32756, kNeed, kLargest, true, false) == RadioStart::Refuse);  // nothing held: as before
  CHECK(radioStartPlan(80000, 11000, kNeed, kLargest, true, true) == RadioStart::Ask);      // short of a block
  CHECK(radioStartPlan(80000, 11000, kNeed, kLargest, true, false) == RadioStart::Refuse);
  CHECK(radioStartPlan(kNeed, kLargest, kNeed, kLargest, true, true) == RadioStart::Go);  // exactly enough
  CHECK(radioStartPlan(97000, 32756, kNeed, kLargest, true, true) == RadioStart::Go);     // after Wi-Fi let go
  CHECK(radioStartPlan(1000, 100, kNeed, kLargest, false, true) == RadioStart::Go);       // LEA RAMMIN 0
  CHECK(radioStartPlan(1000, 100, kNeed, kLargest, false, false) == RadioStart::Go);
}

int main() {
  theSecondEarbudNeedsLessMemoryThanTheFirst();
  onlyTheFirstEarbudAsksForMemoryBack();
  theRadioStartAsksForMemoryOnlyWhenShortAndSomeIsHeld();
  aPlayDoesNotBringTheEarbudsBackOnceWiredIsChosen();
  wiredRefusesConnectAndSearchButNotForget();
  theIdleSwitchOffIsNotFooledByANewerFrameTime();
  eitherBudMissingIsTheOtherCase();
  aStaleBothPlayRightAfterALossDoesNotEndTheSearch();
  whyNothingLooksForTheMissingBud();
  theRankEachSlotAsksFor();
  theRegroupIsRateLimited();
  nothingUntilALoss();
  bothGoneTriesMoveApartAndStopAtTheLimit();
  aLongWindowStillStopsAfterEightTries();
  backAgainEndsItAndTheNextLossStartsAfresh();
  aBudDroppingAgainDuringATryDoesNotResetTheCount();
  aWantedDropStopsItAtOnce();
  oneBudMissingHasItsOwnLimitAndLeavesThePlayingOneAlone();
  theFirstBudBackStartsTheOtherOnesOwnCount();
  theClockMayWrap();
  printf("reconnect_test: %s\n", g_fail ? "FAILED" : "all passed");
  return g_fail ? 1 : 0;
}
