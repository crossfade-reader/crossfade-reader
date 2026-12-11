// 6f: host test of connecting the earbuds when an audio player opens (src/leaudio/open_connect_pure.h): when it starts,
// when it does not, how a play joins it instead of starting a second connect, and when the radio goes off again.
//   c++ -std=c++17 -Wall -Wextra -Werror -o open_connect_test open_connect_test.cpp && ./open_connect_test
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "../../src/leaudio/open_connect_pure.h"

using leaudio::OpenAsk;
using leaudio::OpenConnect;
using leaudio::OpenWhy;
using After = OpenConnect::After;

static int g_fail = 0;
static int g_checks = 0;
#define CHECK(x)                                          \
  do {                                                    \
    g_checks++;                                           \
    if (!(x)) {                                           \
      printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); \
      g_fail++;                                           \
    }                                                     \
  } while (0)

// manager.cpp's windows: a play's own search (kScanUserMs) and the second bud's (half of the first one's).
constexpr uint32_t kPlayScanMs = 60000;
constexpr uint32_t kSearch = OpenConnect::kSearchMs;

static OpenAsk allowed() {
  OpenAsk a;
  a.earbudsOutput = true;
  a.remembered = true;
  return a;
}

static void itConnectsOnlyWhenEverythingAllows() {
  CHECK(leaudio::openWhy(allowed()) == OpenWhy::Go);
  OpenAsk a = allowed();
  a.earbudsOutput = false;
  CHECK(leaudio::openWhy(a) == OpenWhy::NotEarbuds);  // the wired output chosen
  a = allowed();
  a.remembered = false;
  CHECK(leaudio::openWhy(a) == OpenWhy::NotRemembered);
  a = allowed();
  a.wifi = true;
  CHECK(leaudio::openWhy(a) == OpenWhy::Wifi);
  a = allowed();
  a.refused = true;
  CHECK(leaudio::openWhy(a) == OpenWhy::Refused);
  a = allowed();
  a.linkInUse = true;
  CHECK(leaudio::openWhy(a) == OpenWhy::InUse);  // connected, connecting, reconnecting or streaming already
  a = allowed();
  a.asked = true;
  CHECK(leaudio::openWhy(a) == OpenWhy::Asked);  // a play or a Connect asked meanwhile: it does the connecting
  // The wired output wins over everything else; nothing else is looked at for it.
  OpenAsk all;
  all.wifi = all.refused = all.linkInUse = all.asked = true;
  CHECK(leaudio::openWhy(all) == OpenWhy::NotEarbuds);
  for (int w = 0; w <= static_cast<int>(OpenWhy::Asked); w++)
    CHECK(strcmp(leaudio::openWhyText(static_cast<OpenWhy>(w)), "?") != 0);
}

static void itStartsAfterTheDelayOnlyIfAPlayerIsStillOpen() {
  OpenConnect o;
  CHECK(!o.startDue(1000, true));  // nothing asked
  o.playerOpened(1000);
  CHECK(o.asked());
  CHECK(!o.startDue(1000 + OpenConnect::kStartDelayMs - 1, true));
  CHECK(o.startDue(1000 + OpenConnect::kStartDelayMs, true));
  CHECK(!o.asked());
  CHECK(!o.startDue(1000 + OpenConnect::kStartDelayMs + 10, true));  // once

  // A player passed through (opened and left within the delay): nothing starts, and nothing later either.
  OpenConnect p;
  p.playerOpened(5000);
  CHECK(!p.startDue(5500, false));
  CHECK(!p.asked());
  CHECK(!p.startDue(9000, true));

  // From one player to another: the delay counts from the last opening.
  OpenConnect q;
  q.playerOpened(0);
  q.playerOpened(1000);
  CHECK(!q.startDue(OpenConnect::kStartDelayMs, true));
  CHECK(q.startDue(1000 + OpenConnect::kStartDelayMs, true));

  // A play (or a Connect) picked up within the delay takes the link over: the pending start is dropped.
  OpenConnect r;
  r.playerOpened(0);
  r.takenOver();
  CHECK(!r.startDue(OpenConnect::kStartDelayMs * 2, true));
}

static void nothingFoundAndNoPlayTurnsTheRadioOff() {
  OpenConnect o;
  o.begin();
  CHECK(o.running() && o.owns() && !o.joined());
  CHECK(o.searchWindow(kSearch, 100, kPlayScanMs, false) == kSearch);  // its own bounded search
  CHECK(o.end(100 + kSearch, false, false, false) == After::Off);
  CHECK(!o.running() && !o.owns());
  CHECK(!o.leftOffDue(200000, false, false));  // the radio is already off: nothing more to time
}

static void connectedAndNoPlayIsKeptUntilThePlayerIsLeft() {
  OpenConnect o;
  o.begin();
  CHECK(o.end(5000, true, false, false) == After::Keep);
  CHECK(o.owns());
  // The player stays open: never off by this rule (the link's 10-minute idle switch-off still applies).
  uint32_t now = 5000;
  for (; now < 5000 + 10 * OpenConnect::kLeftOffMs; now += 1000) CHECK(!o.leftOffDue(now, true, false));
  // Left: off kLeftOffMs later.
  const uint32_t left = now;
  CHECK(!o.leftOffDue(left, false, false));
  CHECK(!o.leftOffDue(left + OpenConnect::kLeftOffMs - 1, false, false));
  CHECK(o.leftOffDue(left + OpenConnect::kLeftOffMs, false, false));
}

static void aPlayerOpenedAgainStopsTheCount() {
  OpenConnect o;
  o.begin();
  o.end(0, true, false, false);
  CHECK(!o.leftOffDue(1000, false, false));
  CHECK(!o.leftOffDue(30000, false, false));
  CHECK(!o.leftOffDue(31000, true, false));  // Music left, Podcasts opened
  CHECK(!o.leftOffDue(32000, false, false));  // left again: counts afresh from here
  CHECK(!o.leftOffDue(32000 + OpenConnect::kLeftOffMs - 1, false, false));
  CHECK(o.leftOffDue(32000 + OpenConnect::kLeftOffMs, false, false));
}

static void aPlayOrAConnectTakesTheLinkOver() {
  OpenConnect o;
  o.begin();
  o.end(0, true, false, false);
  o.takenOver();
  for (uint32_t now = 0; now < 5 * OpenConnect::kLeftOffMs; now += 1000) CHECK(!o.leftOffDue(now, false, false));
  // Never while it runs or while something streams.
  OpenConnect r;
  r.begin();
  for (uint32_t now = 0; now < 3 * OpenConnect::kLeftOffMs; now += 1000) CHECK(!r.leftOffDue(now, false, false));
  r.end(3 * OpenConnect::kLeftOffMs, true, false, false);
  for (uint32_t now = 0; now < 3 * OpenConnect::kLeftOffMs; now += 1000) CHECK(!r.leftOffDue(now, false, true));
}

static void anotherAskWaitingKeepsTheRadioForIt() {
  // Connect pressed in the player's audio settings while the connect searched: the radio stays on for that Connect.
  OpenConnect o;
  o.begin();
  CHECK(o.end(kSearch, false, false, true) == After::Keep);
}

// The manager's search loop (lea_connect): runs while millis() - t0 < searchWindow(...), 200 ms per pass. A play may
// arrive at playAt (0: none); the buds are heard at foundAt (0: never). Returns when the search ended.
static uint32_t runSearch(OpenConnect& o, const uint32_t t0, const uint32_t scanMs, const uint32_t playAt,
                          const uint32_t foundAt, const bool otherConnected, bool& found) {
  found = false;
  uint32_t now = t0;
  for (;;) {
    if (playAt && now >= playAt) o.playJoins(now);  // manager.cpp scanWindow(): s_cmdStart seen while the connect runs
    if (now - t0 >= o.searchWindow(scanMs, t0, kPlayScanMs, otherConnected)) return now;
    if (foundAt && now >= foundAt) {
      found = true;
      return now;
    }
    now += 200;
  }
}

static void aPlayDuringTheSearchJoinsItAndGetsItsWholeSearchTime() {
  // Opened at 0, the connect starts at 1.5 s; play at 6 s; the earbuds are in their case (never heard).
  OpenConnect o;
  const uint32_t t0 = OpenConnect::kStartDelayMs;
  o.begin();
  bool found = false;
  const uint32_t playAt = 6000;
  const uint32_t end1 = runSearch(o, t0, kSearch, playAt, 0, false, found);
  CHECK(!found && o.joined());
  // Not the connect's own 20 s: the play's own 60 s, counted from the play (as its own search would have had).
  CHECK(end1 >= playAt + kPlayScanMs && end1 <= playAt + kPlayScanMs + 200);
  // The second try ("either bud", half the window) has its own window only: the play's time is used up.
  const uint32_t end2 = runSearch(o, end1, kSearch / 2, playAt, 0, false, found);
  CHECK(end2 - end1 >= kSearch / 2 && end2 - end1 <= kSearch / 2 + 200);
  CHECK(o.end(end2, false, true, false) == After::Play);
  // The play does not search again: it waited its own search time on this connect's search.
  CHECK(!o.playSearchesAgain(end2, kPlayScanMs));
  o.takenOver();
  CHECK(!o.owns());
}

static void aPlayDuringTheSearchStreamsWhatTheConnectFound() {
  OpenConnect o;
  o.begin();
  bool found = false;
  const uint32_t end = runSearch(o, 1500, kSearch, 3000, 4200, false, found);
  CHECK(found && end >= 4200 && end < 4400);  // the search ends when the buds are heard, play or not
  // ... the second bud: a bud is connected, so its search keeps its own window even with a play waiting
  CHECK(o.searchWindow(kSearch / 2, end, kPlayScanMs, true) == kSearch / 2);
  CHECK(o.end(9000, true, true, false) == After::Play);  // the play's handler streams from these connections
  CHECK(o.playSearchesAgain(9000, kPlayScanMs));  // (only asked when nothing is connected)
}

static void aPlayAfterTheSearchEndedSearchesItselfAsBefore() {
  // The play came while the connect was securing / setting up, then the link dropped: nothing is connected and the
  // play's own search has not run at all. It searches, as a play always did.
  OpenConnect o;
  o.begin();
  bool found = false;
  const uint32_t end = runSearch(o, 0, kSearch, 0, 800, false, found);
  CHECK(found && !o.joined());
  CHECK(o.end(end + 6000, false, true, false) == After::Play);
  CHECK(o.joined());
  CHECK(o.playSearchesAgain(end + 6000, kPlayScanMs));
  // A play that never met an open connect searches as before.
  OpenConnect fresh;
  CHECK(fresh.playSearchesAgain(123456, kPlayScanMs));
}

static void aPlayLateInTheSearchStillGetsItsWholeTime() {
  // Play at 19.9 s of the connect's 20 s search: the search goes on to 60 s after the play.
  OpenConnect o;
  o.begin();
  bool found = false;
  const uint32_t t0 = 0;
  const uint32_t playAt = kSearch - 100;
  const uint32_t end = runSearch(o, t0, kSearch, playAt, 0, false, found);
  CHECK(end >= playAt + kPlayScanMs && end <= playAt + kPlayScanMs + 200);
  CHECK(!o.playSearchesAgain(end, kPlayScanMs));
}

static void noPlayJoinsWhenNoConnectRuns() {
  OpenConnect o;
  o.playJoins(1000);
  CHECK(!o.joined());
  CHECK(o.searchWindow(kSearch, 0, kPlayScanMs, false) == kSearch);  // every other search keeps its own window
  o.begin();
  o.end(2000, true, false, false);
  o.playJoins(3000);  // after it ended: no join
  CHECK(!o.joined());
}

static void theClockMayWrap() {
  const uint32_t base = 0xFFFFFFFFu - 3000u;
  OpenConnect o;
  o.playerOpened(base);
  CHECK(!o.startDue(base + 1000, true));
  CHECK(o.startDue(base + OpenConnect::kStartDelayMs, true));  // wraps past 0
  o.begin();
  bool found = false;
  const uint32_t t0 = base + OpenConnect::kStartDelayMs;
  const uint32_t end = runSearch(o, t0, kSearch, t0 + 1000, 0, false, found);
  CHECK(end - (t0 + 1000) >= kPlayScanMs && end - (t0 + 1000) <= kPlayScanMs + 200);
  CHECK(!o.playSearchesAgain(end, kPlayScanMs));
  OpenConnect k;
  k.begin();
  k.end(base, true, false, false);
  CHECK(!k.leftOffDue(base, false, false));
  CHECK(!k.leftOffDue(base + OpenConnect::kLeftOffMs - 1, false, false));
  CHECK(k.leftOffDue(base + OpenConnect::kLeftOffMs, false, false));
  // The leave time is never stored as 0 (0 means "not counting"): a leave at millis() 0 counts too.
  OpenConnect z;
  z.begin();
  z.end(0, true, false, false);
  CHECK(!z.leftOffDue(0, false, false));
  CHECK(z.leftOffDue(OpenConnect::kLeftOffMs + 1, false, false));
}

static void resetForgetsEverything() {
  OpenConnect o;
  o.playerOpened(10);
  o.begin();
  o.playJoins(20);
  o.reset();
  CHECK(!o.running() && !o.owns() && !o.joined() && !o.asked());
}

int main() {
  itConnectsOnlyWhenEverythingAllows();
  itStartsAfterTheDelayOnlyIfAPlayerIsStillOpen();
  nothingFoundAndNoPlayTurnsTheRadioOff();
  connectedAndNoPlayIsKeptUntilThePlayerIsLeft();
  aPlayerOpenedAgainStopsTheCount();
  aPlayOrAConnectTakesTheLinkOver();
  anotherAskWaitingKeepsTheRadioForIt();
  aPlayDuringTheSearchJoinsItAndGetsItsWholeSearchTime();
  aPlayDuringTheSearchStreamsWhatTheConnectFound();
  aPlayAfterTheSearchEndedSearchesItselfAsBefore();
  aPlayLateInTheSearchStillGetsItsWholeTime();
  noPlayJoinsWhenNoConnectRuns();
  theClockMayWrap();
  resetForgetsEverything();
  printf("open_connect_test: %d passed, %d failed\n", g_checks - g_fail, g_fail);
  return g_fail ? 1 : 0;
}
