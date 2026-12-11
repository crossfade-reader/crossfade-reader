#include <gtest/gtest.h>

#include <atomic>
#include <cmath>
#include <thread>
#include <vector>

#include "TestUtil.h"

using namespace audio;
using namespace audiotest;

// ---- RingBuffer ----
TEST(RingBuffer, BasicAndWraparound) {
  uint8_t mem[10];
  RingBuffer rb;
  rb.init(mem, sizeof(mem));
  EXPECT_EQ(rb.available(), 0u);
  EXPECT_EQ(rb.space(), 10u);
  uint8_t in[16], out[16];
  for (int i = 0; i < 16; i++) in[i] = static_cast<uint8_t>(i + 1);
  EXPECT_EQ(rb.write(in, 7), 7u);
  EXPECT_EQ(rb.read(out, 4), 4u);
  EXPECT_EQ(out[3], 4);
  EXPECT_EQ(rb.write(in + 7, 7), 7u);  // wraps
  EXPECT_EQ(rb.available(), 10u);
  EXPECT_EQ(rb.space(), 0u);
  EXPECT_EQ(rb.write(in, 1), 0u);  // full: the whole capacity is usable
  EXPECT_EQ(rb.read(out, 16), 10u);
  for (int i = 0; i < 10; i++) EXPECT_EQ(out[i], i + 5);
  EXPECT_EQ(rb.read(out, 1), 0u);
  rb.write(in, 3);
  rb.clear();
  EXPECT_EQ(rb.available(), 0u);
}

TEST(RingBuffer, DefaultConstructibleMember) {
  struct Holder {
    RingBuffer rb;
  } h;
  EXPECT_EQ(h.rb.write("x", 1), 0u);  // not initialised: nothing happens
  EXPECT_EQ(h.rb.available(), 0u);
  uint8_t mem[4];
  h.rb.init(mem, 4);
  EXPECT_EQ(h.rb.write("abcd", 4), 4u);
}

TEST(RingBuffer, SkipDropsUnreadBytesAcrossTheWrap) {
  uint8_t mem[8];
  RingBuffer rb;
  rb.init(mem, sizeof(mem));
  EXPECT_EQ(rb.skip(3), 0u);  // nothing to drop
  ASSERT_EQ(rb.write("abcdef", 6), 6u);
  uint8_t out[8];
  ASSERT_EQ(rb.read(out, 5), 5u);
  ASSERT_EQ(rb.write("ghijkl", 6), 6u);  // wraps
  EXPECT_EQ(rb.skip(4), 4u);             // f g h i
  EXPECT_EQ(rb.available(), 3u);
  ASSERT_EQ(rb.read(out, 3), 3u);
  EXPECT_EQ(memcmp(out, "jkl", 3), 0);
  ASSERT_EQ(rb.write("mn", 2), 2u);
  EXPECT_EQ(rb.skip(100), 2u);  // never more than is there
  EXPECT_EQ(rb.available(), 0u);
  EXPECT_EQ(rb.space(), 8u);
}

TEST(RingBuffer, CounterWrapAroundManyCycles) {
  uint8_t mem[7];
  RingBuffer rb;
  rb.init(mem, sizeof(mem));
  uint8_t v = 0, expect = 0;
  for (int i = 0; i < 100000; i++) {
    uint8_t in[5];
    for (int k = 0; k < 5; k++) in[k] = v++;
    ASSERT_EQ(rb.write(in, 5), 5u);
    uint8_t out[5];
    ASSERT_EQ(rb.read(out, 5), 5u);
    for (int k = 0; k < 5; k++) ASSERT_EQ(out[k], expect++);
  }
}

TEST(RingBuffer, TwoThreadStress) {
  static uint8_t mem[1021];  // odd size on purpose
  RingBuffer rb;
  rb.init(mem, sizeof(mem));
  constexpr uint32_t kTotal = 4u * 1000 * 1000;
  std::atomic<bool> bad{false};
  std::thread producer([&] {
    uint32_t sent = 0;
    uint8_t buf[300];
    while (sent < kTotal) {
      uint32_t n = 1 + (sent * 7u) % 299u;
      if (n > kTotal - sent) n = kTotal - sent;
      for (uint32_t i = 0; i < n; i++) buf[i] = static_cast<uint8_t>((sent + i) * 31u);
      uint32_t off = 0;
      while (off < n) {
        const uint32_t w = rb.write(buf + off, n - off);
        off += w;
        if (!w) std::this_thread::yield();
      }
      sent += n;
    }
  });
  uint32_t got = 0;
  uint8_t buf[257];
  while (got < kTotal) {
    const uint32_t r = rb.read(buf, sizeof(buf));
    if (!r) {
      std::this_thread::yield();
      continue;
    }
    for (uint32_t i = 0; i < r; i++)
      if (buf[i] != static_cast<uint8_t>((got + i) * 31u)) bad = true;
    got += r;
  }
  producer.join();
  EXPECT_FALSE(bad.load());
  EXPECT_EQ(got, kTotal);
  EXPECT_EQ(rb.available(), 0u);
}

// ---- Resampler ----
namespace {
std::vector<int16_t> sine(uint32_t rate, double hz, int frames, int ch, double amp = 12000) {
  std::vector<int16_t> v(static_cast<size_t>(frames) * ch);
  for (int i = 0; i < frames; i++)
    for (int c = 0; c < ch; c++)
      v[static_cast<size_t>(i) * ch + c] = static_cast<int16_t>(amp * std::sin(2 * M_PI * hz * i / rate));
  return v;
}
// Runs the resampler in odd-sized chunks.
std::vector<int16_t> resampleAll(Resampler& rs, const std::vector<int16_t>& in, int ch, int chunk) {
  std::vector<int16_t> out;
  std::vector<int16_t> tmp(static_cast<size_t>(rs.maxOutputFor(chunk) + 16) * ch);
  const int frames = static_cast<int>(in.size() / ch);
  for (int pos = 0; pos < frames;) {
    int n = frames - pos < chunk ? frames - pos : chunk;
    int used = 0;
    const int produced =
        rs.process(in.data() + static_cast<size_t>(pos) * ch, n, tmp.data(), static_cast<int>(tmp.size() / ch), &used);
    EXPECT_EQ(used, n);
    out.insert(out.end(), tmp.begin(), tmp.begin() + static_cast<size_t>(produced) * ch);
    pos += used;
  }
  return out;
}
}  // namespace

TEST(Resampler, SamePassThrough) {
  Resampler rs;
  rs.init(44100, 44100, 2);
  EXPECT_FALSE(rs.active());
  auto in = sine(44100, 440, 100, 2);
  std::vector<int16_t> out(200);
  int used = 0;
  EXPECT_EQ(rs.process(in.data(), 100, out.data(), 100, &used), 100);
  EXPECT_EQ(used, 100);
  EXPECT_TRUE(in == out);
}

TEST(Resampler, FrameCountsAndFrequencyPreserved) {
  struct Case {
    uint32_t in, out;
  };
  const Case cases[] = {{44100, 48000}, {48000, 44100}, {22050, 48000}, {8000, 48000},
                        {96000, 44100}, {32000, 44100}, {11025, 44100}};
  for (const Case& c : cases) {
    Resampler rs;
    rs.init(c.in, c.out, 1);
    EXPECT_TRUE(rs.active());
    const int inFrames = static_cast<int>(c.in);  // one second
    const double hz = 1000;
    auto in = sine(c.in, hz, inFrames, 1);
    auto out = resampleAll(rs, in, 1, 333);
    const double expected = static_cast<double>(c.out);
    EXPECT_NEAR(static_cast<double>(out.size()), expected, 6.0);
    const double est = zeroCrossHz(out.data() + 200, static_cast<int>(out.size()) - 400, 1, c.out);
    EXPECT_NEAR(est, hz, 6.0);
    // amplitude preserved
    int peak = 0;
    for (size_t i = 100; i + 100 < out.size(); i++) peak = std::max(peak, std::abs(static_cast<int>(out[i])));
    EXPECT_NEAR(peak, 12000, 400);
  }
}

TEST(Resampler, ChunkSizeDoesNotChangeOutput) {
  auto in = sine(44100, 700, 5000, 2);
  Resampler a, b;
  a.init(44100, 48000, 2);
  b.init(44100, 48000, 2);
  auto oa = resampleAll(a, in, 2, 5000);
  auto ob = resampleAll(b, in, 2, 37);
  ASSERT_EQ(oa.size(), ob.size());
  EXPECT_TRUE(oa == ob);
}

TEST(Resampler, OutputLimitedByCapacity) {
  Resampler rs;
  rs.init(8000, 48000, 1);
  auto in = sine(8000, 440, 800, 1);
  std::vector<int16_t> out;
  std::vector<int16_t> tmp(64);
  int pos = 0;
  int guard = 0;
  while (pos < 800 && guard++ < 10000) {
    int used = 0;
    const int n = rs.process(in.data() + pos, 800 - pos, tmp.data(), 64, &used);
    out.insert(out.end(), tmp.begin(), tmp.begin() + n);
    pos += used;
  }
  EXPECT_EQ(pos, 800);
  EXPECT_NEAR(static_cast<double>(out.size()), 4800.0, 6.0);
  const double est = zeroCrossHz(out.data() + 100, static_cast<int>(out.size()) - 200, 1, 48000);
  EXPECT_NEAR(est, 440.0, 6.0);
}

// ---- TimeStretch ----
TEST(TimeStretch, OutputDurationScalesWithSpeed) {
  const float speeds[] = {0.5f, 0.75f, 1.0f, 1.25f, 1.5f, 2.0f, 3.0f};
  for (float sp : speeds) {
    TimeStretch ts;
    ASSERT_TRUE(ts.init(44100, 1));
    ts.setSpeed(sp);
    EXPECT_NEAR(ts.speed(), sp, 1e-6);
    auto in = sine(44100, 220, 44100 * 4, 1);
    long total = 0;
    std::vector<int16_t> out(4096);
    for (size_t pos = 0; pos < in.size(); pos += 1000) {
      const int n = static_cast<int>(std::min<size_t>(1000, in.size() - pos));
      ts.write(in.data() + pos, n);
      int r;
      while ((r = ts.read(out.data(), 4096)) > 0) total += r;
    }
    ts.flush();
    int r;
    while ((r = ts.read(out.data(), 4096)) > 0) total += r;
    const double expected = in.size() / static_cast<double>(sp);
    EXPECT_NEAR(static_cast<double>(total), expected, expected * 0.04 + 2000);
  }
}

TEST(TimeStretch, PitchIsPreserved) {
  TimeStretch ts;
  ASSERT_TRUE(ts.init(44100, 1));
  ts.setSpeed(2.0f);
  auto in = sine(44100, 440, 44100 * 2, 1);
  std::vector<int16_t> all, out(4096);
  ts.write(in.data(), static_cast<int>(in.size()));
  ts.flush();
  int r;
  while ((r = ts.read(out.data(), 4096)) > 0) all.insert(all.end(), out.begin(), out.begin() + r);
  ASSERT_GT(all.size(), 20000u);
  const double hz = zeroCrossHz(all.data() + 5000, 20000, 1, 44100);
  EXPECT_NEAR(hz, 440.0, 25.0);
}

TEST(TimeStretch, ResetAndStereo) {
  TimeStretch ts;
  ASSERT_TRUE(ts.init(22050, 2));
  ts.setSpeed(1.5f);
  auto in = sine(22050, 300, 22050, 2);
  ts.write(in.data(), 22050);
  EXPECT_GT(ts.available(), 0);
  ts.reset();
  EXPECT_EQ(ts.available(), 0);
  EXPECT_NEAR(ts.speed(), 1.5, 1e-6);
  ts.setSpeed(9.0f);
  EXPECT_NEAR(ts.speed(), 3.0, 1e-6);
  ts.setSpeed(0.1f);
  EXPECT_NEAR(ts.speed(), 0.5, 1e-6);
}

TEST(ChooseOutputRate, Rules) {
  const uint32_t both[] = {44100, 48000};
  EXPECT_EQ(chooseOutputRate(44100, both, 2), 44100u);
  EXPECT_EQ(chooseOutputRate(48000, both, 2), 48000u);
  EXPECT_EQ(chooseOutputRate(22050, both, 2), 48000u);
  EXPECT_EQ(chooseOutputRate(96000, both, 2), 48000u);
  const uint32_t only44[] = {44100};
  EXPECT_EQ(chooseOutputRate(48000, only44, 1), 44100u);
  const uint32_t odd[] = {32000, 16000};
  EXPECT_EQ(chooseOutputRate(44100, odd, 2), 32000u);
  EXPECT_EQ(chooseOutputRate(44100, nullptr, 0), 44100u);
}

// ---- Pipeline ----
namespace {
// A decoder producing a sine: mono or stereo, given length.
class SineDecoder : public Decoder {
 public:
  SineDecoder(uint32_t rate, uint8_t ch, int frames, double hz) : rate_(rate), ch_(ch), total_(frames), hz_(hz) {}
  bool open(AudioFile*) override { return true; }
  int decode(int16_t* out, int maxFrames) override {
    int n = 0;
    while (n < maxFrames && pos_ < total_) {
      const int16_t v = static_cast<int16_t>(10000 * std::sin(2 * M_PI * hz_ * pos_ / rate_));
      for (int c = 0; c < ch_; c++) out[n * ch_ + c] = v;
      n++;
      pos_++;
    }
    return n;
  }
  uint32_t sampleRate() const override { return rate_; }
  uint8_t channels() const override { return ch_; }
  bool seekMs(uint32_t ms) override {
    pos_ = static_cast<int>(static_cast<uint64_t>(ms) * rate_ / 1000);
    return pos_ <= total_;
  }
  uint32_t positionMs() const override { return static_cast<uint32_t>(static_cast<uint64_t>(pos_) * 1000 / rate_); }
  uint32_t durationMs() const override { return static_cast<uint32_t>(static_cast<uint64_t>(total_) * 1000 / rate_); }

 private:
  uint32_t rate_;
  uint8_t ch_;
  int total_, pos_ = 0;
  double hz_;
};

std::vector<int16_t> drain(Pipeline& p) {
  std::vector<int16_t> all, buf(2 * 777);
  int n;
  while ((n = p.pull(buf.data(), 777)) > 0)
    all.insert(all.end(), buf.begin(), buf.begin() + static_cast<size_t>(n) * 2);
  return all;
}
}  // namespace

TEST(Pipeline, MonoResampledToStereo) {
  SineDecoder d(22050, 1, 22050 * 2, 800);
  Pipeline p;
  ASSERT_TRUE(p.open(&d, 48000));
  auto out = drain(p);
  const double frames = static_cast<double>(out.size() / 2);
  EXPECT_NEAR(frames, 96000.0, 40.0);
  for (size_t i = 1000; i < 2000; i++) ASSERT_EQ(out[2 * i], out[2 * i + 1]);
  EXPECT_NEAR(zeroCrossHz(out.data() + 2000, 40000, 2, 48000), 800.0, 8.0);
}

TEST(Pipeline, StereoPassThroughSameRate) {
  SineDecoder d(44100, 2, 10000, 1000);
  Pipeline p;
  ASSERT_TRUE(p.open(&d, 44100));
  auto out = drain(p);
  EXPECT_EQ(out.size(), 20000u);
}

TEST(Pipeline, SpeedChangesDuration) {
  SineDecoder d(44100, 2, 44100 * 4, 500);
  Pipeline p;
  ASSERT_TRUE(p.open(&d, 48000));
  p.setSpeed(2.0f);
  auto out = drain(p);
  const double frames = static_cast<double>(out.size() / 2);
  EXPECT_NEAR(frames, 48000.0 * 2, 48000.0 * 0.1);
  EXPECT_NEAR(zeroCrossHz(out.data() + 20000, 40000, 2, 48000), 500.0, 25.0);
}

TEST(Pipeline, SeekAndPosition) {
  SineDecoder d(44100, 2, 44100 * 10, 500);
  Pipeline p;
  ASSERT_TRUE(p.open(&d, 44100));
  std::vector<int16_t> buf(2 * 4410);
  ASSERT_EQ(p.pull(buf.data(), 4410), 4410);
  EXPECT_NEAR(static_cast<double>(p.sourcePositionMs()), 100.0, 130.0);
  ASSERT_TRUE(p.seekMs(5000));
  ASSERT_EQ(p.pull(buf.data(), 441), 441);
  EXPECT_NEAR(static_cast<double>(p.sourcePositionMs()), 5010.0, 60.0);
}

TEST(Pipeline, FadeInAndOut) {
  SineDecoder d(48000, 1, 48000, 440);
  Pipeline p;
  ASSERT_TRUE(p.open(&d, 48000));
  p.setSilent(true);
  EXPECT_TRUE(p.silent());
  p.fadeIn(100);  // 4800 frames
  std::vector<int16_t> buf(2 * 4800);
  ASSERT_EQ(p.pull(buf.data(), 4800), 4800);
  int early = 0, late = 0;
  for (int i = 0; i < 480; i++) early = std::max(early, std::abs(static_cast<int>(buf[2 * i])));
  for (int i = 4300; i < 4800; i++) late = std::max(late, std::abs(static_cast<int>(buf[2 * i])));
  EXPECT_LT(early, 1500);
  EXPECT_GT(late, 8000);
  EXPECT_FALSE(p.silent());
  p.pull(buf.data(), 4800);  // fully at unity now
  int mid = 0;
  for (int i = 0; i < 480; i++) mid = std::max(mid, std::abs(static_cast<int>(buf[2 * i])));
  EXPECT_NEAR(mid, 10000, 100);
  p.fadeOut(50);  // 2400 frames
  ASSERT_EQ(p.pull(buf.data(), 4800), 4800);
  int tail = 0;
  for (int i = 2600; i < 4800; i++) tail = std::max(tail, std::abs(static_cast<int>(buf[2 * i])));
  EXPECT_EQ(tail, 0);
  EXPECT_TRUE(p.silent());
}
