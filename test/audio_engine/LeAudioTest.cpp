// The earbuds route (build c.9): LeStream (FIFO, back-pressure, stereo split / mono downmix, 10 ms framing),
// the LC3 lanes, and the real engine, output and player on the earbuds route, against LeNullLink standing in for
// the radio: a link that can be slow (its clock), absent (not connected, or no link at all), lossy (frames lost on
// air) or dropped (the buds vanish mid-book). Each test names the device situation it stands for.
#include <gtest/gtest.h>
#include <lc3.h>

#include <cmath>
#include <cstdlib>

#include "AudioLog.h"
#include "BookLibrary.h"
#include "EngineTestUtil.h"
#include "LeAudioStream.h"
#include "LeLc3.h"
#include "LeNullLink.h"
#include "LeStatusLine.h"

using namespace enginetest;
using audio::LeFrameEncoder;
using audio::LeNullLink;
using audio::LeSecurity;
using audio::LeStream;
using audio::OutputRoute;
using audio::SinkWrite;
namespace le = audio::le;

namespace {

// What has played but is not heard yet on the earbuds route: the 60 ms FIFO plus up to 7 frames queued in the
// link (kAhead 6 and the one going on air). The USB route's equivalent is the earphones' 150 ms buffer.
constexpr uint32_t kLeLeadMs = 140;

// An encoder stand-in that keeps what each lane was given.
class Recorder final : public LeFrameEncoder {
 public:
  struct Frame {
    int lane;
    int16_t first;
    int16_t last;
    int32_t peak;
  };
  std::vector<Frame> frames;
  uint32_t count[le::kLanes] = {};
  bool encode(const int lane, const int16_t* pcm, uint8_t* out) override {
    int32_t peak = 0;
    for (int i = 0; i < le::kFrameSamples; i++) peak = std::max(peak, std::abs(static_cast<int32_t>(pcm[i])));
    frames.push_back({lane, pcm[0], pcm[le::kFrameSamples - 1], peak});
    count[lane]++;
    memset(out, 0xA0 + lane, le::kFrameOctets);
    return true;
  }
  void clear() {
    frames.clear();
    count[0] = count[1] = 0;
  }
};

// A stream with its own link, outside the output (the pure tests).
struct Rig {
  LeNullLink link;
  LeStream stream;
  Recorder rec;
  explicit Rig(const int lanes) {
    link.setLanes(lanes);
    link.setConnectDelayMs(0);
    link.setStartDelayMs(0);
    EXPECT_TRUE(stream.init());
    stream.setLink(&link);
    link.connect();
    link.startStream();
    EXPECT_NE(stream.lanes(), 0);
  }
  // Writes 5 ms chunks of (l, r) until the FIFO says Full; returns the chunks taken.
  int fill(const int16_t l, const int16_t r) {
    std::vector<int16_t> chunk(audio::kFeedFrames * 2);
    for (int i = 0; i < audio::kFeedFrames; i++) {
      chunk[2 * i] = l;
      chunk[2 * i + 1] = r;
    }
    int n = 0;
    while (stream.write(chunk.data(), audio::kFeedFrames) == SinkWrite::Ok) n++;
    return n;
  }
};

LeNullLink& link() {
  static LeNullLink l;
  return l;
}

Recorder& rec() {
  static Recorder r;
  return r;
}

void linkDefaults(const int lanes) {
  LeNullLink& l = link();
  l.disconnect();
  l.setAvailable(true);
  l.setLanes(lanes);
  l.setConnectDelayMs(300);
  l.setStartDelayMs(200);
  l.setClockPpm(0);
  l.setLossPermille(0);
  l.setSecurity(LeSecurity::None);
  l.setLaneChannel(0, -1);
  l.setLaneChannel(1, -1);
  l.setPlayConnects(false);
  l.resetCounters();
}

LeStream::Stats takeStats() {
  LeStream::Stats st;
  Output::get().leStream().takeStats(st);
  return st;
}

// The earbuds route with the stand-in link, connected (the first play starts the stream) unless asked not to.
void earbudsWorld(const int lanes = 1, const bool connect = true) {
  resetWorld();
  linkDefaults(lanes);
  Output& out = Output::get();
  out.setLeLink(&link());
  out.setLeEncoder(&rec());
  rec().clear();
  Player::get().setOutputRoute(OutputRoute::LeAudio);
  if (connect) {
    link().connect();
    run(400, true);
  }
  link().resetCounters();
  takeStats();
  hostlog::lines().clear();
}

uint32_t heardMs(const int lane = 0) { return link().counters().heard[lane] * le::kFrameMs; }

// "paused: silent N ms after the request" -> N
long pauseSilentMs() {
  for (const auto& l : hostlog::lines()) {
    const size_t at = l.find("paused: silent ");
    if (at != std::string::npos) return std::atol(l.c_str() + at + 15);
  }
  return -1;
}

double goertzel(const int16_t* x, const int n, const double hz) {
  const double w = 2.0 * M_PI * hz / le::kRate, c = 2.0 * std::cos(w);
  double s1 = 0, s2 = 0;
  for (int i = 0; i < n; i++) {
    const double s0 = x[i] + c * s1 - s2;
    s2 = s1;
    s1 = s0;
  }
  return s1 * s1 + s2 * s2 - c * s1 * s2;
}

}  // namespace

// --- LeStream alone ----------------------------------------------------------------------------------------------

TEST(LeStream, BothBudsGetTheirOwnChannelOfTheSameBlock) {
  Rig rig(2);
  rig.fill(1000, -2000);
  ASSERT_GT(rig.stream.encodePass(rig.rec, true), 0);
  ASSERT_GE(rig.rec.frames.size(), 2u);
  EXPECT_EQ(rig.rec.count[0], rig.rec.count[1]);
  for (const auto& f : rig.rec.frames) {
    EXPECT_EQ(f.first, f.lane == 0 ? 1000 : -2000);
    EXPECT_EQ(f.last, f.lane == 0 ? 1000 : -2000);
  }
  LeStream::Stats st;
  rig.stream.takeStats(st);
  EXPECT_EQ(st.monoBlocks, 0u);
  EXPECT_EQ(st.stereoBlocks, rig.rec.count[0]);
}

TEST(LeStream, AStereoBlockGoesToTheEncoderAsOnePairAMonoBlockAsOneLane) {
  // c.9.4 (ENC SPLIT): both lanes of a stereo block in one call, lane 0 the left channel, lane 1 the right; a mono
  // block (one bud) is a single lane's encode.
  struct PairTap final : LeFrameEncoder {
    int pairs = 0, singles = 0;
    bool pairsInParallel() const override { return true; }
    int16_t first[le::kLanes] = {};
    bool encode(const int lane, const int16_t* pcm, uint8_t* out) override {
      singles++;
      first[lane] = pcm[0];
      memset(out, lane, le::kFrameOctets);
      return true;
    }
    void encodePair(const int16_t* p0, uint8_t* o0, bool& ok0, const int16_t* p1, uint8_t* o1, bool& ok1,
                    int) override {
      pairs++;
      first[0] = p0[0];
      first[1] = p1[0];
      memset(o0, 0, le::kFrameOctets);
      memset(o1, 1, le::kFrameOctets);
      ok0 = ok1 = true;
    }
  };
  Rig two(2);
  PairTap tap;
  two.fill(1000, -2000);
  const int blocks = two.stream.encodePass(tap, true);
  ASSERT_GT(blocks, 0);
  EXPECT_EQ(tap.pairs, blocks);
  EXPECT_EQ(tap.singles, 0);
  EXPECT_EQ(tap.first[0], 1000);
  EXPECT_EQ(tap.first[1], -2000);
  EXPECT_EQ(two.link.counters().overflow, 0u);
  Rig one(1);
  PairTap mono;
  one.fill(1000, 3000);
  const int monoBlocks = one.stream.encodePass(mono, true);
  ASSERT_GT(monoBlocks, 0);
  EXPECT_EQ(mono.pairs, 0);
  EXPECT_EQ(mono.singles, monoBlocks);
  EXPECT_EQ(mono.first[0], 2000);
}

TEST(LeStream, OneBudGetsTheDownmix) {
  Rig rig(1);
  rig.fill(1000, 3000);
  ASSERT_GT(rig.stream.encodePass(rig.rec, true), 0);
  EXPECT_EQ(rig.rec.count[1], 0u);
  for (const auto& f : rig.rec.frames) EXPECT_EQ(f.first, 2000);
  // Opposite channels cancel; full scale does not overflow.
  Rig rig2(1);
  rig2.fill(32767, 32767);
  rig2.stream.encodePass(rig2.rec, true);
  for (const auto& f : rig2.rec.frames) EXPECT_EQ(f.first, 32767);
}

TEST(LeStream, BalanceTurnsTheOtherSideDownAndLeavesTheDownmixAlone) {
  Rig rig(2);
  rig.stream.setBalance(50);  // towards the right: the left at half
  rig.fill(1000, 1000);
  rig.stream.encodePass(rig.rec, true);
  ASSERT_FALSE(rig.rec.frames.empty());
  for (const auto& f : rig.rec.frames) EXPECT_EQ(f.first, f.lane == 0 ? 500 : 1000);
  rig.stream.setBalance(-100);  // left only
  rig.rec.clear();
  delay(20);
  rig.fill(1000, 1000);
  rig.stream.encodePass(rig.rec, true);
  ASSERT_FALSE(rig.rec.frames.empty());
  for (const auto& f : rig.rec.frames) EXPECT_EQ(f.first, f.lane == 0 ? 1000 : 0);
  Rig one(1);
  one.stream.setBalance(100);
  one.fill(1000, 3000);
  one.stream.encodePass(one.rec, true);
  for (const auto& f : one.rec.frames) EXPECT_EQ(f.first, 2000);  // one bud: the downmix, whatever the balance
}

// Build 6: a device without a volume control of its own gets its volume as a gain on its lane, before the encoder.
TEST(LeStream, ALaneWithASoftwareVolumeIsTurnedDownBeforeItIsEncoded) {
  Rig rig(2);
  rig.link.setLaneGain(1, 8192);  // a quarter on the right lane only
  rig.fill(1000, 2000);
  rig.stream.encodePass(rig.rec, true);
  ASSERT_FALSE(rig.rec.frames.empty());
  for (const auto& f : rig.rec.frames) EXPECT_EQ(f.first, f.lane == 0 ? 1000 : 500);
  // one device: the downmix, turned down
  Rig one(1);
  one.link.setLaneGain(0, 16384);
  one.fill(1000, 3000);
  one.stream.encodePass(one.rec, true);
  ASSERT_FALSE(one.rec.frames.empty());
  for (const auto& f : one.rec.frames) EXPECT_EQ(f.first, 1000);
  // silence at gain 0, and full scale survives unity (no gain is the default: every other test in this file)
  Rig mute(1);
  mute.link.setLaneGain(0, 0);
  mute.fill(32767, 32767);
  mute.stream.encodePass(mute.rec, true);
  for (const auto& f : mute.rec.frames) EXPECT_EQ(f.peak, 0);
}

// Build 6: the device list - remembered devices first, those nearby once the search has heard them; choosing one
// remembers and connects it, and Forget takes the chosen one only.
TEST(LeLinkDevices, TheListChoosingAndForgettingOne) {
  LeNullLink l;
  l.setConnectDelayMs(0);
  l.setDiscoverDelayMs(30);
  audio::LeDevice d[3];
  snprintf(d[0].name, sizeof(d[0].name), "Buds A");
  d[0].pair = true;
  d[0].saved = true;
  d[0].chosen = true;
  snprintf(d[1].name, sizeof(d[1].name), "Headphones B");
  d[1].nearby = true;
  snprintf(d[2].name, sizeof(d[2].name), "Buds C");
  d[2].pair = true;
  d[2].saved = true;
  d[2].nearby = true;
  l.setDevices(d, 3);
  audio::LeDevice out[8];
  EXPECT_EQ(l.devices(out, 8), 2);  // before a search: the remembered ones
  EXPECT_TRUE(out[0].chosen);
  EXPECT_STREQ(out[1].name, "Buds C");
  l.discover();
  audio::LeLinkStatus st;
  l.status(st);
  EXPECT_TRUE(st.discovering);
  delay(60);
  l.status(st);
  EXPECT_FALSE(st.discovering);
  ASSERT_EQ(l.devices(out, 8), 3);
  EXPECT_STREQ(out[2].name, "Headphones B");
  EXPECT_FALSE(out[2].saved);
  l.choose(2);  // the headphones: remembered, chosen, connected; the pair before stays remembered
  delay(5);
  l.status(st);
  EXPECT_STREQ(st.name, "Headphones B");
  EXPECT_TRUE(st.single);
  ASSERT_EQ(l.devices(out, 8), 3);
  EXPECT_STREQ(out[0].name, "Headphones B");
  EXPECT_TRUE(out[0].chosen);
  EXPECT_TRUE(out[1].saved);
  EXPECT_TRUE(out[2].saved);
  l.forget();  // only the headphones go (they are still nearby, so still listed, not remembered)
  l.status(st);
  EXPECT_FALSE(st.saved);
  ASSERT_EQ(l.devices(out, 8), 3);
  int saved = 0;
  for (int i = 0; i < 3; i++) saved += out[i].saved ? 1 : 0;
  EXPECT_EQ(saved, 2);
  for (int i = 0; i < 3; i++) EXPECT_FALSE(out[i].chosen);
}

// Build 6: left and right come from what each device reports (LeBudStatus::side), not from its place in the set.
TEST(LeStatusLine, TheSideIsTheDevicesOwnNotItsRank) {
  audio::LeLinkStatus st;
  st.available = true;
  st.bud[0].state = audio::LeBudState::Streaming;
  st.bud[0].rank = 1;
  st.bud[0].side = 2;  // rank 1 is the right earbud in this set
  EXPECT_EQ(audio::leStatusLine(st), audio::LeLine::ConnectedRight);
  EXPECT_EQ(audio::leRightLane(st), 0);
  st.bud[0].side = 0;  // not known: the rank stands in, as before
  EXPECT_EQ(audio::leStatusLine(st), audio::LeLine::ConnectedLeft);
  st.bud[0].side = 1;
  st.bud[0].rank = 2;
  EXPECT_EQ(audio::leStatusLine(st), audio::LeLine::ConnectedLeft);
}

TEST(LeStream, TheChannelFollowsTheBudNotTheSlot) {
  // The right bud connected first and took the left slot; the left bud joined in the right slot.
  Rig rig(2);
  rig.link.setLaneChannel(0, 1);
  rig.link.setLaneChannel(1, 0);
  rig.fill(1000, -2000);
  rig.stream.encodePass(rig.rec, true);
  ASSERT_FALSE(rig.rec.frames.empty());
  for (const auto& f : rig.rec.frames) EXPECT_EQ(f.first, f.lane == 0 ? -2000 : 1000);
}

TEST(LeStream, TheRightBudJoiningOrGoingSwitchesBetweenStereoAndMono) {
  Rig rig(1);
  rig.fill(1000, 3000);
  rig.stream.encodePass(rig.rec, true);
  for (const auto& f : rig.rec.frames) EXPECT_EQ(f.first, 2000);  // mono so far
  rig.link.setLaneStreaming(1, true);                             // the right bud reaches Streaming
  rig.rec.clear();
  delay(20);
  rig.fill(1000, 3000);
  rig.stream.encodePass(rig.rec, true);
  ASSERT_FALSE(rig.rec.frames.empty());
  for (const auto& f : rig.rec.frames) EXPECT_EQ(f.first, f.lane == 0 ? 1000 : 3000);
  rig.link.setLaneStreaming(1, false);  // and goes again: the left bud carries on with the downmix
  rig.rec.clear();
  delay(30);
  rig.fill(1000, 3000);
  rig.stream.encodePass(rig.rec, true);
  ASSERT_FALSE(rig.rec.frames.empty());
  for (const auto& f : rig.rec.frames) {
    EXPECT_EQ(f.lane, 0);
    EXPECT_EQ(f.first, 2000);
  }
}

// CrossFade 4d: the left bud (lane 0) may now go while the right one (lane 1) streams on; the right one gets the
// downmix, and the left one coming back mid-stream is stereo again.
TEST(LeStream, TheLeftBudGoingOrComingBackSwitchesBetweenStereoAndMonoOnTheRight) {
  Rig rig(2);
  rig.fill(1000, 3000);
  rig.stream.encodePass(rig.rec, true);
  ASSERT_FALSE(rig.rec.frames.empty());
  for (const auto& f : rig.rec.frames) EXPECT_EQ(f.first, f.lane == 0 ? 1000 : 3000);
  rig.link.setLaneStreaming(0, false);  // the left bud into its case: CIS 2 goes on alone
  rig.rec.clear();
  delay(30);
  rig.fill(1000, 3000);
  rig.stream.encodePass(rig.rec, true);
  ASSERT_FALSE(rig.rec.frames.empty());
  for (const auto& f : rig.rec.frames) {
    EXPECT_EQ(f.lane, 1);
    EXPECT_EQ(f.first, 2000);
  }
  rig.link.setLaneStreaming(0, true);  // back: its CIS joined the running group
  rig.rec.clear();
  delay(30);
  rig.fill(1000, 3000);
  rig.stream.encodePass(rig.rec, true);
  ASSERT_FALSE(rig.rec.frames.empty());
  bool left = false;
  for (const auto& f : rig.rec.frames) {
    EXPECT_EQ(f.first, f.lane == 0 ? 1000 : 3000);
    left = left || f.lane == 0;
  }
  EXPECT_TRUE(left);
}

TEST(LeStream, TakesOnlyWhatFitsAndNothingWithoutAStream) {
  Rig rig(1);
  // 60 ms of FIFO = 12 chunks of 5 ms; the 13th is refused (back-pressure, not lost).
  EXPECT_EQ(rig.fill(1, 1), static_cast<int>(LeStream::kFifoFrames / audio::kFeedFrames));
  const int blocks = rig.stream.encodePass(rig.rec, true);
  ASSERT_GT(blocks, 0);
  EXPECT_EQ(rig.fill(1, 1), 2 * blocks);  // each 10 ms block made room for two chunks

  int16_t chunk[audio::kFeedFrames * 2] = {};
  rig.link.stopStream();
  EXPECT_EQ(rig.stream.write(chunk, audio::kFeedFrames), SinkWrite::Inactive);
  LeStream unlinked;
  ASSERT_TRUE(unlinked.init());
  EXPECT_EQ(unlinked.write(chunk, audio::kFeedFrames), SinkWrite::Inactive);
}

TEST(LeStream, AFlushDropsTheFifoAndTheFramesNotYetOnAir) {
  Rig rig(1);
  rig.fill(500, 500);
  const int blocks = rig.stream.encodePass(rig.rec, true);
  ASSERT_GT(blocks, 0);
  EXPECT_EQ(rig.link.framesQueued(), static_cast<uint32_t>(blocks));
  EXPECT_GT(rig.stream.queuedMs(), 40u);
  rig.stream.requestFlush();
  int16_t chunk[audio::kFeedFrames * 2] = {};
  EXPECT_EQ(rig.stream.write(chunk, audio::kFeedFrames), SinkWrite::Full);  // nothing new until the old is gone
  rig.stream.encodePass(rig.rec, true);
  EXPECT_FALSE(rig.stream.flushPending());
  EXPECT_EQ(rig.stream.fifoFrames(), 0u);
  EXPECT_EQ(rig.link.framesQueued(), 0u);
  EXPECT_EQ(rig.link.counters().dropped, static_cast<uint32_t>(blocks));
  EXPECT_EQ(rig.stream.write(chunk, audio::kFeedFrames), SinkWrite::Ok);
}

TEST(LeStream, TheLastPartOfABlockGoesOutPaddedWhenItsEventComes) {
  // The end of a file or the faded tail of a pause: less than 10 ms left. It must still be heard.
  Rig rig(1);
  std::vector<int16_t> chunk(audio::kFeedFrames * 2, 700);
  ASSERT_EQ(rig.stream.write(chunk.data(), audio::kFeedFrames), SinkWrite::Ok);
  EXPECT_EQ(rig.stream.encodePass(rig.rec, true), 0);  // not due yet: it waits for more sound
  for (int i = 0; i < 4 && rig.rec.frames.empty(); i++) {
    delay(10);
    rig.stream.encodePass(rig.rec, true);
  }
  ASSERT_EQ(rig.rec.frames.size(), 1u);
  EXPECT_EQ(rig.rec.frames[0].first, 700);
  EXPECT_EQ(rig.rec.frames[0].last, 0);  // the rest is silence
  LeStream::Stats st;
  rig.stream.takeStats(st);
  EXPECT_EQ(st.padded, 1u);
  EXPECT_EQ(rig.stream.fifoFrames(), 0u);
}

TEST(LeStream, AResumeStartsANewScheduleSoTheFirstBlockIsNotTakenHalfFull) {
  // c.9.4: while paused the encoder keeps step with the radio (the event due now). On resume the feeder refills the
  // FIFO 5 ms at a time on the other core; c.9.3 took the first block for the event due at once, before the refill:
  // padded or dry at every resume. A resume now starts kLead events ahead, like a start.
  Rig rig(1);
  for (int t = 0; t < 60; t += 2) {  // paused: no sound, the schedule follows the clock
    rig.stream.encodePass(rig.rec, false);
    delay(2);
  }
  std::vector<int16_t> chunk(audio::kFeedFrames * 2, 900);
  ASSERT_EQ(rig.stream.write(chunk.data(), audio::kFeedFrames), SinkWrite::Ok);  // the first 5 ms after the resume
  rig.stream.encodePass(rig.rec, true);
  EXPECT_TRUE(rig.rec.frames.empty());  // not taken half full: its event is kLead ahead, there is time
  rig.fill(900, 900);
  rig.stream.encodePass(rig.rec, true);
  EXPECT_FALSE(rig.rec.frames.empty());
  LeStream::Stats st;
  rig.stream.takeStats(st);
  EXPECT_EQ(st.padded, 0u);
  EXPECT_EQ(st.dry, 0u);
}

TEST(LeStream, AStalledEncoderCoreSkipsToWhatCanStillGoOnAir) {
  // A flash write stops the encoder's core; the radio keeps its clock and sends what is ready (60 ms), then empty
  // events. Afterwards the encoder must not hand over frames for events that have gone.
  Rig rig(1);
  for (int t = 0; t < 100; t += 2) {
    rig.fill(100, 100);
    rig.stream.encodePass(rig.rec, true);
    delay(2);
  }
  EXPECT_EQ(rig.link.counters().empty[0], 1u);  // only the very first event, before any frame existed
  rig.link.resetCounters();
  delay(200);  // stalled
  rig.fill(100, 100);
  rig.stream.encodePass(rig.rec, true);
  const auto c = rig.link.counters();
  EXPECT_GE(c.heard[0], 5u);   // what had been encoded ahead still went on air
  EXPECT_GE(c.empty[0], 10u);  // then nothing
  EXPECT_EQ(c.late, 0u);       // and no frame was handed over too late afterwards
  LeStream::Stats st;
  rig.stream.takeStats(st);
  EXPECT_GE(st.lateSkips, 10u);
}

TEST(LeLc3, SplitGivesTheSameFramesAsOneAndCountsEachLane) {
  // c.9.4: ENC SPLIT runs lane 1 elsewhere on the Picco; the frames must be the ones ONE makes. On the host both run
  // here, and the window counts each lane and the core (the host counts as core 1).
  audio::Lc3Encoder one, split;
  ASSERT_TRUE(one.init());
  ASSERT_TRUE(split.init());
  ASSERT_TRUE(split.setSplit(true));
  EXPECT_TRUE(split.split());
  EXPECT_FALSE(one.split());
  int16_t l[le::kFrameSamples], r[le::kFrameSamples];
  uint8_t a0[le::kFrameOctets], a1[le::kFrameOctets], b0[le::kFrameOctets], b1[le::kFrameOctets];
  audio::Lc3Encoder::Window w;
  split.takeWindow(w);
  for (uint32_t f = 0; f < 20; f++) {
    audio::Lc3Encoder::benchSignal(0, f, l);
    audio::Lc3Encoder::benchSignal(1, f, r);
    bool ok0 = false, ok1 = false, ok2 = false, ok3 = false;
    one.encodePair(l, a0, ok0, r, a1, ok1, le::kFrameOctets);
    split.encodePair(l, b0, ok2, r, b1, ok3, le::kFrameOctets);
    ASSERT_TRUE(ok0 && ok1 && ok2 && ok3);
    EXPECT_EQ(memcmp(a0, b0, le::kFrameOctets), 0);
    EXPECT_EQ(memcmp(a1, b1, le::kFrameOctets), 0);
  }
  split.takeWindow(w);
  EXPECT_EQ(w.lane[0].frames, 20u);
  EXPECT_EQ(w.lane[1].frames, 20u);
  EXPECT_EQ(w.coreUs[1], w.lane[0].sumUs + w.lane[1].sumUs);
  EXPECT_EQ(w.coreUs[0], 0u);
  split.takeWindow(w);
  EXPECT_EQ(w.lane[0].frames, 0u);  // taken: a new window
  ASSERT_TRUE(split.setSplit(false));
  EXPECT_FALSE(split.split());
}

TEST(LeLc3, AStreamStartSplitsUnlessTheSessionAskedForOne) {
  // 5j: SPLIT is the default at every stream start; LEA ENC ONE|SPLIT holds for the session, across stops and starts.
  using Choice = audio::Lc3Encoder::Choice;
  EXPECT_TRUE(audio::Lc3Encoder::wantsSplit(Choice::Auto));
  EXPECT_TRUE(audio::Lc3Encoder::wantsSplit(Choice::Split));
  EXPECT_FALSE(audio::Lc3Encoder::wantsSplit(Choice::One));
  audio::Lc3Encoder enc;
  EXPECT_FALSE(enc.split());  // nothing started yet
  EXPECT_EQ(enc.choice(), Choice::Auto);
  ASSERT_TRUE(enc.applyDefault());
  EXPECT_TRUE(enc.split());
  audio::Lc3Encoder::stopHelper();  // the radio went off ...
  ASSERT_TRUE(enc.applyDefault());  // ... and a stream starts again
  EXPECT_TRUE(enc.split());
  ASSERT_TRUE(enc.choose(false));  // LEA ENC ONE
  EXPECT_FALSE(enc.split());
  ASSERT_TRUE(enc.applyDefault());  // the next start keeps it
  EXPECT_FALSE(enc.split());
  ASSERT_TRUE(enc.choose(true));  // LEA ENC SPLIT
  EXPECT_TRUE(enc.split());
  audio::Lc3Encoder::stopHelper();
  ASSERT_TRUE(enc.applyDefault());
  EXPECT_TRUE(enc.split());
  EXPECT_EQ(enc.choice(), Choice::Split);
}

TEST(LeLc3, TheBenchSignalsAreBuildBsToneAndASpeechLikeSoundAndRepeat) {
  int16_t a[le::kFrameSamples], b[le::kFrameSamples];
  int peak = 0;
  for (uint32_t f = 0; f < 10; f++) {
    audio::Lc3Encoder::benchSignal(0, f, a);
    for (const int16_t v : a) peak = std::max(peak, std::abs(static_cast<int>(v)));
  }
  EXPECT_NEAR(peak, 3277, 2);  // -20 dBFS
  EXPECT_GT(goertzel(a, le::kFrameSamples, 440), 100 * goertzel(a, le::kFrameSamples, 1000));
  double energy = 0;
  for (uint32_t f = 0; f < 100; f++) {
    audio::Lc3Encoder::benchSignal(1, f, b);
    for (const int16_t v : b) energy += static_cast<double>(v) * v;
  }
  const double rms = std::sqrt(energy / (100.0 * le::kFrameSamples));
  EXPECT_GT(rms, 300.0);
  EXPECT_LT(rms, 8000.0);
  int16_t again[le::kFrameSamples];
  audio::Lc3Encoder::benchSignal(1, 0, b);
  audio::Lc3Encoder::benchSignal(1, 0, again);  // frame 0 starts the sequence again
  EXPECT_EQ(memcmp(b, again, sizeof(b)), 0);
}

TEST(LeStream, Lc3FramesDecodeBackToTheirOwnChannel) {
  // liblc3 end to end: 500 Hz on the left, 2000 Hz on the right; each lane's frames, decoded, carry its own tone.
  audio::Lc3Encoder lc3;
  ASSERT_TRUE(lc3.init());
  struct Tap final : LeFrameEncoder {
    audio::Lc3Encoder* enc = nullptr;
    std::vector<std::vector<uint8_t>> out[le::kLanes];
    bool encode(const int lane, const int16_t* pcm, uint8_t* o) override {
      const bool ok = enc->encode(lane, pcm, o);
      if (ok) out[lane].emplace_back(o, o + le::kFrameOctets);
      return ok;
    }
  } tap;
  tap.enc = &lc3;
  Rig rig(2);
  uint32_t phase = 0;
  for (int t = 0; t < 400; t += 2) {
    std::vector<int16_t> chunk(audio::kFeedFrames * 2);
    while (rig.stream.fifoFrames() + audio::kFeedFrames <= LeStream::kFifoFrames) {
      for (int i = 0; i < audio::kFeedFrames; i++, phase++) {
        chunk[2 * i] = static_cast<int16_t>(8000 * std::sin(2 * M_PI * 500.0 * phase / le::kRate));
        chunk[2 * i + 1] = static_cast<int16_t>(8000 * std::sin(2 * M_PI * 2000.0 * phase / le::kRate));
      }
      ASSERT_EQ(rig.stream.write(chunk.data(), audio::kFeedFrames), SinkWrite::Ok);
    }
    rig.stream.encodePass(tap, true);
    delay(2);
  }
  ASSERT_GE(tap.out[0].size(), 20u);
  ASSERT_EQ(tap.out[0].size(), tap.out[1].size());
  for (int lane = 0; lane < le::kLanes; lane++) {
    std::vector<uint8_t> mem(lc3_decoder_size(10000, le::kRate));
    lc3_decoder_t dec = lc3_setup_decoder(10000, le::kRate, 0, mem.data());
    ASSERT_TRUE(dec != nullptr);
    int16_t pcm[le::kFrameSamples];
    for (size_t f = 0; f < tap.out[lane].size(); f++) {
      ASSERT_EQ(lc3_decode(dec, tap.out[lane][f].data(), le::kFrameOctets, LC3_PCM_FORMAT_S16, pcm, 1), 0);
      if (f < 3) continue;  // the codec's delay
      const double p500 = goertzel(pcm, le::kFrameSamples, 500), p2000 = goertzel(pcm, le::kFrameSamples, 2000);
      if (lane == 0) {
        EXPECT_GT(p500, 100 * p2000);
      } else {
        EXPECT_GT(p2000, 100 * p500);
      }
    }
  }
}

TEST(LeStream, FrameSizeFollowsTheLink) {
  // c.9.4 (LEA OCT): the link carries 120 or 155 octets per frame; the encoder makes frames that size, and each still
  // decodes to its own channel's tone. An encoder that only knows 100 octets makes none at another size.
  for (const int octets : {120, 155}) {
    audio::Lc3Encoder lc3;
    ASSERT_TRUE(lc3.init());
    struct Tap final : LeFrameEncoder {
      audio::Lc3Encoder* enc = nullptr;
      int seen = 0;
      std::vector<std::vector<uint8_t>> out[le::kLanes];
      bool encode(int, const int16_t*, uint8_t*) override { return false; }
      bool encodeOctets(const int lane, const int16_t* pcm, uint8_t* o, const int n) override {
        seen = n;
        const bool ok = enc->encodeOctets(lane, pcm, o, n);
        if (ok) out[lane].emplace_back(o, o + n);
        return ok;
      }
    } tap;
    tap.enc = &lc3;
    Rig rig(2);
    rig.link.setFrameOctets(octets);
    uint32_t phase = 0;
    for (int t = 0; t < 200; t += 2) {
      std::vector<int16_t> chunk(audio::kFeedFrames * 2);
      while (rig.stream.fifoFrames() + audio::kFeedFrames <= LeStream::kFifoFrames) {
        for (int i = 0; i < audio::kFeedFrames; i++, phase++) {
          chunk[2 * i] = static_cast<int16_t>(8000 * std::sin(2 * M_PI * 500.0 * phase / le::kRate));
          chunk[2 * i + 1] = static_cast<int16_t>(8000 * std::sin(2 * M_PI * 2000.0 * phase / le::kRate));
        }
        ASSERT_EQ(rig.stream.write(chunk.data(), audio::kFeedFrames), SinkWrite::Ok);
      }
      rig.stream.encodePass(tap, true);
      delay(2);
    }
    EXPECT_EQ(tap.seen, octets);
    ASSERT_GE(tap.out[0].size(), 10u);
    for (int lane = 0; lane < le::kLanes; lane++) {
      std::vector<uint8_t> mem(lc3_decoder_size(10000, le::kRate));
      lc3_decoder_t dec = lc3_setup_decoder(10000, le::kRate, 0, mem.data());
      ASSERT_TRUE(dec != nullptr);
      int16_t pcm[le::kFrameSamples];
      for (size_t f = 0; f < tap.out[lane].size(); f++) {
        ASSERT_EQ(tap.out[lane][f].size(), static_cast<size_t>(octets));
        ASSERT_EQ(lc3_decode(dec, tap.out[lane][f].data(), octets, LC3_PCM_FORMAT_S16, pcm, 1), 0);
        if (f < 3) continue;
        const double p500 = goertzel(pcm, le::kFrameSamples, 500), p2000 = goertzel(pcm, le::kFrameSamples, 2000);
        if (lane == 0) {
          EXPECT_GT(p500, 100 * p2000);
        } else {
          EXPECT_GT(p2000, 100 * p500);
        }
      }
    }
    // the Recorder only implements encode(): at 155 octets it makes no frame (the default encodeOctets refuses)
    uint8_t o[le::kFrameOctetsMax];
    int16_t pcm[le::kFrameSamples] = {};
    EXPECT_FALSE(rig.rec.encodeOctets(0, pcm, o, octets));
    EXPECT_TRUE(rig.rec.encodeOctets(0, pcm, o, le::kFrameOctets));
  }
  audio::Lc3Encoder lc3;
  ASSERT_TRUE(lc3.init());
  uint8_t o[le::kFrameOctetsMax];
  int16_t pcm[le::kFrameSamples] = {};
  EXPECT_FALSE(lc3.encodeOctets(0, pcm, o, 156));  // more than any frame buffer holds
}

// --- The engine on the earbuds route --------------------------------------------------------------------------------

TEST(LeEngine, PositionsFollowWhatTheEarbudsTake) {
  earbudsWorld(1);
  const uint32_t played0 = Output::get().bytesPlayed();
  Engine::get().play(kLongMp3, 0, 1.0f, true);  // 22.05 kHz mono: resampled to 48 kHz
  run(3000);
  const EngineStatus st = status();
  EXPECT_EQ(st.outRate, le::kRate);
  const uint32_t played = playedMsSince(played0, le::kRate);
  EXPECT_NEAR(st.positionMs, played, 60);
  EXPECT_GE(st.positionMs, 2400u);
  EXPECT_LE(st.positionMs, 3000u + kLeLeadMs);
  // Played but not heard is at most the FIFO and the queued frames.
  EXPECT_GE(played + le::kFrameMs, heardMs());
  EXPECT_LE(played - heardMs(), kLeLeadMs);
  const LeStream::Stats ls = takeStats();
  EXPECT_EQ(ls.dry, 0u);
  EXPECT_EQ(ls.lateSkips, 0u);
  EXPECT_GT(rec().count[0], 250u);
  EXPECT_EQ(rec().count[1], 0u);
}

TEST(LeEngine, ASlowRadioClockSlowsPlaybackNotThePositions) {
  earbudsWorld(1);
  link().setClockPpm(-20000);  // 2 % slow: back-pressure, nothing piles up or is lost
  Engine::get().play(kLongMp3, 0, 1.0f, true);
  run(2000);
  const uint32_t under0 = Output::get().underruns();
  const uint32_t played0 = Output::get().bytesPlayed();
  const uint32_t pos0 = status().positionMs;
  run(5000);
  const uint32_t played = playedMsSince(played0, le::kRate);
  EXPECT_NEAR(played, 4900, 40);
  EXPECT_NEAR(status().positionMs - pos0, played, 40);
  EXPECT_EQ(takeStats().dry, 0u);
  EXPECT_EQ(Output::get().underruns(), under0);
}

TEST(LeEngine, PauseFadesWaitsForTheQueuedSoundAndResumesWhereItStopped) {
  earbudsWorld(1);
  Engine::get().play(kLongMp3, 0, 1.0f, true);
  run(2000);
  Output& out = Output::get();
  Engine::get().pause();
  run(500);
  EXPECT_FALSE(out.running());
  const long silent = pauseSilentMs();
  EXPECT_GE(silent, 40);   // the fade
  EXPECT_LE(silent, 250);  // plus the FIFO and the queued frames going on air
  EXPECT_EQ(out.leStream().fifoFrames(), 0u);
  EXPECT_EQ(link().framesQueued(), 0u);
  // The last frames before the silence fade out.
  ASSERT_GT(rec().frames.size(), 10u);
  EXPECT_LT(rec().frames.back().peak, 2000);
  const uint32_t played = out.bytesPlayed();
  const uint32_t pos = status().positionMs;
  const uint32_t framesAtPause = rec().count[0];
  run(5000);
  EXPECT_EQ(out.bytesPlayed(), played);
  EXPECT_EQ(status().positionMs, pos);
  EXPECT_EQ(rec().count[0], framesAtPause);  // nothing encoded while paused (no CPU spent)
  Engine::get().resume();
  run(1000);
  EXPECT_NEAR(status().positionMs, pos + 1000, 150);
  EXPECT_EQ(takeStats().lateSkips, 0u);
}

TEST(LeEngine, PauseAndResumeCountNoDryNoPaddedAndTheFifoLowPointStaysUp) {
  // c.9.4: c.9.3 counted dry 2-4, padded 1 and FIFO min 0 in every window with a pause or a resume: the faded tail
  // playing out counted as dry, and a resume took its first block before the FIFO had refilled.
  earbudsWorld(2);
  Engine::get().play(kLongMp3, 0, 1.0f, true);
  run(2000);
  takeStats();
  for (int i = 0; i < 3; i++) {
    Engine::get().pause();
    run(600);
    LeStream::Stats st = takeStats();
    EXPECT_EQ(st.dry, 0u) << "pause " << i;
    EXPECT_EQ(st.padded, 0u) << "pause " << i;
    EXPECT_EQ(st.lateSkips, 0u) << "pause " << i;
    Engine::get().resume();
    run(1500);
    st = takeStats();
    EXPECT_EQ(st.dry, 0u) << "resume " << i;
    EXPECT_EQ(st.padded, 0u) << "resume " << i;
    EXPECT_EQ(st.lateSkips, 0u) << "resume " << i;
    EXPECT_GE(st.fifoMinFrames, LeStream::kFifoFrames / 4) << "resume " << i;  // the low point after the refill
    EXPECT_GT(st.stereoBlocks, 100u);
  }
}

TEST(LeEngine, TheStreamGoingDropsWhatWasLeftForIt) {
  // c.9.4: the FIFO's sound belonged to the stream that went; c.9.3 kept it and sent it when a bud came back (5 stale
  // frames in c3.log). The engine alone here (the player would pause and flush on top); it starts a new stream
  // straight away, so the check is that the loss itself flushed.
  earbudsWorld(2);
  Engine::get().play(kLongMp3, 0, 1.0f, true);
  run(2000);
  ASSERT_GT(Output::get().leStream().fifoFrames(), 0u);
  takeStats();
  link().stopStream();  // both buds still connected, no stream
  run(50);
  EXPECT_GE(takeStats().flushes, 1u);
  EXPECT_FALSE(Output::get().leStream().flushPending());
}

TEST(LeEngine, NotConnectedOrNoLinkHoldsTheStartPoint) {
  for (int variant = 0; variant < 2; variant++) {
    earbudsWorld(1, false);
    if (variant == 1) link().setAvailable(false, "no radio in this build");
    link().connect();  // refused (variant 1) or not yet done: the play below comes first
    const uint32_t played = Output::get().bytesPlayed();
    Engine::get().play(kLongMp3, 7000, 1.0f, true);
    run(variant == 1 ? 1000 : 100);
    const EngineStatus st = status();
    EXPECT_TRUE(st.failed || st.stalled);
    EXPECT_NEAR(st.positionMs, 7000, 40);
    EXPECT_EQ(Output::get().bytesPlayed(), played);
  }
  link().setAvailable(true);
}

TEST(LeEngine, ALossyLinkLosesFramesNotPlaces) {
  earbudsWorld(1);
  link().setLossPermille(100);
  Engine::get().play(kLongMp3, 0, 1.0f, true);
  run(1000);
  const uint32_t played0 = Output::get().bytesPlayed();
  const uint32_t pos0 = status().positionMs;
  link().resetCounters();
  run(5000);
  const auto c = link().counters();
  const uint32_t onAir = c.heard[0] + c.lost[0];
  EXPECT_NEAR(onAir, 500, 3);
  EXPECT_NEAR(c.lost[0], onAir / 10, 2);
  EXPECT_NEAR(status().positionMs - pos0, playedMsSince(played0, le::kRate), 40);
  EXPECT_NEAR(playedMsSince(played0, le::kRate), 5000, 30);
}

TEST(LeEngine, OneBudGoingKeepsTheOtherPlayingInMono) {
  earbudsWorld(2);
  Engine::get().play(kLongMp3, 0, 1.0f, true);
  run(2000);
  EXPECT_GT(rec().count[1], 100u);
  takeStats();
  link().setLaneStreaming(1, false);  // the right bud back in its case
  run(2000, true);
  const LeStream::Stats st = takeStats();
  EXPECT_GT(st.monoBlocks, 150u);
  EXPECT_EQ(st.stereoBlocks, 0u);
  EXPECT_TRUE(Output::get().running());
  EXPECT_FALSE(hostlog::has("earbuds gone"));
  EXPECT_EQ(takeStats().dry, 0u);
}

// CrossFade 4d: the same for the left bud. Until 4d its loss ended the right one's stream too (the left slot's CIS
// carried the group) and the engine stopped and held; now the right one plays on, without a gap, and the left one's
// return is stereo again with nothing stopped or restarted.
TEST(LeEngine, TheLeftBudGoingKeepsTheRightOnePlayingAndItsReturnIsStereoAgain) {
  earbudsWorld(2);
  Engine::get().play(kLongMp3, 0, 1.0f, true);
  run(2000);
  EXPECT_GT(rec().count[0], 100u);
  takeStats();
  const uint32_t right0 = rec().count[1];
  link().setLaneStreaming(0, false);  // the left bud back in its case
  run(2000, true);
  LeStream::Stats st = takeStats();
  EXPECT_GT(st.monoBlocks, 150u);
  EXPECT_EQ(st.stereoBlocks, 0u);
  EXPECT_GT(rec().count[1] - right0, 150u);  // the right lane kept getting every frame
  EXPECT_EQ(st.dry, 0u);
  EXPECT_EQ(st.flushes, 0u);  // nothing thrown away: no stop, no restart
  EXPECT_TRUE(Output::get().running());
  EXPECT_FALSE(hostlog::has("earbuds stream stopped"));
  EXPECT_FALSE(hostlog::has("earbuds gone"));
  link().setLaneStreaming(0, true);  // out again: it joins the running group
  run(2000, true);
  st = takeStats();
  EXPECT_GT(st.stereoBlocks, 150u);
  EXPECT_EQ(st.dry, 0u);
  EXPECT_EQ(st.flushes, 0u);
  EXPECT_TRUE(Output::get().running());
  EXPECT_FALSE(hostlog::has("earbuds stream stopped"));
}

TEST(LeEngine, ASeekDropsWhatWasQueuedForTheOldPlace) {
  earbudsWorld(1);
  Engine::get().play(kLongMp3, 0, 1.0f, true);
  run(2000);
  takeStats();
  const uint32_t droppedBefore = link().counters().dropped;
  Engine::get().seek(20000);
  run(500);
  EXPECT_GE(takeStats().flushes, 1u);
  EXPECT_GT(link().counters().dropped, droppedBefore);
  EXPECT_GE(status().positionMs, 20000u);
  EXPECT_LE(status().positionMs, 20500u + kLeLeadMs);
}

TEST(LeEngine, AFileEndsOnlyWhenItsLastFrameHasGoneOnAir) {
  earbudsWorld(1);
  putFixture("/music/short.mp3", "tagged_xing_44k_st.mp3");  // 1.6 s, 44.1 kHz stereo
  Engine::get().play("/music/short.mp3", 0, 1.0f, true);
  const unsigned long t0 = millis();
  unsigned long endedAt = 0;
  for (int i = 0; i < 1000 && !endedAt; i++) {
    run(5);
    if (status().ended) endedAt = millis();
  }
  ASSERT_TRUE(endedAt != 0);
  EXPECT_GE(endedAt - t0, 1600u);  // 0.2 s stream start + 1.6 s of sound, less the lead
  EXPECT_LE(endedAt - t0, 2400u);
  EXPECT_EQ(link().framesQueued(), 0u);
  EXPECT_EQ(Output::get().leStream().fifoFrames(), 0u);
  // Every frame encoded went on air: 1.6 s is 160 frames, plus the MP3's encoder delay and padding (25-50 ms) and a
  // padded block at each end.
  EXPECT_NEAR(link().counters().heard[0], 163, 6);
  EXPECT_EQ(rec().count[0], link().counters().heard[0]);
}

// --- The player on the earbuds route ---------------------------------------------------------------------------------

TEST(LePlayer, EarbudsVanishingMidBookPauseAndKeepThePlace) {
  earbudsWorld(1);
  const std::string book = "/audiobooks/Earbuds Book";
  Storage.put(book + "/01 One.mp3", longMp3(32));
  Storage.put(book + "/02 Two.mp3", longMp3(32));
  ASSERT_TRUE(Player::get().playBook(book.c_str()));
  run(5000, true);
  audio::NowPlaying np;
  Player::get().snapshot(np);
  ASSERT_EQ(np.state, audio::PlayState::Playing);
  const uint32_t atDrop = np.positionMs;
  link().drop();  // out of range / switched off
  run(1000, true);
  Player::get().snapshot(np);
  EXPECT_EQ(np.state, audio::PlayState::Paused);
  EXPECT_TRUE(hostlog::has("earbuds gone"));
  EXPECT_TRUE(hostlog::has("paused: earphones unplugged"));
  EXPECT_LE(np.positionMs, atDrop + 60);
  EXPECT_GE(np.positionMs + 60, atDrop);
  audio::BookState saved;
  ASSERT_TRUE(audio::loadBookState(book.c_str(), saved));
  EXPECT_NEAR(saved.positionMs, np.positionMs, 60);
  const uint32_t held = np.positionMs;
  run(3000, true);
  Player::get().snapshot(np);
  EXPECT_EQ(np.positionMs, held);
  // Back in range: connect again and press play. It goes on from the place it held.
  link().connect();
  run(500, true);
  Player::get().resume();
  run(2000, true);
  Player::get().snapshot(np);
  EXPECT_EQ(np.state, audio::PlayState::Playing);
  EXPECT_GE(np.positionMs, held + 1400);
  EXPECT_LE(np.positionMs, held + 2000 + kLeLeadMs);
  Player::get().stop();
}

// CrossFade 4d: the left bud going on its own while the right one streams is not "earphones unplugged": the book
// plays on through the right one (its place keeps moving), and the left one coming back changes nothing for the player.
TEST(LePlayer, TheLeftBudGoingMidBookKeepsPlaying) {
  earbudsWorld(2);
  const std::string book = "/audiobooks/Left Bud Book";
  Storage.put(book + "/01 One.mp3", longMp3(32));
  ASSERT_TRUE(Player::get().playBook(book.c_str()));
  run(3000, true);
  audio::NowPlaying np;
  Player::get().snapshot(np);
  ASSERT_EQ(np.state, audio::PlayState::Playing);
  const uint32_t atDrop = np.positionMs;
  link().setLaneStreaming(0, false);  // the left bud into its case
  run(3000, true);
  Player::get().snapshot(np);
  EXPECT_EQ(np.state, audio::PlayState::Playing);
  EXPECT_FALSE(hostlog::has("paused: earphones unplugged"));
  EXPECT_FALSE(hostlog::has("earbuds stream stopped"));
  EXPECT_GE(np.positionMs, atDrop + 2800);
  EXPECT_LE(np.positionMs, atDrop + 3000 + kLeLeadMs);
  link().setLaneStreaming(0, true);  // back
  run(2000, true);
  Player::get().snapshot(np);
  EXPECT_EQ(np.state, audio::PlayState::Playing);
  EXPECT_GE(np.positionMs, atDrop + 4800);
  EXPECT_FALSE(hostlog::has("paused: earphones unplugged"));
  Player::get().stop();
}

TEST(LePlayer, VolumeIsSetLowFirstThenFollowsTheBudsAndStepsFromThere) {
  resetWorld();
  linkDefaults(2);
  Output::get().setLeLink(&link());
  Output::get().setLeEncoder(&rec());
  audio::settings().bookStartVolume = 30;
  Player::get().setOutputRoute(OutputRoute::LeAudio);
  EXPECT_EQ(Player::get().volume(), 30);  // c.9.7: a route switch takes the Settings starting volume, no 16 % cap
  link().connect();
  run(400, true);
  for (int lane = 0; lane < 2; lane++) {
    // On connecting, before any frame: a low first write (whatever the bud had), then the player's 30 %.
    EXPECT_LE(link().firstVolumeWritten(lane), le::kFirstVolumeMax);
    EXPECT_EQ(link().lastVolumeWritten(lane), le::vcsFromPercent(30));
    EXPECT_EQ(link().volumeWrites(lane), 2u);
  }
  EXPECT_EQ(Player::get().volume(), 30);  // our own writes are not "set by the earbuds"
  link().budVolume(0, 72);                // a touch gesture on the left bud
  run(100, true);
  EXPECT_EQ(Player::get().volume(), le::percentFromVcs(72));
  EXPECT_TRUE(hostlog::has("set by the earbuds"));
  EXPECT_EQ(link().lastVolumeWritten(1), 72);  // the right bud follows at the same value
  Player::get().volumeStep(5);  // the volume key steps from what the bud has
  run(50, true);
  EXPECT_EQ(Player::get().volume(), 30);
  EXPECT_EQ(link().lastVolumeWritten(0), le::vcsFromPercent(30));
  EXPECT_EQ(link().lastVolumeWritten(1), le::vcsFromPercent(30));
}

TEST(LePlayer, ABudJoiningLaterIsSetLowFirstThenMatchesTheOther) {
  earbudsWorld(1);
  Engine::get().play(kLongMp3, 0, 1.0f, true);
  run(1000, true);
  Player::get().setVolume(15);
  Player::get().volumeStep(5);
  Player::get().volumeStep(5);  // 15 -> 20 -> 25 %
  run(50, true);
  ASSERT_EQ(link().lastVolumeWritten(0), le::vcsFromPercent(25));
  link().setLaneStreaming(1, true);  // the right bud rejoins
  run(100, true);
  EXPECT_LE(link().firstVolumeWritten(1), le::kFirstVolumeMax);    // low first on its new connection
  EXPECT_EQ(link().lastVolumeWritten(1), le::vcsFromPercent(25));  // then the volume the left one plays at
  EXPECT_EQ(Player::get().volume(), 25);
}

// c.9.7: the starting volume is one rule on both routes (c.9.6: Settings said 40 %, Music on the earbuds showed 16 %).
namespace {
std::string volumeBook(const char* name) {
  const std::string book = std::string("/audiobooks/") + name;
  Storage.put(book + "/01 One.mp3", longMp3(32));
  return book;
}
}  // namespace

TEST(StartVolume, ABookOnUsbStartsAtTheSettingsVolume) {
  resetWorld();
  audio::settings().bookStartVolume = 40;
  Player::get().setVolume(16);  // what was playing before, on either route
  const std::string book = volumeBook("Volume Usb");
  ASSERT_TRUE(Player::get().playBook(book.c_str()));
  run(1000);
  EXPECT_EQ(Player::get().volume(), 40);
  EXPECT_EQ(Output::get().volume(), 40);
  Player::get().stop();
}

TEST(StartVolume, ABookOnTheEarbudsStartsAtTheSettingsVolumeAfterTheLowFirstWrite) {
  earbudsWorld(2, false);
  audio::settings().bookStartVolume = 40;
  link().connect();
  run(400, true);
  const std::string book = volumeBook("Volume Earbuds");
  ASSERT_TRUE(Player::get().playBook(book.c_str()));
  run(1000, true);
  EXPECT_EQ(Player::get().volume(), 40);  // not capped at 16 %
  for (int lane = 0; lane < 2; lane++) {
    EXPECT_LE(link().firstVolumeWritten(lane), le::kFirstVolumeMax);  // each bud set low on its connection first
    EXPECT_EQ(link().lastVolumeWritten(lane), le::vcsFromPercent(40));
  }
  Player::get().stop();
}

TEST(StartVolume, AfterASwitchToTheEarbudsTheSettingsVolumeApplies) {
  resetWorld();
  audio::settings().bookStartVolume = 30;
  const std::string book = volumeBook("Volume To Earbuds");
  ASSERT_TRUE(Player::get().playBook(book.c_str()));
  run(1000);
  Player::get().volumeStep(5);
  Player::get().volumeStep(5);  // 30 -> 40 % on USB
  ASSERT_EQ(Player::get().volume(), 40);
  linkDefaults(2);
  Output::get().setLeLink(&link());
  Output::get().setLeEncoder(&rec());
  audio::settings().bookStartVolume = 25;
  Player::get().setOutputRoute(OutputRoute::LeAudio);
  EXPECT_EQ(Player::get().volume(), 25);
  link().connect();
  run(400, true);
  Player::get().resume();  // the book again, where it was, on the earbuds
  run(1000, true);
  EXPECT_EQ(Player::get().volume(), 25);
  for (int lane = 0; lane < 2; lane++) {
    EXPECT_LE(link().firstVolumeWritten(lane), le::kFirstVolumeMax);
    EXPECT_EQ(link().lastVolumeWritten(lane), le::vcsFromPercent(25));
  }
  Player::get().stop();
}

TEST(StartVolume, AfterASwitchBackToUsbTheSettingsVolumeApplies) {
  earbudsWorld(2);
  audio::settings().bookStartVolume = 20;
  const std::string book = volumeBook("Volume To Usb");
  ASSERT_TRUE(Player::get().playBook(book.c_str()));
  run(1000, true);
  ASSERT_EQ(Player::get().volume(), 20);
  link().budVolume(0, 160);  // turned up on the bud: 63 %
  run(100, true);
  ASSERT_EQ(Player::get().volume(), le::percentFromVcs(160));
  audio::settings().bookStartVolume = 30;
  Player::get().setOutputRoute(OutputRoute::Usb);
  link().disconnect();
  EXPECT_EQ(Player::get().volume(), 30);  // the earbuds' 63 % does not carry over to the earphones
  Player::get().resume();
  run(1000);
  EXPECT_EQ(Player::get().volume(), 30);
  EXPECT_EQ(Output::get().volume(), 30);
  EXPECT_EQ(Player::get().outputRoute(), OutputRoute::Usb);
  Player::get().stop();
}

TEST(LePlayer, TheStreamStoppingWithABudStillConnectedPausesAndHolds) {
  // The left bud's link carries the group: when it goes, the right bud's connection can stay up with no stream.
  earbudsWorld(2);
  const std::string book = "/audiobooks/Stream Stops";
  Storage.put(book + "/01 One.mp3", longMp3(32));
  ASSERT_TRUE(Player::get().playBook(book.c_str()));
  run(3000, true);
  audio::NowPlaying np;
  Player::get().snapshot(np);
  const uint32_t at = np.positionMs;
  link().stopStream();  // both buds still connected, no stream
  run(1000, true);
  Player::get().snapshot(np);
  EXPECT_EQ(np.state, audio::PlayState::Paused);
  EXPECT_TRUE(hostlog::has("earbuds stream stopped"));

  EXPECT_NEAR(np.positionMs, at, 150);
  Player::get().resume();  // play: the stream starts again and the book goes on from there
  run(2000, true);
  Player::get().snapshot(np);
  EXPECT_EQ(np.state, audio::PlayState::Playing);
  EXPECT_GE(np.positionMs, at + 1200);
  Player::get().stop();
}

// --- 4c: earbuds that come by themselves -----------------------------------------------------------------------------

TEST(LePlayer, EarbudsTheLinkGetsBackByItselfPlayOnFromThePlaceHeld) {
  earbudsWorld(1);
  const std::string book = "/audiobooks/Back Again";
  Storage.put(book + "/01 One.mp3", longMp3(32));
  ASSERT_TRUE(Player::get().playBook(book.c_str()));
  run(4000, true);
  link().drop();  // out of range: nobody asked for it
  run(3000, true);
  audio::NowPlaying np;
  Player::get().snapshot(np);
  ASSERT_EQ(np.state, audio::PlayState::Paused);
  const uint32_t held = np.positionMs;
  link().comeBack();  // the link's own reconnect: connected and streaming again
  run(2500, true);
  Player::get().snapshot(np);
  EXPECT_EQ(np.state, audio::PlayState::Playing);
  EXPECT_TRUE(hostlog::has("earbuds streaming: playing on"));
  EXPECT_GE(np.positionMs, held + 1200);
  EXPECT_LE(np.positionMs, held + 2500 + kLeLeadMs);
  Player::get().stop();
}

TEST(LePlayer, EarbudsComingBackDoNotStartWhatTheListenerPaused) {
  earbudsWorld(1);
  const std::string book = "/audiobooks/Paused First";
  Storage.put(book + "/01 One.mp3", longMp3(32));
  ASSERT_TRUE(Player::get().playBook(book.c_str()));
  run(3000, true);
  Player::get().pause();
  run(500, true);
  link().drop();
  run(1000, true);
  link().comeBack();
  run(2500, true);
  audio::NowPlaying np;
  Player::get().snapshot(np);
  EXPECT_EQ(np.state, audio::PlayState::Paused);
  EXPECT_FALSE(hostlog::has("earbuds streaming: playing on"));
  // ... nor after a pause pressed while the earbuds were away.
  Player::get().resume();
  run(2000, true);
  link().drop();
  run(1000, true);
  Player::get().togglePause();  // a play pressed with no earbuds: nothing to play into, and the wait starts again
  run(500, true);
  Player::get().pause();
  link().comeBack();
  run(2500, true);
  Player::get().snapshot(np);
  EXPECT_NE(np.state, audio::PlayState::Playing);
  Player::get().stop();
}

TEST(LePlayer, EarbudsLetGoOnPurposeDoNotStartPlayingWhenTheyAreConnectedAgain) {
  earbudsWorld(1);
  const std::string book = "/audiobooks/Let Go";
  Storage.put(book + "/01 One.mp3", longMp3(32));
  ASSERT_TRUE(Player::get().playBook(book.c_str()));
  run(3000, true);
  link().disconnect();  // Disconnect, the wired output, sleep, Wi-Fi: the link does not count a stream of its own
  run(1000, true);
  audio::NowPlaying np;
  Player::get().snapshot(np);
  ASSERT_EQ(np.state, audio::PlayState::Paused);
  link().connect();  // Connect in Settings, then a stream somebody else started
  run(500, true);
  link().startStream();
  run(2000, true);
  ASSERT_NE(Output::get().leStream().lanes(), 0);
  Player::get().snapshot(np);
  EXPECT_EQ(np.state, audio::PlayState::Paused);
  Player::get().resume();  // play is what starts it
  run(1000, true);
  Player::get().snapshot(np);
  EXPECT_EQ(np.state, audio::PlayState::Playing);
  Player::get().stop();
}

TEST(LePlayer, APlayWithNoEarbudsConnectedStartsWhenTheLinkHasFoundThem) {
  earbudsWorld(1, false);
  link().setPlayConnects(true);  // as the radio link: a play looks for the earbuds
  const std::string book = "/audiobooks/Cold Start";
  Storage.put(book + "/01 One.mp3", longMp3(32));
  Player::get().playBook(book.c_str());
  run(200, true);
  audio::NowPlaying np;
  Player::get().snapshot(np);
  EXPECT_NE(np.state, audio::PlayState::Playing);
  EXPECT_TRUE(hostlog::has("earbuds not connected: looking for them"));
  run(2500, true);  // 300 ms to connect, 200 ms to start the stream, then the player goes on by itself
  Player::get().snapshot(np);
  EXPECT_EQ(np.state, audio::PlayState::Playing);
  EXPECT_TRUE(hostlog::has("earbuds streaming: playing on"));
  EXPECT_GE(np.positionMs, 1000u);
  Player::get().stop();
}

TEST(LePlayer, BackToUsbEarphonesTheyPlayAsBefore) {
  earbudsWorld(1);
  Engine::get().play(kLongMp3, 0, 1.0f, true);
  run(1000);
  Player::get().setOutputRoute(OutputRoute::Usb);
  EXPECT_FALSE(Output::get().leStream().lanes());  // the earbuds were let go
  resetWorld();
  const uint32_t played0 = Output::get().bytesPlayed();
  Engine::get().play(kLongMp3, 0, 1.0f, true);
  run(2000);
  EXPECT_GT(Output::get().sim().playedFrames, 40000u);
  EXPECT_NEAR(status().positionMs, playedMsSince(played0, 48000), 60);
  EXPECT_EQ(audio::settings().output, 0);
}

// c.9.6 (c5.log crash): the route switch stops the engine, and when nothing is loaded the route changes before the
// decoder handles the stop, so the decoder's flush (and the stop, close and running calls around it) run on the new
// route. Every one of them must be safe on each route, idle or playing, in both directions, whichever output was used.
// (On the Picco the crash was the USB-C output's lock not existing before its first start; that lock is now made on
// first use - device code, which the host build does not compile; this test covers the sequences.)
TEST(LeRoute, SwitchingBothWaysIdleOrPlayingThenFlushStopCloseOnTheNewRoute) {
  auto everyCall = [] {
    Output& out = Output::get();
    out.flushRing();
    out.setRunning(false, 0);
    out.closeStream();
    out.flushRing();
    run(50, true);
  };
  // USB-C used, then the earbuds idle (the earbuds output never started before), then back.
  resetWorld();
  everyCall();
  Player::get().setOutputRoute(OutputRoute::LeAudio);
  EXPECT_EQ(Output::get().route(), OutputRoute::LeAudio);
  everyCall();
  Player::get().setOutputRoute(OutputRoute::Usb);
  EXPECT_EQ(Output::get().route(), OutputRoute::Usb);
  everyCall();
  // The earbuds playing, then USB-C with the engine still holding the item (the stop is handled after the switch).
  earbudsWorld(2);
  Engine::get().play(kLongMp3, 0, 1.0f, true);
  run(600, true);
  Output::get().setRoute(OutputRoute::Usb);  // the route first, as when nothing waited for the stop
  Engine::get().stop();
  run(200, true);
  everyCall();
  EXPECT_FALSE(Output::get().running());
  // ...and back to the earbuds, the same way round, then USB-C playing again as before.
  Output::get().setRoute(OutputRoute::LeAudio);
  Engine::get().stop();
  run(200, true);
  everyCall();
  resetWorld();
  const uint32_t played0 = Output::get().bytesPlayed();
  Engine::get().play(kLongMp3, 0, 1.0f, true);
  run(1500);
  EXPECT_GT(Output::get().bytesPlayed(), played0);
  Player::get().stop();
}

TEST(LeVolume, PercentAndBudStepsMapBothWays) {
  EXPECT_EQ(le::vcsFromPercent(0), 0);
  EXPECT_EQ(le::vcsFromPercent(100), 255);
  EXPECT_EQ(le::vcsFromPercent(16), 41);
  EXPECT_EQ(le::percentFromVcs(le::kFirstVolumeMax), 16);  // the link's low first write is 16 %
  for (int p = 0; p <= 100; p++) EXPECT_EQ(le::percentFromVcs(le::vcsFromPercent(p)), p);
  // A 5 % key step is about 13/255: close to the bud's own gesture step of 16.
  EXPECT_NEAR(le::vcsFromPercent(25) - le::vcsFromPercent(20), 13, 1);
}

// c.9.6 (L5): Settings › Audio's one status line.
TEST(LeStatusLine, TheLineFollowsBothBudsAndNamesTheOneThatPlays) {
  using audio::LeBudState;
  using audio::LeLine;
  using audio::LeLinkStatus;
  using audio::leStatusLine;
  LeLinkStatus st;
  EXPECT_EQ(leStatusLine(st), LeLine::Unavailable);  // no link, or the radio refused
  st.available = true;
  EXPECT_EQ(leStatusLine(st), LeLine::NotConnected);
  st.bud[0].state = LeBudState::Searching;
  EXPECT_EQ(leStatusLine(st), LeLine::Looking);
  st.bud[0].state = LeBudState::Securing;
  EXPECT_EQ(leStatusLine(st), LeLine::Connecting);
  st.bud[0].state = LeBudState::Starting;  // the stream is not on yet
  EXPECT_EQ(leStatusLine(st), LeLine::Connecting);
  st.bud[0].state = LeBudState::Streaming;
  st.bud[0].rank = 1;
  st.bud[1].state = LeBudState::Searching;  // the right one still being looked for
  EXPECT_EQ(leStatusLine(st), LeLine::ConnectedLeft);
  st.bud[1].state = LeBudState::Configuring;
  EXPECT_EQ(leStatusLine(st), LeLine::ConnectedLeft);
  st.bud[1].state = LeBudState::Streaming;
  st.bud[1].rank = 2;
  EXPECT_EQ(leStatusLine(st), LeLine::Connected);
  // The right bud alone, in the left slot (its rank says which it is).
  st.bud[0].rank = 2;
  st.bud[1].state = LeBudState::Absent;
  EXPECT_EQ(leStatusLine(st), LeLine::ConnectedRight);
  // ... in the right slot with no rank read: the slot decides.
  st.bud[0].state = LeBudState::Absent;
  st.bud[1].state = LeBudState::Streaming;
  st.bud[1].rank = 0;
  EXPECT_EQ(leStatusLine(st), LeLine::ConnectedRight);
  // A single device names no side, whether the screen or the link says it is one (c.9.6, L6).
  EXPECT_EQ(leStatusLine(st, true), LeLine::Connected);
  st.single = true;
  EXPECT_EQ(leStatusLine(st), LeLine::Connected);
  st.single = false;
  // Set up but not streaming is connected; a failure with nothing else going on says so.
  st.bud[1].state = LeBudState::Connected;
  EXPECT_EQ(leStatusLine(st, true), LeLine::Connected);
  st.bud[1].state = LeBudState::Failed;
  EXPECT_EQ(leStatusLine(st), LeLine::Failed);
  st.bud[0].state = LeBudState::Searching;  // trying again beats the old failure
  EXPECT_EQ(leStatusLine(st), LeLine::Looking);
}

// c.9.7: a Connect that cannot go ahead says why under the line (c.9.6 kept every reason on serial, and a Connect after
// Wi-Fi, or behind a busy radio, looked like a dead button).
TEST(LeStatusLine, TheReasonUnderTheLineSaysWhyAConnectCannotGoAhead) {
  using audio::LeBudState;
  using audio::LeLine;
  using audio::leStatusLine;
  using audio::leStatusReason;
  audio::LeLinkStatus st;
  st.available = false;
  snprintf(st.why, sizeof(st.why), "Wi-Fi was on: restart the Picco to connect");
  EXPECT_EQ(leStatusLine(st), LeLine::Unavailable);
  EXPECT_STREQ(leStatusReason(st, leStatusLine(st)), "Wi-Fi was on: restart the Picco to connect");
  st.available = true;
  snprintf(st.why, sizeof(st.why), "Busy: connecting the earbuds");
  EXPECT_EQ(leStatusLine(st), LeLine::NotConnected);
  EXPECT_STREQ(leStatusReason(st, leStatusLine(st)), "Busy: connecting the earbuds");
  st.why[0] = 0;
  EXPECT_STREQ(leStatusReason(st, leStatusLine(st)), "");  // nothing to explain
  st.bud[1].state = LeBudState::Failed;
  snprintf(st.bud[1].detail, sizeof(st.bud[1].detail), "not found: open the case, buds inside");
  EXPECT_EQ(leStatusLine(st), LeLine::Failed);
  EXPECT_STREQ(leStatusReason(st, leStatusLine(st)), "not found: open the case, buds inside");
  st.bud[0].state = LeBudState::Streaming;
  st.bud[0].volumeSet = true;
  EXPECT_EQ(leStatusLine(st), LeLine::ConnectedLeft);
  EXPECT_STREQ(leStatusReason(st, leStatusLine(st)), "");  // playing: no reason shown
  // 4b: connected, but the last play was refused for memory: the line says so until a play is started
  snprintf(st.startRefused, sizeof(st.startRefused), "Not enough memory to play (12 of 20 KB free)");
  EXPECT_STREQ(leStatusReason(st, leStatusLine(st)), "Not enough memory to play (12 of 20 KB free)");
  st.startRefused[0] = 0;
  EXPECT_STREQ(leStatusReason(st, leStatusLine(st)), "");
  st.bud[0].state = LeBudState::Connecting;
  snprintf(st.why, sizeof(st.why), "Bluetooth stopped answering: restart the Picco");
  EXPECT_EQ(leStatusLine(st), LeLine::Connecting);
  EXPECT_STREQ(leStatusReason(st, leStatusLine(st)), "Bluetooth stopped answering: restart the Picco");
}

// 4c: the short words of Settings > Audio's earbuds rows.
TEST(LeStatusLine, WifiReconnectingAndGivingUpHaveTheirOwnLines) {
  using audio::LeBudState;
  using audio::LeLine;
  using audio::LeReconnect;
  using audio::leStatusLine;
  audio::LeLinkStatus st;
  st.available = false;
  st.wifi = true;
  EXPECT_EQ(leStatusLine(st), LeLine::WifiOff);
  st.wifi = false;
  st.available = true;
  st.reconnect = LeReconnect::Looking;  // both gone, waiting for the next try
  EXPECT_EQ(leStatusLine(st), LeLine::Reconnecting);
  st.bud[0].state = LeBudState::Searching;  // ... and during a try
  EXPECT_EQ(leStatusLine(st), LeLine::Reconnecting);
  st.bud[0].state = LeBudState::Configuring;
  EXPECT_EQ(leStatusLine(st), LeLine::Reconnecting);
  st.bud[0].state = LeBudState::Streaming;  // one is back: it is named, the other is still looked for
  st.bud[0].rank = 1;
  EXPECT_EQ(leStatusLine(st), LeLine::ConnectedLeft);
  st.bud[0].state = LeBudState::Absent;
  st.reconnect = LeReconnect::GaveUp;
  EXPECT_EQ(leStatusLine(st), LeLine::Lost);
  st.bud[0].state = LeBudState::Searching;  // asked for again
  EXPECT_EQ(leStatusLine(st), LeLine::Looking);
}

TEST(LeStatusLine, EachSideInAWordAndTheHintUnderTheLine) {
  using audio::LeBudState;
  using audio::LeBudWord;
  using audio::LeHint;
  using audio::LeLine;
  using audio::LeReconnect;
  using audio::LeRowAction;
  using audio::leBudWord;
  using audio::leRowAction;
  using audio::leStatusHint;
  using audio::leStatusLine;
  audio::LeLinkStatus st;
  st.available = true;
  EXPECT_EQ(leStatusHint(st, leStatusLine(st)), LeHint::None);
  EXPECT_EQ(leRowAction(leStatusLine(st)), LeRowAction::Connect);
  st.wifiStopped = true;
  EXPECT_EQ(leStatusHint(st, leStatusLine(st)), LeHint::WifiStopped);
  st.wifiStopped = false;
  st.bud[0].state = LeBudState::Searching;
  EXPECT_EQ(leRowAction(leStatusLine(st)), LeRowAction::Cancel);
  EXPECT_EQ(leStatusHint(st, leStatusLine(st)), LeHint::Sides);
  EXPECT_EQ(leBudWord(st, 0), LeBudWord::Searching);
  EXPECT_EQ(leBudWord(st, 1), LeBudWord::NotConnected);
  // The right bud alone in the left slot, the left one being looked for.
  st.bud[0].state = LeBudState::Streaming;
  st.bud[0].rank = 2;
  st.reconnect = LeReconnect::Looking;
  EXPECT_EQ(leStatusLine(st), LeLine::ConnectedRight);
  EXPECT_EQ(leRowAction(leStatusLine(st)), LeRowAction::Disconnect);
  EXPECT_EQ(audio::leRightLane(st), 0);
  EXPECT_EQ(audio::leLeftLane(st), 1);
  EXPECT_EQ(leBudWord(st, audio::leRightLane(st)), LeBudWord::Playing);
  EXPECT_EQ(leBudWord(st, audio::leLeftLane(st)), LeBudWord::Searching);
  st.reconnect = LeReconnect::GaveUp;
  EXPECT_EQ(leBudWord(st, audio::leLeftLane(st)), LeBudWord::NotFound);
  EXPECT_EQ(leStatusHint(st, leStatusLine(st)), LeHint::Sides);
  snprintf(st.startRefused, sizeof(st.startRefused), "Not enough memory to play (12 of 20 KB free)");
  EXPECT_EQ(leStatusHint(st, leStatusLine(st)), LeHint::LowMemory);
  st.startRefused[0] = 0;
  // Nothing left and the reconnect stopped: what to do about it.
  st.bud[0].state = LeBudState::Absent;
  EXPECT_EQ(leStatusLine(st), LeLine::Lost);
  EXPECT_EQ(leStatusHint(st, leStatusLine(st)), LeHint::OpenCase);
  EXPECT_EQ(leRowAction(leStatusLine(st)), LeRowAction::Connect);
  st.reconnect = LeReconnect::Looking;
  EXPECT_EQ(leRowAction(leStatusLine(st)), LeRowAction::Cancel);
  // A single device has no sides to name.
  st.reconnect = LeReconnect::None;
  st.single = true;
  st.bud[0].state = LeBudState::Streaming;
  EXPECT_EQ(leStatusHint(st, leStatusLine(st)), LeHint::None);
  st.stuck = true;
  EXPECT_EQ(leStatusHint(st, leStatusLine(st)), LeHint::Stuck);
}

// c.9.7: the route trace keeps the last lines in /audio-trace.txt; the first write of a start moves the previous
// start's file to /audio-trace.prev.txt, so the session before a crash restart can still be read.
TEST(RouteTrace, TheLastLinesGoToTheCardAndThePreviousStartIsKept) {
  audio::log::flush();  // what earlier tests traced
  Storage.reset();
  audio::log::traceNewStartForTest();
  const std::string old = "[AUDIO] 1.000 route: the session before\n";
  Storage.put("/audio-trace.txt", std::vector<uint8_t>(old.begin(), old.end()));
  for (int i = 0; i < audio::log::kTraceLines + 5; i++) audio::log::trace("route: line %d", i);
  audio::log::line("an ordinary line stays out of the trace");
  audio::log::flush();
  std::vector<uint8_t> prev, now;
  ASSERT_TRUE(Storage.get("/audio-trace.prev.txt", prev));
  EXPECT_EQ(std::string(prev.begin(), prev.end()), old);
  ASSERT_TRUE(Storage.get("/audio-trace.txt", now));
  const std::string text(now.begin(), now.end());
  EXPECT_EQ(text.find("route: line 4\n"), std::string::npos);  // the oldest five fell out of the ring
  EXPECT_NE(text.find("route: line 5\n"), std::string::npos);
  EXPECT_NE(text.find("route: line 44\n"), std::string::npos);
  EXPECT_EQ(text.find("ordinary"), std::string::npos);
  EXPECT_LT(text.find("route: line 5\n"), text.find("route: line 44\n"));  // oldest first
  // Written again only when a line came; a second start's rotation happens once per start (static here).
  const int changesBefore = Storage.changes();
  audio::log::flush();  // nothing new
  EXPECT_EQ(Storage.changes(), changesBefore);
  audio::log::trace("route: one more");
  audio::log::flush();
  ASSERT_TRUE(Storage.get("/audio-trace.txt", now));
  EXPECT_NE(std::string(now.begin(), now.end()).find("route: one more"), std::string::npos);
  ASSERT_TRUE(Storage.get("/audio-trace.prev.txt", prev));
  EXPECT_EQ(std::string(prev.begin(), prev.end()), old);
}

// 6p round 7: a fresh start (no settings file) plays on the earbuds; a reader that saved a choice keeps it.
TEST(AudioSettingsDefault, AFreshStartUsesTheEarbudsASavedChoiceStays) {
  EXPECT_EQ(audio::AudioSettings{}.output, 1);
  // In this build both routes exist, so the default is the earbuds' route.
  ASSERT_TRUE(Output::routeAvailable(OutputRoute::LeAudio) && Output::routeAvailable(OutputRoute::Usb));
  EXPECT_TRUE(Output::earbudsFor(audio::AudioSettings{}.output));
  // A saved USB-C choice is read back as it was.
  Storage.reset();
  audio::settings().output = 0;
  audio::saveSettings();
  audio::settings().output = 1;
  audio::loadSettings();
  EXPECT_EQ(audio::settings().output, 0);
  EXPECT_FALSE(Output::earbudsFor(audio::settings().output));
  // And a saved earbuds choice too.
  audio::settings().output = 1;
  audio::saveSettings();
  audio::settings().output = 0;
  audio::loadSettings();
  EXPECT_EQ(audio::settings().output, 1);
  resetWorld();
}
