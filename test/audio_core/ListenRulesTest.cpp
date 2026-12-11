// The Audiobooks / Podcasts players' pure rules and the screen sleep's redraw logic (src/audio/ListenRules.h).
#include <gtest/gtest.h>

#include <cstring>

#include "audio/ListenRules.h"

using namespace audio::rules;

TEST(Speed, StepsThroughTheButtonAndWraps) {
  EXPECT_EQ(nextSpeed(100), 120);
  EXPECT_EQ(nextSpeed(120), 150);
  EXPECT_EQ(nextSpeed(150), 175);
  EXPECT_EQ(nextSpeed(175), 200);
  EXPECT_EQ(nextSpeed(200), 80);
  EXPECT_EQ(nextSpeed(80), 100);
  EXPECT_EQ(nextSpeed(130), 150);  // between steps: the next larger one
  EXPECT_EQ(nextSpeed(300), 80);   // above every step
  EXPECT_EQ(nextSpeed(50), 80);
}

TEST(Speed, NearestStepAndLabels) {
  EXPECT_EQ(speedIndex(100), 1);
  EXPECT_EQ(speedIndex(175), 4);
  EXPECT_EQ(speedIndex(170), 4);
  EXPECT_EQ(speedIndex(300), 5);
  char b[16];
  speedLabel(100, b, sizeof(b));
  EXPECT_STREQ(b, "1.0\xC3\x97");
  speedLabel(175, b, sizeof(b));
  EXPECT_STREQ(b, "1.75\xC3\x97");
  speedLabel(80, b, sizeof(b));
  EXPECT_STREQ(b, "0.8\xC3\x97");
  speedLabel(200, b, sizeof(b));
  EXPECT_STREQ(b, "2.0\xC3\x97");
  EXPECT_EQ(validSpeed(0), 100);
  EXPECT_EQ(validSpeed(1000), 100);
  EXPECT_EQ(validSpeed(150), 150);
}

TEST(Scrub, StepsGrowAsOneDragTurnsOn) {
  EXPECT_EQ(scrubStepSizeMs(1), 30000u);
  EXPECT_EQ(scrubStepSizeMs(6), 30000u);
  EXPECT_EQ(scrubStepSizeMs(7), 60000u);
  EXPECT_EQ(scrubStepSizeMs(13), 120000u);
  EXPECT_EQ(scrubStepSizeMs(25), 300000u);
  EXPECT_EQ(scrubOffsetMs(4), 120000);        // a nudge: 2 minutes
  EXPECT_EQ(scrubOffsetMs(12), 9 * 60000);    // one turn: 9 minutes
  EXPECT_EQ(scrubOffsetMs(24), 33 * 60000);   // two turns: 33 minutes
  EXPECT_EQ(scrubOffsetMs(36), 93 * 60000);   // then an hour a turn
  EXPECT_EQ(scrubOffsetMs(-12), -9 * 60000);  // the same backwards
  EXPECT_EQ(scrubOffsetMs(0), 0);
}

TEST(Scrub, ATenHourBookIsCrossedInAFewTurnsAndStaysInside) {
  const uint32_t tenHours = 10u * 3600u * 1000u;
  // From the start, about ten turns reach the end; it lands a second before it, never past.
  EXPECT_EQ(scrubLanding(0, 200, tenHours), tenHours - 1000);
  EXPECT_EQ(scrubLanding(60000, -10, tenHours), 0u);
  EXPECT_EQ(scrubLanding(3600000, 2, tenHours), 3660000u);
  EXPECT_EQ(scrubLanding(0, 3, 500), 0u);
}

TEST(Jump, PodcastBackFifteenForwardThirty) {
  EXPECT_EQ(jumpLanding(60000, -15, 600000), 45000u);
  EXPECT_EQ(jumpLanding(60000, 30, 600000), 90000u);
  EXPECT_EQ(jumpLanding(10000, -15, 600000), 0u);
  EXPECT_EQ(jumpLanding(590000, 30, 600000), 599000u);
  EXPECT_EQ(jumpLanding(10000, 30, 0), 40000u);  // length unknown: not clamped at the end
}

TEST(ChapterProgress, BarAndTimesAreForTheChapter) {
  // Chapter 7 starts 2 h into the book and lasts 30:45; 12:40 into it.
  const uint32_t start = 2u * 3600000u;
  const ChapterProgress p = chapterProgress(start + 760000, start, 1845000);
  EXPECT_EQ(p.inChapterMs, 760000u);
  EXPECT_EQ(p.leftMs, 1085000u);  // -18:05
  EXPECT_EQ(p.permille, 411);
  const ChapterProgress before = chapterProgress(start - 5000, start, 1845000);
  EXPECT_EQ(before.inChapterMs, 0u);
  EXPECT_EQ(before.permille, 0);
  const ChapterProgress after = chapterProgress(start + 2000000, start, 1845000);
  EXPECT_EQ(after.inChapterMs, 1845000u);
  EXPECT_EQ(after.leftMs, 0u);
  EXPECT_EQ(after.permille, 1000);
  EXPECT_EQ(chapterProgress(10, 0, 0).permille, 0);
}

TEST(TimeLeft, ListeningTimeFollowsTheSpeed) {
  EXPECT_EQ(listeningLeftMs(0, 3600000, 100), 3600000u);
  EXPECT_EQ(listeningLeftMs(0, 3600000, 200), 1800000u);
  EXPECT_EQ(listeningLeftMs(4000000, 3600000, 100), 0u);
  EXPECT_EQ(listeningLeftMs(0, 3600000, 0), 3600000u);  // a damaged speed counts as 1.0x
  char b[32];
  timeLeftLabel(11400000, b, sizeof(b));
  EXPECT_STREQ(b, "3 h 10 min left");
  timeLeftLabel(720000, b, sizeof(b));
  EXPECT_STREQ(b, "12 min left");
  timeLeftLabel(20000, b, sizeof(b));
  EXPECT_STREQ(b, "1 min left");
  timeLeftLabel(0, b, sizeof(b));
  EXPECT_STREQ(b, "");
  lengthLabel(2153, b, sizeof(b));
  EXPECT_STREQ(b, "36 min");
  lengthLabel(5979, b, sizeof(b));
  EXPECT_STREQ(b, "1 h 40 min");
  lengthLabel(10, b, sizeof(b));
  EXPECT_STREQ(b, "1 min");
  lengthLabel(0, b, sizeof(b));
  EXPECT_STREQ(b, "");
}

TEST(LibraryRow, NewPercentFinished) {
  int pct = -1;
  EXPECT_EQ(bookBadge(false, false, 0, 1000, pct), BookBadge::New);
  EXPECT_EQ(bookBadge(true, false, 620, 1000, pct), BookBadge::Percent);
  EXPECT_EQ(pct, 62);
  EXPECT_EQ(bookBadge(true, false, 999, 1000, pct), BookBadge::Percent);
  EXPECT_EQ(pct, 99);  // never 100 % until it is finished
  EXPECT_EQ(bookBadge(true, true, 0, 1000, pct), BookBadge::Finished);
  EXPECT_EQ(bookBadge(true, false, 5, 0, pct), BookBadge::Percent);
  EXPECT_EQ(pct, 0);
}

TEST(EpisodeResume, WhereAnEpisodeStarts) {
  const uint32_t len = 40u * 60000u;
  EXPECT_EQ(episodeResumeMs(0, len, false), 0u);
  EXPECT_EQ(episodeResumeMs(500, len, false), 0u);  // barely started
  EXPECT_EQ(episodeResumeMs(600000, len, false), 600000u);
  EXPECT_EQ(episodeResumeMs(600000, len, true), 0u);        // played: from the top
  EXPECT_EQ(episodeResumeMs(len - 20000, len, false), 0u);  // left in the last 30 s
  EXPECT_EQ(episodeResumeMs(len - 40000, len, false), len - 40000);
  EXPECT_EQ(episodeResumeMs(50000, 0, false), 50000u);  // length unknown
  EXPECT_EQ(episodeResumeMs(25000, 20000, false), 0u);  // past a short episode's end
}

TEST(EpisodeResume, PlayedAtTheEndOrInTheLastStretch) {
  const uint32_t len = 40u * 60000u;
  EXPECT_TRUE(episodePlayed(true, 0, len));
  EXPECT_TRUE(episodePlayed(false, len - 10000, len));
  EXPECT_FALSE(episodePlayed(false, len - 60000, len));
  EXPECT_FALSE(episodePlayed(false, 10000, 20000));  // too short to have a tail
  EXPECT_FALSE(episodePlayed(false, 10000, 0));
}

TEST(SleepScreen, RedrawsOnlyWhatChanged) {
  SleepFace a;
  a.source = 1;
  a.playing = true;
  a.index = 3;
  a.item = 42;
  a.volume = 25;
  SleepFace b = a;
  EXPECT_EQ(sleepRedraw(a, b), SleepRedraw::None);
  b.playing = false;
  EXPECT_EQ(sleepRedraw(a, b), SleepRedraw::Tag);
  b = a;
  b.volume = 30;
  EXPECT_EQ(sleepRedraw(a, b), SleepRedraw::Footer);
  b = a;
  b.output = 1;
  EXPECT_EQ(sleepRedraw(a, b), SleepRedraw::Footer);
  b = a;
  b.index = 4;
  b.playing = false;  // a new chapter wins over the pause: its redraw shows both
  EXPECT_EQ(sleepRedraw(a, b), SleepRedraw::Whole);
  b = a;
  b.item = 43;
  EXPECT_EQ(sleepRedraw(a, b), SleepRedraw::Whole);
  b = a;
  b.shuffle = true;
  EXPECT_EQ(sleepRedraw(a, b), SleepRedraw::Whole);
  b = a;
  b.repeat = 2;
  EXPECT_EQ(sleepRedraw(a, b), SleepRedraw::Whole);
  b = a;
  b.dark = true;
  EXPECT_EQ(sleepRedraw(a, b), SleepRedraw::Whole);
}

TEST(SleepScreen, EndsAfterAQuietSpellOrTheTimer) {
  EXPECT_FALSE(screenSleepEnds(true, 0, false));
  EXPECT_FALSE(screenSleepEnds(true, kScreenSleepQuietMs * 2, false));  // playing: never
  EXPECT_FALSE(screenSleepEnds(false, kScreenSleepQuietMs - 1, false));
  EXPECT_TRUE(screenSleepEnds(false, kScreenSleepQuietMs, false));
  EXPECT_TRUE(screenSleepEnds(true, 0, true));  // the sleep timer ran out
}

TEST(SleepScreen, HashSeesEveryCharacter) {
  EXPECT_NE(hashText("Chapter 1"), hashText("Chapter 2"));
  EXPECT_EQ(hashText("abc"), hashText("abc"));
  EXPECT_EQ(hashText(nullptr), hashText(""));
}
