// The decode engine and the output's feeder (src/audio/AudioEngine.cpp,
// AudioOutput.cpp) against pretend earphones that can be slow, absent,
// suspended or pulled out. Each test names the device fault it stands for.
#include <gtest/gtest.h>

#include "EngineTestUtil.h"

using namespace enginetest;
using audio::FeedStep;
using audio::OutputSink;
using audio::SinkWrite;

namespace {

// A sink a test scripts by hand.
class ScriptSink final : public OutputSink {
 public:
  SinkWrite next = SinkWrite::Ok;
  std::vector<int16_t> got;
  SinkWrite write(const int16_t* stereo, const uint32_t frames) override {
    if (next == SinkWrite::Ok) got.insert(got.end(), stereo, stereo + frames * 2);
    return next;
  }
};

// "Played" is what the earphones have taken: at most their 150 ms buffer
// ahead of the ear. Positions may lead real time by that much, no more.
constexpr uint32_t kLeadMs = 150;
// Frames a suspend may still cut: under a millisecond (the buffer is polled in ms).
constexpr uint32_t kCutFrames = 48;

}  // namespace

// --- F1: positions are what is heard, not what is decoded ---------------------

TEST(EnginePosition, FollowsTheEarphonesNotTheDecoder) {
  resetWorld();
  const uint32_t played0 = Output::get().bytesPlayed();
  Engine::get().play(kLongMp3, 0, 1.0f, true);
  run(3000);
  const EngineStatus st = status();
  // Until c.8.3 this read the decoder's place, up to 2 s (the ring) further on.
  EXPECT_NEAR(st.positionMs, playedMsSince(played0, 48000), 60);
  EXPECT_LE(st.positionMs, 3000u + kLeadMs + 10);
  EXPECT_GE(st.positionMs, 2500u);
}

TEST(EnginePosition, RightAfterASeekAndASpeedChange) {
  resetWorld();
  Engine::get().play(kLongMp3, 0, 1.0f, true);
  run(2000);
  Engine::get().seek(20000);
  run(100);
  const uint32_t played0 = Output::get().bytesPlayed();
  const uint32_t pos0 = status().positionMs;
  run(1000);
  EXPECT_NEAR(status().positionMs - pos0, playedMsSince(played0, 48000), 60);
  EXPECT_GE(status().positionMs, 21000u);
  EXPECT_LE(status().positionMs, 21100u + kLeadMs + 60);

  const uint32_t before = status().positionMs;
  Engine::get().setSpeed(2.0f);
  run(100);
  const uint32_t pos1 = status().positionMs;
  // Re-decoded from what was audible (not from the decoder's place, 2 s on):
  // 100 ms at double speed, plus the earphones' buffer filled again.
  EXPECT_GE(pos1, before);
  EXPECT_LE(pos1, before + 200 + 2 * kLeadMs + 60);
  run(1000);
  EXPECT_NEAR(status().positionMs - pos1, 2000, 100);  // twice as fast
}

TEST(EnginePosition, EndsOnlyWhenTheLastSoundHasPlayed) {
  resetWorld();
  putFixture("/music/short.mp3", "tagged_xing_44k_st.mp3");
  Engine::get().play("/music/short.mp3", 0, 1.0f, true);
  const unsigned long t0 = millis();
  unsigned long endedAt = 0;
  for (int i = 0; i < 1000 && !endedAt; i++) {
    run(5);
    if (status().ended) endedAt = millis();
  }
  ASSERT_TRUE(endedAt != 0);
  // 1.6 s of sound. Until c.8.3 "ended" came as soon as the file was decoded
  // (a few milliseconds in) and the stream was cut with all of it unplayed.
  EXPECT_GE(endedAt - t0, 1500u);
  EXPECT_LE(endedAt - t0, 2200u);
  EXPECT_LE(Output::get().sim().cutBySuspend, kCutFrames);
  EXPECT_NEAR(Output::get().sim().playedFrames, 1.6 * 44100, 4000);
}

TEST(EnginePosition, SurvivesTheWrapOfThePlayedCounter) {
  // 2^31 bytes is ~3.1 h of 48 kHz stereo. Past it the old maths turned
  // positions to 0 and never ended a file.
  const uint32_t starts[] = {0x80000001u, 0x7FFF0000u, 0xFFFF8000u};
  for (const uint32_t start : starts) {
    resetWorld();
    Output::get().simSetBytesPlayed(start);
    Engine::get().play(kLongMp3, 5000, 1.0f, true);
    run(2000);
    EXPECT_NEAR(status().positionMs, 7000 + kLeadMs / 2, 150);
    Engine::get().seek(30000);
    run(1000);
    EXPECT_NEAR(status().positionMs, 31000 + kLeadMs / 2, 150);
    bool ended = false;
    for (int i = 0; i < 600 && !ended; i++) {
      run(5);
      ended = status().ended;
    }
    EXPECT_TRUE(ended);
  }
}

// --- F3: the position before sound flows --------------------------------------

TEST(EnginePosition, IsTheStartPointBeforeAnyChunk) {
  resetWorld();
  const uint32_t serial = Engine::get().play(kLongMp3, 20000, 1.0f, true);
  EXPECT_EQ(status().positionMs, 20000u);  // before the decode task has even seen the command
  EXPECT_EQ(status().serial, serial);
  for (int i = 0; i < 100; i++) {
    run(5);
    EXPECT_GE(status().positionMs, 20000u);
  }
}

TEST(EnginePosition, KeepsTheStartPointWhenThereAreNoEarphones) {
  resetWorld();
  Output::get().simUnplug();
  Engine::get().play(kLongMp3, 20000, 1.0f, true);
  run(500);
  const EngineStatus st = status();
  EXPECT_TRUE(st.failed);
  EXPECT_EQ(st.positionMs, 20000u);  // was 0: pressing play then restarted the file
}

TEST(EnginePosition, NeverReadsZeroDuringASeek) {
  resetWorld();
  Engine::get().play(kLongMp3, 10000, 1.0f, true);
  run(1000);
  Engine::get().seek(15000);
  EXPECT_EQ(status().positionMs, 15000u);
  for (int i = 0; i < 60; i++) {
    delay(5);
    Engine::get().pump();
    EXPECT_GE(status().positionMs, 15000u);
  }
  // A speed change straight after a seek used to re-seek to 0.
  Engine::get().seek(18000);
  Engine::get().setSpeed(1.5f);
  run(300);
  EXPECT_GE(status().positionMs, 18000u);
  EXPECT_LE(status().positionMs, 19000u);
}

// --- F2: nothing is consumed when there is no stream to play into -------------

TEST(EngineNoStream, EarphonesTakenByAudioCheckHoldTheBook) {
  resetWorld();
  Engine::get().play(kLongMp3, 0, 1.0f, true);
  run(2000);
  const uint32_t pos = status().positionMs;
  Output::get().simBorrow(true);  // Audio Check plays its tone: the player's stream is stopped
  const uint32_t played = Output::get().bytesPlayed();
  run(10000);
  const EngineStatus st = status();
  // Until c.8.3 the feeder emptied the ring into nothing and the decoder
  // refilled it: 10 s here was enough to reach the end of the file.
  EXPECT_EQ(Output::get().bytesPlayed(), played);
  EXPECT_NEAR(st.positionMs, pos, 30);
  EXPECT_FALSE(st.ended);
  EXPECT_TRUE(st.stalled);
  EXPECT_FALSE(st.running);
  EXPECT_FALSE(Output::get().running());
}

TEST(EngineNoStream, UnpluggedWhileTheMainLoopIsBusy) {
  resetWorld();
  Engine::get().play(kLongMp3, 0, 1.0f, true);
  run(3000);
  const uint32_t pos = status().positionMs;
  Output::get().simUnplug();
  run(20000);  // the decode task runs on; nobody has told the player yet
  const EngineStatus st = status();
  EXPECT_NEAR(st.positionMs, pos, 30);
  EXPECT_FALSE(st.ended);
  EXPECT_TRUE(st.stalled);
}

TEST(EngineNoStream, EarphonesThatRefuseToRun) {
  resetWorld();
  Output::get().sim().resumeFails = true;
  Engine::get().play(kLongMp3, 7000, 1.0f, true);
  const uint32_t played = Output::get().bytesPlayed();
  run(5000);
  const EngineStatus st = status();
  EXPECT_TRUE(st.stalled);
  EXPECT_NEAR(st.positionMs, 7000, 40);  // the MP3 frame the seek landed on
  EXPECT_EQ(Output::get().bytesPlayed(), played);
  // They work again: resume starts the sound from the same place.
  Output::get().sim().resumeFails = false;
  Engine::get().resume();
  run(1000);
  EXPECT_FALSE(status().stalled);
  EXPECT_NEAR(status().positionMs, 7000 + 1000 + kLeadMs / 2, 150);
}

// --- The feeder itself ---------------------------------------------------------

TEST(Feeder, KeepsAChunkTheEarphonesWouldNotTake) {
  resetWorld();
  Output& out = Output::get();
  ASSERT_TRUE(out.openStream(48000));
  out.flushRing();
  // A ramp, so a lost or repeated chunk shows.
  std::vector<int16_t> ramp(4 * audio::kFeedFrames * 2);
  for (size_t i = 0; i < ramp.size(); i++) ramp[i] = static_cast<int16_t>(i / 2 + 1);
  out.ring().write(ramp.data(), static_cast<uint32_t>(ramp.size() * 2));
  ASSERT_TRUE(out.setRunning(true, 0));
  const uint32_t played = out.bytesPlayed();
  ScriptSink sink;

  sink.next = SinkWrite::Inactive;
  for (int i = 0; i < 50; i++) EXPECT_EQ(out.feedStep(sink), FeedStep::Inactive);
  EXPECT_EQ(out.bytesPlayed(), played);  // nothing played
  // One chunk is held by the feeder; the rest is still in the ring (it did not drain).
  EXPECT_EQ(out.ring().available(), static_cast<uint32_t>(3 * audio::kFeedFrames * 4));

  sink.next = SinkWrite::Full;
  for (int i = 0; i < 150; i++) EXPECT_EQ(out.feedStep(sink), FeedStep::Full);  // 300 ms of "buffer full"
  EXPECT_EQ(out.bytesPlayed(), played);

  sink.next = SinkWrite::Ok;
  for (int i = 0; i < 4; i++) EXPECT_EQ(out.feedStep(sink), FeedStep::Sent);
  EXPECT_EQ(out.feedStep(sink), FeedStep::Dry);
  EXPECT_EQ(out.bytesPlayed() - played, static_cast<uint32_t>(ramp.size() * 2));
  ASSERT_EQ(sink.got.size(), ramp.size());
  // Every sample, once, in order (the first millisecond is the fade-in).
  for (size_t i = 100; i < ramp.size(); i++) ASSERT_EQ(sink.got[i], ramp[i]);
  out.flushRing();
}

TEST(Feeder, DropsItsHeldChunkOnAFlush) {
  resetWorld();
  Output& out = Output::get();
  ASSERT_TRUE(out.openStream(48000));
  out.flushRing();
  std::vector<int16_t> old(audio::kFeedFrames * 2, 1111);
  out.ring().write(old.data(), static_cast<uint32_t>(old.size() * 2));
  ASSERT_TRUE(out.setRunning(true, 0));
  ScriptSink sink;
  sink.next = SinkWrite::Full;
  EXPECT_EQ(out.feedStep(sink), FeedStep::Full);  // the old chunk is now held
  out.flushRing();                                // a seek
  ASSERT_TRUE(out.openStream(48000));
  std::vector<int16_t> fresh(audio::kFeedFrames * 2, 2222);
  out.ring().write(fresh.data(), static_cast<uint32_t>(fresh.size() * 2));
  ASSERT_TRUE(out.setRunning(true, 0));
  sink.next = SinkWrite::Ok;
  EXPECT_EQ(out.feedStep(sink), FeedStep::Sent);
  ASSERT_EQ(sink.got.size(), fresh.size());
  EXPECT_EQ(sink.got.back(), 2222);  // not the sound from before the seek
  out.flushRing();
}

TEST(Feeder, SlowEarphonesLoseNothing) {
  // c.8.1: the feeder gave up on a chunk after 400 ms of a full buffer.
  resetWorld();
  putFixture("/music/short.mp3", "tagged_xing_44k_st.mp3");
  const uint32_t played0 = Output::get().bytesPlayed();
  Engine::get().play("/music/short.mp3", 0, 1.0f, true);
  run(500);
  Output::get().sim().stalled = true;  // they take nothing for a second
  const uint32_t atStall = Output::get().bytesPlayed();
  run(1000);
  EXPECT_EQ(Output::get().bytesPlayed(), atStall);
  EXPECT_FALSE(status().ended);
  Output::get().sim().stalled = false;
  bool ended = false;
  for (int i = 0; i < 1000 && !ended; i++) {
    run(5);
    ended = status().ended;
  }
  ASSERT_TRUE(ended);
  // Every frame the decoder made reached the earphones and was played.
  const uint32_t frames = (Output::get().bytesPlayed() - played0) / 4;
  EXPECT_NEAR(frames, 1.6 * 44100, 4000);
  EXPECT_NEAR(Output::get().sim().playedFrames, frames, kCutFrames);
  EXPECT_LE(Output::get().sim().cutBySuspend, kCutFrames);
}

// --- Pause ----------------------------------------------------------------------

TEST(EnginePause, IsHeardWithinOnePassEvenWhenTheRingIsEmpty) {
  // c.8.1: a decoder that was behind filled the ring before it looked at commands.
  resetWorld();
  Engine::get().play(kLongMp3, 0, 1.0f, true);
  delay(5);
  Engine::get().pump();
  // One pass decodes a bounded amount (8 chunks: about 0.2 s of sound), then returns.
  EXPECT_LE(Output::get().ring().available(), static_cast<uint32_t>(48000 * 4 / 2));
  run(300);
  ASSERT_TRUE(Output::get().running());
  Engine::get().pause();
  delay(5);
  Engine::get().pump();
  EXPECT_FALSE(Output::get().running());
  EXPECT_TRUE(hostlog::has("paused: silent"));
}

TEST(EnginePause, FadesOutAndLosesNoSound) {
  resetWorld();
  Engine::get().play(kLongMp3, 0, 1.0f, true);
  run(2000);
  Output& out = Output::get();
  const int loud = out.sim().lastPeak;
  ASSERT_GT(loud, 1000);
  const uint32_t playedFrames0 = out.sim().playedFrames + out.sim().queuedFrames;
  const uint32_t played0 = out.bytesPlayed();
  const unsigned long t0 = millis();
  Engine::get().pause();
  delay(5);
  Engine::get().pump();
  ASSERT_FALSE(out.running());
  // The fade (40 ms) and then the earphones' own 150 ms: all of it played
  // before the stream was suspended. Until c.8.3 the suspend came 70 ms after
  // the request and threw away the fade and up to 150 ms more.
  EXPECT_LE(millis() - t0, 450u);
  EXPECT_LE(out.sim().cutBySuspend, kCutFrames);
  EXPECT_LT(out.sim().lastPeak, loud / 3);  // the last chunk they got was the tail of the fade
  const uint32_t sent = (out.bytesPlayed() - played0) / 4;
  EXPECT_NEAR(out.sim().playedFrames + out.sim().cutBySuspend, playedFrames0 + sent, 1);
  EXPECT_LE(sent, 48000u * 60 / 1000);  // no more than the fade was taken from the ring

  const uint32_t pos = status().positionMs;
  run(3000);
  EXPECT_EQ(status().positionMs, pos);  // paused: it does not move
  Engine::get().resume();
  run(1000);
  // Nothing was skipped (until c.8.3: up to 220 ms). The earphones' buffer fills again first.
  EXPECT_GE(status().positionMs, pos + 1000 - 60);
  EXPECT_LE(status().positionMs, pos + 1000 + kLeadMs + 20);
}

// --- The next file ---------------------------------------------------------------

TEST(EngineNext, SameRateRunsStraightOn) {
  resetWorld();
  putFixture("/music/a.mp3", "tagged_xing_44k_st.mp3");
  putFixture("/music/b.m4a", "sweep_44k_st.m4a");
  const uint32_t played0 = Output::get().bytesPlayed();
  const uint32_t serial = Engine::get().play("/music/a.mp3", 0, 1.0f, true);
  Engine::get().setNext("/music/b.m4a");
  bool sawSecond = false;
  bool ended = false;
  for (int i = 0; i < 2000 && !ended; i++) {
    run(5);
    const EngineStatus st = status();
    if (st.serial == serial + 1) sawSecond = true;
    ended = st.ended;
  }
  ASSERT_TRUE(ended);
  EXPECT_TRUE(sawSecond);
  EXPECT_NEAR((Output::get().bytesPlayed() - played0) / 4, 3.2 * 44100, 8000);
  EXPECT_LE(Output::get().sim().cutBySuspend, kCutFrames);
}

TEST(EngineNext, AnotherRateWaitsForTheOldFileToPlayOut) {
  resetWorld();
  putFixture("/music/b.mp3", "tagged_xing_44k_st.mp3");
  Output& out = Output::get();
  Engine::get().play("tone:", 0, 1.0f, true);  // 1.6 s at 48 kHz
  Engine::get().setNext("/music/b.mp3");       // 1.6 s at 44.1 kHz
  bool ended = false;
  const unsigned long t0 = millis();
  for (int i = 0; i < 2000 && !ended; i++) {
    run(5);
    ended = status().ended;
  }
  ASSERT_TRUE(ended);
  EXPECT_NEAR(millis() - t0, 3200, 500);
  // All of both files was heard: none of the first file's end was thrown away
  // by the change of rate (up to 2 s was, until c.8.3).
  EXPECT_NEAR(out.sim().playedFrames, 1.6 * 48000 + 1.6 * 44100, 6000);
  EXPECT_LE(out.sim().cutBySuspend + out.sim().cutByFlush, 2 * kCutFrames);
}

TEST(EngineNext, PausedDuringARateChangeKeepsTheEndOfTheOldFile) {
  resetWorld();
  putFixture("/music/b.mp3", "tagged_xing_44k_st.mp3");
  Output& out = Output::get();
  Engine::get().play("tone:", 0, 1.0f, true);
  Engine::get().setNext("/music/b.mp3");
  run(800);  // the decoder is already waiting to change rate; half the tone is unheard
  Engine::get().pause();
  run(3000);
  EXPECT_FALSE(status().ended);
  Engine::get().resume();
  bool ended = false;
  for (int i = 0; i < 2000 && !ended; i++) {
    run(5);
    ended = status().ended;
  }
  ASSERT_TRUE(ended);
  EXPECT_NEAR(out.sim().playedFrames, 1.6 * 48000 + 1.6 * 44100, 6000);
}
