// Host tests for when the radio's reader task may do something besides reading the station (src/radio/RadioExtras.h),
// and for when the radio's idle Wi-Fi may be given back to the earbuds or used for logos ahead of time
// (src/radio/RadioHandoff.h wifiGivable(), aheadMayRun()).
// test/radio_handoff/run_host_tests.sh

#include <gtest/gtest.h>

#include "radio/RadioExtras.h"
#include "radio/RadioHandoff.h"

using radio::extras::Deadline;
using radio::extras::Now;
using radio::extras::Pace;
namespace extras = radio::extras;

namespace {

// A 128 kbit/s station: 16000 bytes a second.
constexpr uint32_t kRate = 16000;

Now playingWith(const uint32_t seconds, const uint32_t rate = kRate) {
  Now n;
  n.bufferedBytes = seconds * rate;
  n.bytesPerSecond = rate;
  n.playing = true;
  n.delivering = true;
  return n;
}

// 7a-13: the station is open and filling; the player has not started.
Now fillingWith(const uint32_t ms, const uint32_t rate = kRate) {
  Now n;
  n.bufferedBytes = static_cast<uint32_t>(static_cast<uint64_t>(ms) * rate / 1000);
  n.bytesPerSecond = rate;
  n.filling = true;
  n.delivering = true;
  return n;
}

Now playingWithMs(const uint32_t ms, const uint32_t rate = kRate) {
  Now n = fillingWith(ms, rate);
  n.filling = false;
  n.playing = true;
  return n;
}

}  // namespace

// The longest round is a small part of what must be buffered before it starts: the buffer cannot run out under it.
TEST(RadioExtras, ARoundCannotEmptyTheBuffer) {
  EXPECT_GE(extras::kComfortMs, 3 * extras::kRoundMs);
  EXPECT_GT(extras::kLogoFloorMs, extras::kRoundMs);
  EXPECT_LT(extras::kLogoFloorMs, extras::kComfortMs);  // a logo's slices go on a while after they began
}

TEST(RadioExtras, BufferedSoundFollowsTheRate) {
  EXPECT_EQ(extras::bufferedMs(16000, 16000), 1000u);
  EXPECT_EQ(extras::bufferedMs(320000, 16000), 20000u);
  EXPECT_EQ(extras::bufferedMs(1024 * 1024, 40000), 26214u);  // a full ring at 320 kbit/s
  EXPECT_EQ(extras::bufferedMs(5000, 0), 0u);                 // no rate known: nothing counts as buffered
}

// 7a-9: the BBC's details were asked for 2 s after the sound began, with 10 s buffered.
TEST(RadioExtras, NothingStartsUntilTheSoundPlaysWithEightSecondsInHand) {
  EXPECT_FALSE(extras::roundMayStart(playingWith(3)));
  EXPECT_FALSE(extras::roundMayStart(playingWith(7)));
  EXPECT_TRUE(extras::roundMayStart(playingWith(8)));
  EXPECT_TRUE(extras::roundMayStart(playingWith(10)));
  EXPECT_TRUE(extras::roundMayStart(playingWith(20)));
  EXPECT_TRUE(extras::roundMayStart(playingWith(45)));
  Now n = playingWith(45);
  n.playing = false;  // connecting, filling, paused: the player is not on the stream
  EXPECT_FALSE(extras::roundMayStart(n));
  n = playingWith(45);
  n.bytesPerSecond = 0;
  EXPECT_FALSE(extras::roundMayStart(n));
}

// The edge: 8 s buffered allows an extra, 7.9 s does not.
TEST(RadioExtras, EightSecondsAllowsAnExtraAndSevenPointNineDoesNot) {
  Now n = playingWith(8);
  EXPECT_TRUE(extras::roundMayStart(n));
  n.bufferedBytes = 7900 * (kRate / 1000);  // 7.9 s
  EXPECT_EQ(extras::bufferedMs(n.bufferedBytes, n.bytesPerSecond), 7900u);
  EXPECT_FALSE(extras::roundMayStart(n));
}

// 7a-20: the song details as 7a-9 asked for them: 2 s after the player starts, a piece due or not, with more than a
// round's time in hand. (7a-11's bar was never met on the BBC's stations in pieces: "a piece due in 100%".)
TEST(RadioExtras, SongDetailsGoAFewSecondsAfterThePlayerStartsPieceDueOrNot) {
  Now n = playingWith(10);
  n.pieceDue = true;  // the BBC's 6.4 s pieces arrive at playing speed: one is always due
  n.playingForMs = 1999;
  EXPECT_FALSE(extras::detailsMayStart(n));
  n.playingForMs = 2000;
  EXPECT_TRUE(extras::detailsMayStart(n));
  EXPECT_FALSE(extras::roundMayStart(n));  // the old bar: never met
  n = playingWith(3);  // under kRoundMs + 1 s in hand
  n.playingForMs = 60000;
  EXPECT_FALSE(extras::detailsMayStart(n));
  n = playingWith(4);
  n.playingForMs = 60000;
  EXPECT_TRUE(extras::detailsMayStart(n));
  n.playing = false;  // paused, filling
  EXPECT_FALSE(extras::detailsMayStart(n));
}

// A station in pieces: its next piece comes first.
TEST(RadioExtras, AStationInPiecesReadsItsNextPieceFirst) {
  const uint32_t hold = 45 * kRate;
  EXPECT_TRUE(extras::pieceDue(true, 30 * kRate, hold, false));    // a piece is being read
  EXPECT_TRUE(extras::pieceDue(false, 30 * kRate, hold, true));    // the list is due to be asked again
  EXPECT_FALSE(extras::pieceDue(false, 30 * kRate, hold, false));  // between two looks at the list
  EXPECT_FALSE(extras::pieceDue(false, hold, hold, true));         // enough held: nothing is asked for
  Now n = playingWith(30);
  n.pieceDue = extras::pieceDue(false, n.bufferedBytes, hold, true);
  EXPECT_FALSE(extras::roundMayStart(n));
  n.pieceDue = extras::pieceDue(false, n.bufferedBytes, hold, false);
  EXPECT_TRUE(extras::roundMayStart(n));
}

TEST(RadioExtras, ALogosSlicesStopWhenTheBufferRunsLow) {
  EXPECT_TRUE(extras::logoMayGoOn(playingWith(20)));
  EXPECT_TRUE(extras::logoMayGoOn(playingWith(5)));
  EXPECT_FALSE(extras::logoMayGoOn(playingWith(4)));
  Now n = playingWith(30);
  n.pieceDue = true;  // the slices go on beside the station's pieces
  EXPECT_TRUE(extras::logoMayGoOn(n));
  n.playing = false;
  EXPECT_FALSE(extras::logoMayGoOn(n));
}

// 7a-9: logos of 380399 and 202965 bytes.
TEST(RadioExtras, ALogoOver150KBIsNotFetched) {
  EXPECT_TRUE(extras::logoTooBig(380399, 0));  // said in its head: its body is not read
  EXPECT_TRUE(extras::logoTooBig(202965, 0));
  EXPECT_FALSE(extras::logoTooBig(150 * 1024, 0));
  EXPECT_FALSE(extras::logoTooBig(-1, 150 * 1024));  // no length said: read until it passes the limit
  EXPECT_TRUE(extras::logoTooBig(-1, 150 * 1024 + 1));
  EXPECT_FALSE(extras::logoTooBig(18000, 18000));
}

TEST(RadioExtras, ADeadlineCutsARoundAndMayWrap) {
  Deadline d;
  EXPECT_FALSE(d.passed(5000));
  EXPECT_EQ(d.left(5000, 6000), 6000u);  // none set: the caller's own limit
  d.start(1000, extras::kRoundMs);
  EXPECT_FALSE(d.passed(3499));
  EXPECT_TRUE(d.passed(3500));
  EXPECT_EQ(d.left(1000, 9000), 2500u);  // a handshake's 9 s cut to the round's time
  EXPECT_EQ(d.left(3000, 9000), 500u);
  EXPECT_EQ(d.left(3000, 100), 100u);
  EXPECT_EQ(d.left(4000, 9000), 0u);
  d.clear();
  EXPECT_FALSE(d.passed(4000));
  d.start(0xFFFFFC00u, extras::kRoundMs);  // the clock wraps under it (ends at 0x5C4)
  EXPECT_FALSE(d.passed(0xFFFFFF00u));
  EXPECT_FALSE(d.passed(0x00000100u));
  EXPECT_TRUE(d.passed(0x00000600u));
  EXPECT_EQ(d.left(0x00000100u, 9000), 0x5C4u - 0x100u);
}

// 7a-13: while the station fills, the logo's round starts at once, whatever is buffered: nothing plays yet.
TEST(RadioExtras, ALogoIsAskedForWhileTheStationFills) {
  EXPECT_TRUE(extras::logoFillMayStart(fillingWith(0)));
  EXPECT_TRUE(extras::logoFillMayStart(fillingWith(1200)));
  EXPECT_TRUE(extras::logoFillMayStart(fillingWith(9900)));
  Now n = fillingWith(3000);
  n.delivering = false;  // a station in pieces between two pieces: its next piece is opened first
  EXPECT_FALSE(extras::logoFillMayStart(n));
  n = fillingWith(3000);
  n.filling = false;  // paused before the start
  EXPECT_FALSE(extras::logoFillMayStart(n));
  EXPECT_FALSE(extras::logoFillMayStart(playingWith(20)));  // the sound plays: the rules below
  // Song details are not asked for while the station fills.
  EXPECT_FALSE(extras::roundMayStart(fillingWith(20000)));
}

// 7a-13: a logo's body read while the station fills goes on whatever is buffered; once the sound plays, the floor.
TEST(RadioExtras, ALogosSlicesGoOnWhileTheStationFills) {
  EXPECT_TRUE(extras::logoMayGoOn(fillingWith(0)));
  EXPECT_TRUE(extras::logoMayGoOn(fillingWith(800)));
  EXPECT_FALSE(extras::logoMayGoOn(playingWithMs(4900)));
  EXPECT_TRUE(extras::logoMayGoOn(playingWithMs(5000)));
  Now n = fillingWith(9000);
  n.filling = false;  // paused
  EXPECT_FALSE(extras::logoMayGoOn(n));
}

// The filling allowance covers the longest handshake measured beside the earbuds (2.7 s, i.iheart.com in 7a-12) with
// room for the connect and the answer's head.
TEST(RadioExtras, TheFillingRoundCoversASlowHandshake) {
  EXPECT_EQ(extras::kLogoFillRoundMs, 6000u);
  EXPECT_GE(extras::kLogoFillRoundMs, 2 * 2700u);
}

// 7a-13: while the sound plays, a logo's round may take what the buffer can spare: 4 s left at its end, 6 s at most,
// none under 2.5 s.
TEST(RadioExtras, ALogosRoundWhilePlayingTakesWhatTheBufferCanSpare) {
  EXPECT_EQ(extras::logoRoundMs(playingWithMs(8000)), 4000u);
  EXPECT_EQ(extras::logoRoundMs(playingWithMs(9400)), 5400u);
  EXPECT_EQ(extras::logoRoundMs(playingWithMs(10000)), 6000u);
  EXPECT_EQ(extras::logoRoundMs(playingWithMs(30000)), 6000u);
  EXPECT_EQ(extras::logoRoundMs(playingWithMs(6500)), 2500u);  // the edge: 2.5 s is a round
  EXPECT_EQ(extras::logoRoundMs(playingWithMs(6499)), 0u);     // under it: none
  EXPECT_EQ(extras::logoRoundMs(playingWithMs(3000)), 0u);
  Now n = playingWithMs(20000);
  n.bytesPerSecond = 0;  // no rate known: nothing counts as buffered
  EXPECT_EQ(extras::logoRoundMs(n), 0u);
  // Wherever a round may start at all (8 s and up), a logo's round has its 2.5 s at least, and leaves 4 s.
  for (uint32_t ms = 0; ms <= 60000; ms += 100) {
    const Now p = playingWithMs(ms);
    const uint32_t round = extras::logoRoundMs(p);
    if (extras::roundMayStart(p)) EXPECT_GE(round, extras::kRoundMs);
    if (round > 0) {
      EXPECT_GE(round, extras::kRoundMs);
      EXPECT_LE(round, extras::kLogoRoundMaxMs);
      EXPECT_GE(extras::bufferedMs(p.bufferedBytes, p.bytesPerSecond) - round, extras::kLogoSpareMs);
    }
  }
}

// 7a-13: a failed logo is asked for again 15 s later (it was a minute), at most kLogoTries times per station.
TEST(RadioExtras, AFailedLogoIsAskedAgainAfterFifteenSeconds) {
  EXPECT_EQ(extras::kLogoAfterFailMs, 15000u);
  EXPECT_EQ(extras::kLogoTries, 3);
  Pace p(0, extras::kLogoAfterFailMs);
  p.reset(1000);
  EXPECT_TRUE(p.due(1000));
  p.failed(2000);
  EXPECT_FALSE(p.due(16999));
  EXPECT_TRUE(p.due(17000));
  // Cut short by the sound's start: not counted, asked again 15 s later.
  p.later(20000);
  EXPECT_EQ(p.fails, 1);
  EXPECT_FALSE(p.due(34999));
  EXPECT_TRUE(p.due(35000));
}

// 7a-13: a logo fetched ahead of time gets less time than one while its station fills: the earbuds may ask for the
// radio's idle Wi-Fi meanwhile and wait about 5 s for it.
TEST(RadioExtras, ALogoAheadOfTimeLeavesTheEarbudsTheirTime) {
  EXPECT_LT(extras::kAheadRoundMs, 5000u);
  EXPECT_GE(extras::kAheadRoundMs, 2700u + 1000u);
}

// Song details: every 20 s while they answer, a minute after they do not; back to 20 s after the next answer.
TEST(RadioExtras, DetailsBackOffAfterAFailure) {
  Pace p(extras::kDetailsEveryMs, extras::kDetailsAfterFailMs);
  p.reset(1000);
  EXPECT_TRUE(p.due(1000));
  p.answered(1000);
  EXPECT_FALSE(p.due(20999));
  EXPECT_TRUE(p.due(21000));
  p.failed(21000);
  EXPECT_EQ(p.fails, 1);
  EXPECT_FALSE(p.due(80999));
  EXPECT_TRUE(p.due(81000));
  p.failed(81000);
  EXPECT_EQ(p.fails, 2);
  EXPECT_TRUE(p.due(141000));
  p.answered(141000);
  EXPECT_EQ(p.fails, 0);
  EXPECT_FALSE(p.due(160999));
  EXPECT_TRUE(p.due(161000));
  // Cut short for a change of station or the directory: not counted, asked again at once.
  p.again(150000);
  EXPECT_TRUE(p.due(150000));
  EXPECT_EQ(p.fails, 0);
  // A new station asks at the first chance.
  p.failed(170000);
  p.reset(171000);
  EXPECT_TRUE(p.due(171000));
  EXPECT_EQ(p.fails, 0);
}

// 7a-11: the radio's Wi-Fi is given back for an earbud stream that would be refused for memory only when it is the
// radio's own, on, no station is wanted (Off), and no network session is running beside it.
TEST(RadioExtras, OnlyTheRadiosIdleWifiIsGivenBack) {
  using radio::handoff::Stage;
  using radio::handoff::wifiGivable;
  EXPECT_TRUE(wifiGivable(true, true, Stage::Off, false));
  EXPECT_FALSE(wifiGivable(false, true, Stage::Off, false));  // another part of the firmware's Wi-Fi
  EXPECT_FALSE(wifiGivable(true, false, Stage::Off, false));  // off already
  EXPECT_FALSE(wifiGivable(true, true, Stage::Off, true));    // a download, sync or the web server beside it
  for (const Stage s : {Stage::Join, Stage::Logo, Stage::Open, Stage::Stream, Stage::Wait}) {
    EXPECT_FALSE(wifiGivable(true, true, s, false));  // a station is wanted
  }
}

// 7a-13: logos ahead of time only on the radio's own idle Wi-Fi, once nothing has been asked of it for 3 s, and when
// the card may be written.
TEST(RadioExtras, LogosAheadOnlyWhileTheRadioIsIdle) {
  using radio::handoff::aheadMayRun;
  using radio::handoff::kAheadQuietMs;
  using radio::handoff::Stage;
  EXPECT_EQ(kAheadQuietMs, 3000u);
  EXPECT_TRUE(aheadMayRun(true, true, Stage::Off, false, 3000, true));
  EXPECT_TRUE(aheadMayRun(true, true, Stage::Off, false, 90000, true));
  EXPECT_FALSE(aheadMayRun(true, true, Stage::Off, false, 2999, true));   // a station changed a moment ago
  EXPECT_FALSE(aheadMayRun(true, true, Stage::Off, false, 3000, false));  // a song from the card is short of sound
  EXPECT_FALSE(aheadMayRun(false, true, Stage::Off, false, 3000, true));  // another part of the firmware's Wi-Fi
  EXPECT_FALSE(aheadMayRun(true, false, Stage::Off, false, 3000, true));  // not joined
  EXPECT_FALSE(aheadMayRun(true, true, Stage::Off, true, 3000, true));    // a network session beside it
  for (const Stage s : {Stage::Join, Stage::Logo, Stage::Open, Stage::Stream, Stage::Wait}) {
    EXPECT_FALSE(aheadMayRun(true, true, s, false, 90000, true));  // a station is wanted, or plays
  }
}

// 7a-13b: a logo alone starts its round at 6.5 s buffered; the song details still wait for kComfortMs.
TEST(RadioExtras, ALogoRoundStartsBelowTheDetailsBar) {
  extras::Now n;
  n.playing = true;
  n.bytesPerSecond = 16000;
  n.bufferedBytes = 7000 * 16;  // 7.0 s: a station that arrives at playing speed
  EXPECT_FALSE(extras::roundMayStart(n));
  EXPECT_TRUE(extras::logoRoundMayStart(n));
  EXPECT_EQ(extras::logoRoundMs(n), 3000u);
  n.bufferedBytes = 6400 * 16;  // 6.4 s: under a round's worth to spare
  EXPECT_FALSE(extras::logoRoundMayStart(n));
  n.bufferedBytes = 7000 * 16;
  n.pieceDue = true;
  EXPECT_FALSE(extras::logoRoundMayStart(n));
  n.pieceDue = false;
  n.playing = false;
  EXPECT_FALSE(extras::logoRoundMayStart(n));
}

// 7a-13b: Wikimedia thumbnails are asked for at a standard width; nothing else is touched.
TEST(RadioExtras, WikimediaThumbnailsGetAStandardWidth) {
  char out[1025];
  ASSERT_TRUE(extras::wikimediaThumb(
      "https://upload.wikimedia.org/wikipedia/fr/thumb/d/d5/FIP_logo_2005.svg/1024px-FIP_logo_2005.svg.png", out,
      sizeof(out)));
  EXPECT_STREQ(out, "https://upload.wikimedia.org/wikipedia/fr/thumb/d/d5/FIP_logo_2005.svg/250px-FIP_logo_2005.svg.png");
  ASSERT_TRUE(extras::wikimediaThumb(
      "https://upload.wikimedia.org/wikipedia/commons/thumb/d/dd/KEXP_logo_%28black_on_orange%29.svg/"
      "1890px-KEXP_logo_%28black_on_orange%29.svg.png",
      out, sizeof(out)));
  EXPECT_STREQ(out, "https://upload.wikimedia.org/wikipedia/commons/thumb/d/dd/KEXP_logo_%28black_on_orange%29.svg/"
                    "250px-KEXP_logo_%28black_on_orange%29.svg.png");
  // Not a thumbnail, another host, no width, or no room: left alone.
  EXPECT_FALSE(extras::wikimediaThumb("https://upload.wikimedia.org/wikipedia/commons/d/dd/Logo.png", out, sizeof(out)));
  EXPECT_FALSE(extras::wikimediaThumb("https://example.org/thumb/a/1024px-Logo.png", out, sizeof(out)));
  EXPECT_FALSE(extras::wikimediaThumb("https://upload.wikimedia.org/wikipedia/commons/thumb/d/dd/L.svg/L.svg.png", out,
                                      sizeof(out)));
  EXPECT_FALSE(extras::wikimediaThumb("upload.wikimedia.org/thumb/1024px-L.png", out, sizeof(out)));
  char small[40];
  EXPECT_FALSE(extras::wikimediaThumb(
      "https://upload.wikimedia.org/wikipedia/fr/thumb/d/d5/FIP_logo_2005.svg/1024px-FIP_logo_2005.svg.png", small,
      sizeof(small)));
}
