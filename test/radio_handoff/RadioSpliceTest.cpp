// 7a-28: a direct station opened again goes on where the ring left off (src/radio/RadioSplice.h). The case 7a-28
// measured: a second connection 3 s after the first repeats 89,861 bytes the first already had, then goes on.
// fixtures/direct_reopen_a_tail.bin (the last 4 KB the first connection sent) and direct_reopen_b_head.bin (the first
// 96 KB the second one sent) are synthetic MP3 frames at 128 kbit/s with pseudo-random payload, made by
// fixtures/make_reopen_fixtures.py (deterministic): no broadcast audio is kept in the repository.
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "radio/RadioSplice.h"

namespace splice = radio::splice;

namespace {

std::vector<uint8_t> readFixture(const char* name) {
  std::string path = __FILE__;
  path = path.substr(0, path.find_last_of('/') + 1) + "fixtures/" + name;
  std::vector<uint8_t> out;
  FILE* f = fopen(path.c_str(), "rb");
  if (!f) return out;
  uint8_t buf[4096];
  size_t n;
  while ((n = fread(buf, 1, sizeof(buf), f)) > 0) out.insert(out.end(), buf, buf + n);
  fclose(f);
  return out;
}

// Pseudo-random bytes (compressed sound looks like this): a fixed seed, so every run sees the same.
std::vector<uint8_t> noise(const size_t n, uint32_t seed) {
  std::vector<uint8_t> v(n);
  for (auto& b : v) {
    seed = seed * 1664525u + 1013904223u;
    b = static_cast<uint8_t>(seed >> 24);
  }
  return v;
}

// Feeds `in` in pieces of `step` bytes; what reaches the ring comes back.
std::vector<uint8_t> run(splice::Splice& s, const std::vector<uint8_t>& in, const size_t step) {
  std::vector<uint8_t> ring;
  const auto emit = [&ring](const uint8_t* p, const size_t n) { ring.insert(ring.end(), p, p + n); };
  for (size_t i = 0; i < in.size(); i += step) {
    const size_t n = in.size() - i < step ? in.size() - i : step;
    s.feed(in.data() + i, n, emit);
  }
  return ring;
}

// An ICY stream: after every `metaInt` sound bytes a length byte and that many 16-byte blocks of the station's words.
std::vector<uint8_t> withIcy(const std::vector<uint8_t>& sound, const size_t metaInt, const size_t firstLeft) {
  std::vector<uint8_t> out;
  size_t left = firstLeft;
  for (const uint8_t b : sound) {
    out.push_back(b);
    if (--left == 0) {
      out.push_back(1);  // 16 bytes of words
      for (int k = 0; k < 16; ++k) out.push_back(static_cast<uint8_t>("StreamTitle='x';"[k]));
      left = metaInt;
    }
  }
  return out;
}

// What RadioDevice.cpp directFeed() does: the words taken out, the sound handed on.
struct IcyStrip {
  size_t metaInt;
  size_t left;
  size_t words = 0;
  bool length = false;
  template <class Sound>
  void feed(const uint8_t* d, size_t n, Sound&& sound) {
    while (n > 0) {
      if (length) {
        words = static_cast<size_t>(d[0]) * 16;
        length = false;
        ++d;
        --n;
        if (words == 0) left = metaInt;
        continue;
      }
      if (words > 0) {
        const size_t take = n < words ? n : words;
        words -= take;
        d += take;
        n -= take;
        if (words == 0) left = metaInt;
        continue;
      }
      const size_t take = n < left ? n : left;
      sound(d, take);
      left -= take;
      d += take;
      n -= take;
      if (left == 0) length = true;
    }
  }
};

}  // namespace

TEST(RadioSplice, TheRealReopenGoesOnWhereItLeftOff) {
  const std::vector<uint8_t> a = readFixture("direct_reopen_a_tail.bin");
  const std::vector<uint8_t> b = readFixture("direct_reopen_b_head.bin");
  ASSERT_EQ(a.size(), 4096u);
  ASSERT_EQ(b.size(), 98304u);
  std::vector<uint8_t> hold(splice::capFor(16000, 1024 * 1024));
  for (const size_t step : {size_t{1460}, size_t{2048}, size_t{97}}) {  // TCP segments, the reader's chunk, odd
    splice::Splice s;
    s.arm(a.data(), a.size(), hold.data(), hold.size());
    ASSERT_TRUE(s.searching());
    const std::vector<uint8_t> ring = run(s, b, step);
    EXPECT_EQ(s.state(), splice::State::Matched);
    EXPECT_EQ(s.dropped(), 89861u);  // 5.6 s at 16 KB/s, as the captures showed
    ASSERT_EQ(ring.size(), b.size() - 89861u);
    EXPECT_TRUE(std::equal(ring.begin(), ring.end(), b.begin() + 89861));
  }
}

// The same frames, no overlap: the second connection's burst starts after what the first sent (a gap): all of it goes
// on, the frame headers that repeat every 418 bytes never taken for the probe.
TEST(RadioSplice, FramedSoundWithNoOverlapKeepsEverything) {
  const std::vector<uint8_t> a = readFixture("direct_reopen_a_tail.bin");
  const std::vector<uint8_t> b = readFixture("direct_reopen_b_head.bin");
  ASSERT_EQ(b.size(), 98304u);
  const std::vector<uint8_t> after(b.begin() + 89861, b.end());  // what follows the cut: nothing of `a` in it
  std::vector<uint8_t> hold(splice::capFor(16000, 1024 * 1024));
  splice::Splice s;
  s.arm(a.data(), a.size(), hold.data(), hold.size());
  std::vector<uint8_t> ring = run(s, after, 1460);
  EXPECT_NE(s.state(), splice::State::Matched);
  s.giveUp([&ring](const uint8_t* p, const size_t n) { ring.insert(ring.end(), p, p + n); });
  EXPECT_EQ(s.dropped(), 0u);
  EXPECT_EQ(ring, after);  // every byte, in order
}

// A first connection that sent less than the probe before it was cut: nothing to look for, the burst goes on whole.
TEST(RadioSplice, FramedSoundWithAShortTailIsNotSpliced) {
  const std::vector<uint8_t> a = readFixture("direct_reopen_a_tail.bin");
  const std::vector<uint8_t> b = readFixture("direct_reopen_b_head.bin");
  std::vector<uint8_t> hold(splice::capFor(16000, 1024 * 1024));
  splice::Splice s;
  s.arm(a.data() + a.size() - (splice::kProbeBytes - 1), splice::kProbeBytes - 1, hold.data(), hold.size());
  EXPECT_FALSE(s.searching());
  EXPECT_EQ(run(s, b, 2048), b);
}

TEST(RadioSplice, AMatchAtTheVeryStart) {
  const std::vector<uint8_t> before = noise(4096, 1);
  std::vector<uint8_t> after(before.end() - splice::kProbeBytes, before.end());  // the server sends the probe first
  const std::vector<uint8_t> next = noise(20000, 2);
  after.insert(after.end(), next.begin(), next.end());
  std::vector<uint8_t> hold(splice::kMaxBytes);
  splice::Splice s;
  s.arm(before.data(), before.size(), hold.data(), hold.size());
  const std::vector<uint8_t> ring = run(s, after, 2048);
  EXPECT_EQ(s.state(), splice::State::Matched);
  EXPECT_EQ(s.dropped(), splice::kProbeBytes);
  EXPECT_EQ(ring, next);
}

TEST(RadioSplice, AMatchDeepInsideTheBound) {
  const std::vector<uint8_t> stream = noise(400000, 3);
  // The ring holds the stream up to 150000; the new connection begins at 10000 (a 140,000-byte burst).
  std::vector<uint8_t> before(stream.begin(), stream.begin() + 150000);
  std::vector<uint8_t> after(stream.begin() + 10000, stream.end());
  std::vector<uint8_t> hold(splice::kMaxBytes);
  splice::Splice s;
  s.arm(before.data(), before.size(), hold.data(), hold.size());
  const std::vector<uint8_t> ring = run(s, after, 2048);
  EXPECT_EQ(s.state(), splice::State::Matched);
  EXPECT_EQ(s.dropped(), 140000u);
  EXPECT_TRUE(std::equal(ring.begin(), ring.end(), stream.begin() + 150000));
  EXPECT_EQ(ring.size(), stream.size() - 150000);
}

TEST(RadioSplice, NoOverlapKeepsEverything) {
  // The server sends less than we were away (a gap), or another listener's own encoding: all of it goes on, at the cap.
  const std::vector<uint8_t> before = noise(8192, 4);
  const std::vector<uint8_t> after = noise(100000, 5);
  std::vector<uint8_t> hold(splice::capFor(4000, 1024 * 1024));  // 16 s at 32 kbit/s: 64000 bytes
  ASSERT_EQ(hold.size(), 64000u);
  splice::Splice s;
  s.arm(before.data(), before.size(), hold.data(), hold.size());
  const std::vector<uint8_t> ring = run(s, after, 2048);
  EXPECT_EQ(s.state(), splice::State::NotFound);
  EXPECT_EQ(ring, after);  // every byte, in order
  EXPECT_EQ(s.dropped(), 0u);
}

TEST(RadioSplice, GivenUpWhenTheSoundInHandRunsLow) {
  const std::vector<uint8_t> before = noise(8192, 6);
  const std::vector<uint8_t> after = noise(30000, 7);
  std::vector<uint8_t> hold(splice::kMaxBytes);
  splice::Splice s;
  s.arm(before.data(), before.size(), hold.data(), hold.size());
  std::vector<uint8_t> ring = run(s, after, 2048);
  EXPECT_TRUE(ring.empty());  // held while it looks
  EXPECT_EQ(s.held(), after.size());
  s.giveUp([&ring](const uint8_t* p, const size_t n) { ring.insert(ring.end(), p, p + n); });
  EXPECT_EQ(s.state(), splice::State::GaveUp);
  EXPECT_EQ(ring, after);
  // After it, bytes go straight on.
  const std::vector<uint8_t> more = noise(100, 8);
  s.feed(more.data(), more.size(), [&ring](const uint8_t* p, const size_t n) { ring.insert(ring.end(), p, p + n); });
  EXPECT_EQ(ring.size(), after.size() + more.size());
}

TEST(RadioSplice, AMatchAcrossTwoReads) {
  const std::vector<uint8_t> stream = noise(60000, 9);
  std::vector<uint8_t> before(stream.begin(), stream.begin() + 30000);
  std::vector<uint8_t> after(stream.begin() + 20000, stream.end());
  // The probe (bytes 29872..29999 of the stream) sits at 9872..9999 of `after`: reads of 9900 split it.
  std::vector<uint8_t> hold(splice::kMaxBytes);
  splice::Splice s;
  s.arm(before.data(), before.size(), hold.data(), hold.size());
  const std::vector<uint8_t> ring = run(s, after, 9900);
  EXPECT_EQ(s.state(), splice::State::Matched);
  EXPECT_EQ(s.dropped(), 10000u);
  EXPECT_TRUE(std::equal(ring.begin(), ring.end(), stream.begin() + 30000));
}

TEST(RadioSplice, TheStationsWordsAreTakenOutFirst) {
  // The ring holds sound only; the new connection's words fall elsewhere (its own metaint count). Matched on the
  // sound after the words are taken out, the splice finds the place; on the raw bytes a block inside the probe would
  // hide it.
  const std::vector<uint8_t> stream = noise(120000, 10);
  std::vector<uint8_t> before(stream.begin(), stream.begin() + 50000);
  const std::vector<uint8_t> soundAfter(stream.begin() + 30000, stream.end());
  const size_t metaInt = 8192;
  const std::vector<uint8_t> wire = withIcy(soundAfter, metaInt, /*firstLeft=*/19950);  // a block inside the probe
  std::vector<uint8_t> hold(splice::kMaxBytes);
  splice::Splice s;
  s.arm(before.data(), before.size(), hold.data(), hold.size());
  std::vector<uint8_t> ring;
  const auto toRing = [&ring](const uint8_t* p, const size_t n) { ring.insert(ring.end(), p, p + n); };
  IcyStrip strip{metaInt, 19950};
  for (size_t i = 0; i < wire.size(); i += 2048) {
    const size_t n = wire.size() - i < 2048 ? wire.size() - i : 2048;
    strip.feed(wire.data() + i, n, [&](const uint8_t* p, const size_t k) { s.feed(p, k, toRing); });
  }
  EXPECT_EQ(s.state(), splice::State::Matched);
  EXPECT_EQ(s.dropped(), 20000u);
  EXPECT_EQ(ring.size(), stream.size() - 50000);
  EXPECT_TRUE(std::equal(ring.begin(), ring.end(), stream.begin() + 50000));
  // The raw bytes, words in them, would not match where the block cuts the probe.
  splice::Splice raw;
  std::vector<uint8_t> hold2(splice::kMaxBytes);
  raw.arm(before.data(), before.size(), hold2.data(), hold2.size());
  run(raw, wire, 2048);
  EXPECT_NE(raw.state(), splice::State::Matched);
}

TEST(RadioSplice, NothingToSpliceOnAFirstOpen) {
  // A first open has nothing in the ring (no probe) and a station in pieces never arms it: bytes go straight on.
  splice::Splice s;
  std::vector<uint8_t> hold(splice::kMaxBytes);
  s.arm(nullptr, 0, hold.data(), hold.size());
  EXPECT_FALSE(s.searching());
  const std::vector<uint8_t> in = noise(5000, 11);
  EXPECT_EQ(run(s, in, 2048), in);
  const std::vector<uint8_t> shortProbe = noise(splice::kProbeBytes - 1, 12);
  s.arm(shortProbe.data(), shortProbe.size(), hold.data(), hold.size());
  EXPECT_FALSE(s.searching());
  EXPECT_EQ(splice::capFor(16000, 100000), 100000u);  // never more than the ring can take at once
  EXPECT_EQ(splice::capFor(40000, 1024 * 1024), splice::kMaxBytes);
}
