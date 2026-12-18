// Host tests for the pure parts of a download's fast mode and its time left (src/radio/DownloadRules.h, 7a-18): which
// settings a connection gets, what a download does when Bluetooth goes off or a play is asked for, when the row that
// turns Bluetooth off is shown, the speed measured over the last seconds and the words for the time left.
// test/radio_handoff/run_host_tests.sh

#include <gtest/gtest.h>

#include <cstdint>
#include <string>

#include "radio/DownloadRules.h"

namespace dl = radio::dl;

namespace {
// The English formats (lib/I18n/translations/english.yaml).
std::string words(const uint32_t seconds) {
  char out[64];
  dl::leftText(dl::leftOf(seconds), "About %d min left", "About %d h left", "About %d h %d min left", out, sizeof(out));
  return out;
}
}  // namespace

// Bluetooth's controller on (the earbuds, or the page turner), or the earbud link starting: beside Bluetooth.
TEST(DownloadRules, TheModeFollowsBluetooth) {
  EXPECT_EQ(dl::modeFor(false, false), dl::Mode::Fast);
  EXPECT_EQ(dl::modeFor(true, false), dl::Mode::BesideBluetooth);
  EXPECT_EQ(dl::modeFor(false, true), dl::Mode::BesideBluetooth);  // the link claimed before the controller is up
  EXPECT_EQ(dl::modeFor(true, true), dl::Mode::BesideBluetooth);
  EXPECT_STREQ(dl::modeName(dl::Mode::Fast), "fast");
}

// The row tapped: Bluetooth goes off, the connection opened beside it closes at its next piece and the rest comes
// fast, from the part. A play asked for during a fast download: play wins, it stops at the next piece (its part kept),
// Bluetooth comes up, and the next try is beside it.
TEST(DownloadRules, TheRowTurnsItFastAndAPlayWins) {
  EXPECT_EQ(dl::atPiece(dl::Mode::BesideBluetooth, dl::Mode::BesideBluetooth, false), dl::Step::GoOn);
  EXPECT_EQ(dl::atPiece(dl::Mode::BesideBluetooth, dl::modeFor(false, false), false), dl::Step::Reopen);
  EXPECT_EQ(dl::atPiece(dl::Mode::Fast, dl::Mode::Fast, false), dl::Step::GoOn);
  // A play: the caller's stop comes first (the queue waits for the audio), whatever Bluetooth does meanwhile.
  EXPECT_EQ(dl::atPiece(dl::Mode::Fast, dl::Mode::Fast, true), dl::Step::Stop);
  EXPECT_EQ(dl::atPiece(dl::Mode::Fast, dl::modeFor(false, true), true), dl::Step::Stop);
  // Bluetooth up before the caller says stop: the connection is not kept on the wide window.
  EXPECT_EQ(dl::atPiece(dl::Mode::Fast, dl::modeFor(false, true), false), dl::Step::Reopen);
  // When the audio pauses and the queue goes on, Bluetooth is on: the slow settings.
  EXPECT_EQ(dl::modeFor(true, true), dl::Mode::BesideBluetooth);
}

TEST(DownloadRules, TheFasterRow) {
  EXPECT_TRUE(dl::fasterRowShown(true, false, true));
  EXPECT_FALSE(dl::fasterRowShown(false, false, true));  // Bluetooth off: fast already, nothing to offer
  EXPECT_FALSE(dl::fasterRowShown(true, true, true));    // audio plays: Bluetooth is playing it
  EXPECT_FALSE(dl::fasterRowShown(true, false, false));  // no download running or queued on the page
}

// Nothing is said until 10 s of data: the first seconds (the handshake, the server's slow start) say little.
TEST(DownloadRules, TheSpeedIsKnownAfterTenSeconds) {
  dl::RateMeter m;
  EXPECT_FALSE(m.running());
  EXPECT_FALSE(m.known(0));
  m.restart(1000);
  for (uint32_t t = 1000; t <= 10500; t += 500) {
    m.add(15000, t);  // 30 KB/s
    EXPECT_EQ(m.known(t), t >= 11000);
  }
  m.add(15000, 11000);
  EXPECT_TRUE(m.known(11000));
  EXPECT_NEAR(static_cast<double>(m.bytesPerSecond(11000)), 30000.0, 1600.0);
  EXPECT_EQ(dl::secondsLeft(0, 0), dl::kUnknown);
  EXPECT_EQ(dl::secondsLeft(36000000, 30000), 1200u);  // 36 MB at 30 KB/s: 20 min
}

// Bluetooth off: the speed jumps, and the measure (started again by its caller) says so; without a restart the old
// seconds leave the window within 20 s.
TEST(DownloadRules, ASpeedChangeShowsWithinTheWindow) {
  dl::RateMeter m;
  m.restart(0);
  uint32_t t = 0;
  for (; t < 30000; t += 1000) m.add(30000, t + 1000);
  t += 1000;
  EXPECT_NEAR(static_cast<double>(m.bytesPerSecond(t - 1000)), 30000.0, 2000.0);
  for (uint32_t k = 0; k < 25; k++, t += 1000) m.add(370000, t);
  EXPECT_NEAR(static_cast<double>(m.bytesPerSecond(t - 1000)), 370000.0, 20000.0);
  m.restart(t);
  EXPECT_FALSE(m.known(t + 9999));
  EXPECT_TRUE(m.known(t + 10000));
  m.stop();
  EXPECT_FALSE(m.running());
  EXPECT_FALSE(m.known(t + 20000));
}

TEST(DownloadRules, TheTimeLeftAsAPersonSaysIt) {
  EXPECT_EQ(words(dl::kUnknown), "");
  EXPECT_EQ(words(5), "About 1 min left");
  EXPECT_EQ(words(89), "About 1 min left");
  EXPECT_EQ(words(7 * 60 + 10), "About 7 min left");
  EXPECT_EQ(words(20 * 60), "About 20 min left");
  EXPECT_EQ(words(22 * 60), "About 20 min left");  // to 5 minutes under the hour
  EXPECT_EQ(words(23 * 60), "About 25 min left");
  EXPECT_EQ(words(57 * 60), "About 55 min left");
  EXPECT_EQ(words(59 * 60), "About 1 h left");
  EXPECT_EQ(words(83 * 60), "About 1 h 20 min left");  // to 10 minutes under 3 hours
  EXPECT_EQ(words(2 * 3600 + 58 * 60), "About 3 h left");
  EXPECT_EQ(words(4 * 3600 + 10 * 60), "About 4 h left");
  EXPECT_EQ(words(4 * 3600 + 40 * 60), "About 5 h left");
  EXPECT_EQ(words(500 * 3600), "About 99 h left");
  // A 600 MB book at 30 KB/s beside the earbuds, and at 377 KB/s with Bluetooth off.
  EXPECT_EQ(words(dl::secondsLeft(600ull << 20, 30 * 1024)), "About 6 h left");  // 5 h 41 min
  EXPECT_EQ(words(dl::secondsLeft(600ull << 20, 377 * 1024)), "About 25 min left");
}

// --- 7a-19: earbuds before a download --------------------------------------------------------------------------------

TEST(EarbudsGate, SettlingIsTheLinkStartingOrSearching) {
  EXPECT_FALSE(dl::earbudsSettling(false, false, false));
  EXPECT_FALSE(dl::earbudsSettling(false, true, false));  // the page turner's controller: not the link
  EXPECT_TRUE(dl::earbudsSettling(true, false, false));   // claimed, controller not up yet
  EXPECT_TRUE(dl::earbudsSettling(true, true, true));     // looking for the earbuds, or connecting them
  EXPECT_FALSE(dl::earbudsSettling(true, true, false));   // up and idle (connected, or nothing to do)
}

// rc3 (the owner's take-turns design, apps/podcasts/EarbudTurn.h): the feed job waits on the gate through the search;
// 5 s after the Update tap the search is stopped (leaudio::off(), as Download faster does: 7a19c.log 208.962 asked,
// 209.065 radio off). The gate lets the job go a second after the link lets go of the radio, as "settled" (Calm), and
// the job's connection is fast: it does not sit out kSettleMaxMs.
TEST(EarbudsGate, TheSearchStoppedForAnUpdateLetsTheJobGoFast) {
  dl::EarbudsGate g;
  // The player opened: the radio starts (claimed, controller not up), then searches.
  EXPECT_TRUE(g.update(0, dl::earbudsSettling(true, false, false), true));
  EXPECT_TRUE(g.update(900, dl::earbudsSettling(true, true, true), true));
  // Update at 2.2 s; the feed job waits. off() at 7.2 s: the search ends, the stack and the controller stop.
  EXPECT_TRUE(g.update(7200, dl::earbudsSettling(true, true, true), true));
  EXPECT_TRUE(g.update(7270, dl::earbudsSettling(true, true, false), true));    // the search ended, claim held
  EXPECT_TRUE(g.update(7290, dl::earbudsSettling(true, false, false), true));   // controller down, claim held
  EXPECT_TRUE(g.update(7305, dl::earbudsSettling(false, false, false), false)); // radio off: calm from here
  EXPECT_TRUE(g.update(8200, dl::earbudsSettling(false, false, false), false));
  EXPECT_FALSE(g.update(8305, dl::earbudsSettling(false, false, false), false));
  EXPECT_EQ(g.ended(), dl::EarbudsGate::End::Calm);  // "the earbud link settled"
  EXPECT_EQ(dl::modeFor(false, false), dl::Mode::Fast);
  EXPECT_LT(8305u - 0u, dl::EarbudsGate::kSettleMaxMs);
  EXPECT_FALSE(g.update(9000, dl::earbudsSettling(false, false, false), false));  // and stays open
}

// 7a-18b's slow start: Audiobooks opened, the link searched 30 s and found nothing, the radio went off. The download
// waits through the search and goes on fast a second after the radio is off.
TEST(EarbudsGate, ASearchThatFindsNothingThenFast) {
  dl::EarbudsGate g;
  EXPECT_FALSE(g.update(0, false, false));
  EXPECT_TRUE(g.update(100, true, true));  // the radio starts
  EXPECT_TRUE(g.update(1500, true, true));  // searching
  EXPECT_TRUE(g.update(30100, true, true));
  EXPECT_TRUE(g.update(30200, false, false));  // the radio went off: calm for a second first
  EXPECT_TRUE(g.update(31100, false, false));
  EXPECT_FALSE(g.update(31200, false, false));
  EXPECT_EQ(g.ended(), dl::EarbudsGate::End::Calm);
  EXPECT_EQ(g.ended(), dl::EarbudsGate::End::None);  // said once
  EXPECT_EQ(g.sinceMs(), 100u);
}

// The earbuds found at once: the wait is the search's few seconds; a blink between the radio's start and the search's
// (the controller up, the search not begun) does not end it.
TEST(EarbudsGate, EarbudsFoundSoon) {
  dl::EarbudsGate g;
  EXPECT_TRUE(g.update(0, true, true));
  EXPECT_TRUE(g.update(800, false, true));  // the blink
  EXPECT_TRUE(g.update(900, true, true));
  EXPECT_TRUE(g.update(4000, false, true));  // connected
  EXPECT_FALSE(g.update(5000, false, true));
  EXPECT_EQ(g.ended(), dl::EarbudsGate::End::Calm);
}

// A1: a fast download steps aside for the earbuds' radio. Until the link takes the radio (a few ms after the memory is
// given) the downloads wait; then the link's own state says.
TEST(EarbudsGate, ADownloadStepsAsideForTheRadio) {
  dl::EarbudsGate g;
  g.steppedAside(1000);
  EXPECT_TRUE(g.waiting());
  EXPECT_TRUE(g.update(1020, false, false));  // not claimed yet
  EXPECT_TRUE(g.update(1060, true, true));    // claimed: starting
  EXPECT_TRUE(g.update(2000, true, true));    // searching
  EXPECT_TRUE(g.update(6000, false, true));   // connected
  EXPECT_FALSE(g.update(7000, false, true));
  EXPECT_EQ(g.ended(), dl::EarbudsGate::End::Calm);
  // The start refused after all (still short of memory): never claimed, free after kClaimMs.
  g.steppedAside(10000);
  EXPECT_TRUE(g.update(12000, false, false));
  EXPECT_FALSE(g.update(13000, false, false));
  EXPECT_EQ(g.ended(), dl::EarbudsGate::End::NotClaimed);
}

// Bounded: a link that keeps searching (a lost bud looked for again and again) holds the downloads 45 s at most, and
// not again until it has been calm once.
TEST(EarbudsGate, NeverLongerThanTheBound) {
  dl::EarbudsGate g;
  EXPECT_TRUE(g.update(0, true, true));
  EXPECT_TRUE(g.update(44000, true, true));
  EXPECT_FALSE(g.update(45000, true, true));
  EXPECT_EQ(g.ended(), dl::EarbudsGate::End::TooLong);
  EXPECT_FALSE(g.update(60000, true, true));
  EXPECT_FALSE(g.update(61000, false, true));  // calm once
  EXPECT_TRUE(g.update(70000, true, true));    // a new search: a new wait
}
