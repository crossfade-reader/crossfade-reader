// Real files (tiny encodes of one chirp): tags, chapters, decoding end to end and seeking.
#include <gtest/gtest.h>

#include <cmath>
#include <string>
#include <vector>

#include "AacCodecDouble.h"
#include "TestUtil.h"

using namespace audio;
using namespace audiotest;

namespace {

struct Decoded {
  uint32_t rate = 0;
  uint8_t ch = 0;
  uint32_t durationMs = 0;
  uint64_t frames = 0;
  std::vector<int16_t> pcm;  // interleaved, whole file
  bool ok = false;
};

Decoded decodeAll(const char* name, Format fmt) {
  Decoded d;
  StdioFile f(fixture(name).c_str());
  if (!f.isOpen()) return d;
  Decoder* dec = makeDecoder(fmt);
  if (!dec) return d;
  if (!dec->open(&f)) {
    destroyDecoder(dec);
    return d;
  }
  d.rate = dec->sampleRate();
  d.ch = dec->channels();
  d.durationMs = dec->durationMs();
  std::vector<int16_t> buf(777u * 2);
  uint32_t lastPos = 0;
  for (;;) {
    const uint32_t pos = dec->positionMs();
    EXPECT_GE(pos + 2, lastPos);  // never goes backwards while playing
    lastPos = pos;
    const int n = dec->decode(buf.data(), 777);
    if (n <= 0) break;
    d.frames += static_cast<uint64_t>(n);
    d.pcm.insert(d.pcm.end(), buf.begin(), buf.begin() + static_cast<size_t>(n) * d.ch);
  }
  destroyDecoder(dec);
  d.ok = true;
  return d;
}

// Seeks to `ms`, decodes, and checks that the audio really is from there. MP3 and FLAC: the chirp tells the time. AAC
// is decoded by the test double (AacCodecDouble.h), which has no chirp: there the check is the position, the frame
// count, and that the double was restarted by the seek and the priming unit before the target was skipped.
void checkSeek(const char* name, Format fmt, uint32_t ms, uint32_t chirpDurMs, uint32_t posTolMs, uint32_t audioTolMs) {
  StdioFile f(fixture(name).c_str());
  Decoder* dec = makeDecoder(fmt);
  ASSERT_TRUE(dec != nullptr);
  ASSERT_TRUE(dec->open(&f));
  ASSERT_TRUE(dec->seekMs(ms));
  const int64_t pos = dec->positionMs();
  EXPECT_LE(std::abs(pos - static_cast<int64_t>(ms)), static_cast<int64_t>(posTolMs));
  const uint8_t ch = dec->channels();
  const uint32_t rate = dec->sampleRate();
  std::vector<int16_t> buf(2048u * 2);
  int got = 0;
  while (got < 1536) {
    const int n = dec->decode(buf.data() + static_cast<size_t>(got) * ch, 1536 - got);
    if (n <= 0) break;
    got += n;
  }
  ASSERT_EQ(got, 1536);
  if (fmt == Format::Mp4Aac) {
    // The decoder restarts one unit early and discards it: from a seek past the first unit the first sample heard is
    // from unit 1 (counted since the flush), from a seek to the start it is from unit 0.
    EXPECT_EQ(buf[0], aacDoubleSampleValue(ms < 100 ? 0 : 1));
    destroyDecoder(dec);
    return;
  }
  if (ms < 100) {  // the start of an encode is silence/ramp (encoder delay): only the position is meaningful
    destroyDecoder(dec);
    return;
  }
  // skip the first 256 frames (codec ramp-up), measure 1024
  const double hz = zeroCrossHz(buf.data() + 256 * ch, 1024, ch, rate);
  // the frequency is measured over samples 256..1280 of the window, centred ~768 samples after pos
  EXPECT_NEAR(chirpPositionMs(hz, chirpDurMs), static_cast<double>(pos) + 768.0 * 1000 / rate,
              static_cast<double>(audioTolMs));
  destroyDecoder(dec);
}

Bytes slice(const Bytes& b, uint64_t off, uint32_t len) {
  if (off + len > b.size()) return {};
  return Bytes(b.begin() + static_cast<long>(off), b.begin() + static_cast<long>(off + len));
}

}  // namespace

// ---- MP3 ----
TEST(FixtureMp3, TagsChaptersAndCoverFromId3v2) {
  StdioFile f(fixture("tagged_xing_44k_st.mp3").c_str());
  ASSERT_TRUE(f.isOpen());
  TrackInfo t;
  Chapter ch[8];
  int n = -1;
  ASSERT_TRUE(readTrackInfo(f, Format::Mp3, t, ch, 8, n));
  EXPECT_EQ(t.sampleRate, 44100u);
  EXPECT_EQ(t.channels, 2);
  EXPECT_NEAR(static_cast<double>(t.durationMs), 1600.0, 60.0);
  EXPECT_EQ(t.bitrateKbps >= 56 && t.bitrateKbps <= 72, true);
  EXPECT_STREQ(t.title, "Sweep \xC3\xA9tude \xE2\x98\x83");
  EXPECT_STREQ(t.artist, "Jos\xC3\xA9 Mu\xC3\xB1oz");
  EXPECT_STREQ(t.albumArtist, "Various Chirps");
  EXPECT_STREQ(t.album, "Chirp Sessions");
  EXPECT_STREQ(t.genre, "Rock");
  EXPECT_EQ(t.trackNo, 3);
  EXPECT_EQ(t.trackTotal, 12);
  EXPECT_EQ(t.discNo, 1);
  EXPECT_EQ(t.year, 2019);
  ASSERT_EQ(static_cast<int>(t.coverType), static_cast<int>(CoverType::Jpeg));
  Bytes file = readFile(fixture("tagged_xing_44k_st.mp3"));
  Bytes jpg = readFile(fixture("cover.jpg"));
  EXPECT_EQ(t.coverLength, static_cast<uint32_t>(jpg.size()));
  EXPECT_TRUE(slice(file, t.coverOffset, t.coverLength) == jpg);
  ASSERT_EQ(n, 3);
  EXPECT_EQ(ch[0].startMs, 0u);
  EXPECT_STREQ(ch[0].title, "Intro");
  EXPECT_EQ(ch[1].startMs, 600u);
  EXPECT_STREQ(ch[1].title, "Middle \xC3\xA9");
  EXPECT_EQ(ch[2].startMs, 1100u);
  EXPECT_STREQ(ch[2].title, "End");
  // maxChapters limits the output
  int n2 = -1;
  Chapter one[1];
  ASSERT_TRUE(readTrackInfo(f, Format::Mp3, t, one, 1, n2));
  EXPECT_EQ(n2, 1);
  int n3 = -1;
  ASSERT_TRUE(readTrackInfo(f, Format::Mp3, t, nullptr, 0, n3));
  EXPECT_EQ(n3, 0);
}

TEST(FixtureMp3, DecodeEndToEndAndSeek) {
  Decoded d = decodeAll("tagged_xing_44k_st.mp3", Format::Mp3);
  ASSERT_TRUE(d.ok);
  EXPECT_EQ(d.rate, 44100u);
  EXPECT_EQ(d.ch, 2);
  EXPECT_NEAR(static_cast<double>(d.durationMs), 1600.0, 60.0);
  EXPECT_NEAR(static_cast<double>(d.frames) * 1000 / 44100, 1600.0, 60.0);
  // the chirp's frequency at the start is ~300 Hz
  EXPECT_NEAR(zeroCrossHz(d.pcm.data() + 2 * 3000, 4000, 2, 44100), 300 + 3000 * (3000 + 2000) / 44100.0 / 1.6, 160.0);
  checkSeek("tagged_xing_44k_st.mp3", Format::Mp3, 800, 1600, 30, 150);  // Xing TOC
  checkSeek("tagged_xing_44k_st.mp3", Format::Mp3, 0, 1600, 30, 120);
  checkSeek("tagged_xing_44k_st.mp3", Format::Mp3, 1200, 1600, 30, 150);
}

TEST(FixtureMp3, Mono22kWithId3v1CbrEstimate) {
  StdioFile f(fixture("cbr_22k_mono_v1.mp3").c_str());
  TrackInfo t;
  Chapter ch[2];
  int n = -1;
  ASSERT_TRUE(readTrackInfo(f, Format::Mp3, t, ch, 2, n));
  EXPECT_EQ(t.sampleRate, 22050u);
  EXPECT_EQ(t.channels, 1);
  EXPECT_EQ(n, 0);
  EXPECT_NEAR(static_cast<double>(t.durationMs), 1600.0, 90.0);  // CBR estimate from the audio byte length
  EXPECT_EQ(t.bitrateKbps, 24u);
  EXPECT_STREQ(t.title, "Mono Chirp");
  EXPECT_STREQ(t.artist, "Test Artist");
  EXPECT_STREQ(t.album, "Test Album");
  EXPECT_EQ(t.year, 1999);
  EXPECT_EQ(t.trackNo, 7);
  EXPECT_STREQ(t.genre, "Pop");
  Decoded d = decodeAll("cbr_22k_mono_v1.mp3", Format::Mp3);
  ASSERT_TRUE(d.ok);
  EXPECT_EQ(d.rate, 22050u);
  EXPECT_EQ(d.ch, 1);
  EXPECT_NEAR(static_cast<double>(d.frames) * 1000 / 22050, 1600.0, 90.0);
  checkSeek("cbr_22k_mono_v1.mp3", Format::Mp3, 800, 1600, 60, 150);
}

// ---- MP4 ----
TEST(FixtureMp4, TagsAndCover) {
  StdioFile f(fixture("sweep_44k_st.m4a").c_str());
  TrackInfo t;
  Chapter ch[4];
  int n = -1;
  ASSERT_TRUE(readTrackInfo(f, Format::Mp4Aac, t, ch, 4, n));
  EXPECT_EQ(t.sampleRate, 44100u);
  EXPECT_EQ(t.channels, 2);
  EXPECT_NEAR(static_cast<double>(t.durationMs), 1600.0, 60.0);
  EXPECT_STREQ(t.title, "Sweep \xC3\xA9tude");
  EXPECT_STREQ(t.artist, "Jos\xC3\xA9 Mu\xC3\xB1oz");
  EXPECT_STREQ(t.albumArtist, "Various Chirps");
  EXPECT_STREQ(t.album, "Chirp Sessions");
  EXPECT_STREQ(t.genre, "Test");
  EXPECT_EQ(t.year, 2021);
  EXPECT_EQ(t.trackNo, 5);
  EXPECT_EQ(t.trackTotal, 9);
  EXPECT_EQ(t.discNo, 1);
  EXPECT_EQ(n, 0);
  ASSERT_EQ(static_cast<int>(t.coverType), static_cast<int>(CoverType::Jpeg));
  Bytes file = readFile(fixture("sweep_44k_st.m4a"));
  EXPECT_TRUE(slice(file, t.coverOffset, t.coverLength) == readFile(fixture("cover.jpg")));
}

TEST(FixtureMp4, DecodeAndSeekMoovFirstAndLast) {
  Decoded d = decodeAll("sweep_44k_st.m4a", Format::Mp4Aac);
  ASSERT_TRUE(d.ok);
  EXPECT_EQ(d.rate, 44100u);
  EXPECT_EQ(d.ch, 2);
  EXPECT_NEAR(static_cast<double>(d.durationMs), 1600.0, 60.0);
  EXPECT_NEAR(static_cast<double>(d.frames) * 1000 / 44100, 1600.0, 90.0);
  checkSeek("sweep_44k_st.m4a", Format::Mp4Aac, 800, 1600, 30, 150);
  checkSeek("sweep_44k_st.m4a", Format::Mp4Aac, 0, 1600, 30, 150);
  checkSeek("sweep_44k_st.m4a", Format::Mp4Aac, 1300, 1600, 30, 150);

  Decoded m = decodeAll("sweep_22k_mono_moovlast.m4a", Format::Mp4Aac);  // moov after mdat, mono, 22.05 kHz
  ASSERT_TRUE(m.ok);
  EXPECT_EQ(m.rate, 22050u);
  EXPECT_EQ(m.ch, 1);
  EXPECT_NEAR(static_cast<double>(m.frames) * 1000 / 22050, 1600.0, 120.0);
  checkSeek("sweep_22k_mono_moovlast.m4a", Format::Mp4Aac, 800, 1600, 50, 160);
  StdioFile f(fixture("sweep_22k_mono_moovlast.m4a").c_str());
  TrackInfo t;
  int n = 0;
  ASSERT_TRUE(readTrackInfo(f, Format::Mp4Aac, t, nullptr, 0, n));
  EXPECT_EQ(t.channels, 1);
  EXPECT_EQ(t.sampleRate, 22050u);
}

TEST(FixtureMp4, HeAacOutputRateComesFromTheCodec) {
  // The double reports twice the core rate and twice the frames per unit, as an SBR decoder does: the container
  // code must take the output rate from the codec and keep the position right at that rate.
  aacDoubleSetSbr(true);
  Decoded d = decodeAll("he_aac_44k_st.m4a", Format::Mp4Aac);
  aacDoubleSetSbr(false);
  ASSERT_TRUE(d.ok);
  EXPECT_EQ(d.rate, 44100u);  // SBR output rate (core is 22.05 kHz)
  EXPECT_EQ(d.ch, 2);
  EXPECT_NEAR(static_cast<double>(d.frames) * 1000 / 44100, 1600.0, 150.0);
}

TEST(FixtureMp4, NeroChaptersAndCo64) {
  StdioFile f(fixture("book_chpl.m4b").c_str());
  TrackInfo t;
  Chapter ch[8];
  int n = -1;
  ASSERT_TRUE(readTrackInfo(f, Format::Mp4Aac, t, ch, 8, n));
  ASSERT_EQ(n, 3);
  EXPECT_EQ(ch[0].startMs, 0u);
  EXPECT_STREQ(ch[0].title, "Opening");
  EXPECT_EQ(ch[1].startMs, 600u);
  EXPECT_STREQ(ch[1].title, "Second \xC3\xA9 part");
  EXPECT_EQ(ch[2].startMs, 1100u);
  EXPECT_STREQ(ch[2].title, "Closing");
  Decoded d = decodeAll("book_chpl.m4b", Format::Mp4Aac);  // co64 chunk offsets
  ASSERT_TRUE(d.ok);
  EXPECT_NEAR(static_cast<double>(d.frames) * 1000 / 44100, 1600.0, 90.0);
  checkSeek("book_chpl.m4b", Format::Mp4Aac, 900, 1600, 30, 150);
}

TEST(FixtureMp4, QuickTimeTextTrackChapters) {
  StdioFile f(fixture("book_qt.m4b").c_str());
  TrackInfo t;
  Chapter ch[8];
  int n = -1;
  ASSERT_TRUE(readTrackInfo(f, Format::Mp4Aac, t, ch, 8, n));
  ASSERT_EQ(n, 3);
  EXPECT_EQ(ch[0].startMs, 0u);
  EXPECT_STREQ(ch[0].title, "Opening");
  EXPECT_EQ(ch[1].startMs, 600u);
  EXPECT_STREQ(ch[1].title, "Second \xC3\xA9 part");
  EXPECT_EQ(ch[2].startMs, 1100u);
  EXPECT_STREQ(ch[2].title, "Closing");
  // the text track must not disturb audio track selection
  Decoded d = decodeAll("book_qt.m4b", Format::Mp4Aac);
  ASSERT_TRUE(d.ok);
  EXPECT_EQ(d.rate, 44100u);
  EXPECT_NEAR(static_cast<double>(d.frames) * 1000 / 44100, 1600.0, 90.0);
}

// ---- FLAC ----
TEST(FixtureFlac, TagsAndPicturePrefersFrontCover) {
  StdioFile f(fixture("tagged_22k_mono.flac").c_str());
  TrackInfo t;
  Chapter ch[2];
  int n = -1;
  ASSERT_TRUE(readTrackInfo(f, Format::Flac, t, ch, 2, n));
  EXPECT_EQ(t.sampleRate, 22050u);
  EXPECT_EQ(t.channels, 1);
  EXPECT_EQ(t.durationMs, 1000u);
  EXPECT_STREQ(t.title, "Sweep \xC3\xA9tude");
  EXPECT_STREQ(t.artist, "Jos\xC3\xA9 Mu\xC3\xB1oz");  // lower-case key in the file
  EXPECT_STREQ(t.albumArtist, "Various Chirps");
  EXPECT_STREQ(t.album, "Chirp Sessions");
  EXPECT_STREQ(t.genre, "Test");
  EXPECT_EQ(t.year, 2020);
  EXPECT_EQ(t.trackNo, 4);
  EXPECT_EQ(t.trackTotal, 10);
  EXPECT_EQ(t.discNo, 2);
  ASSERT_EQ(static_cast<int>(t.coverType), static_cast<int>(CoverType::Jpeg));  // type 3 beats the PNG "other"
  Bytes file = readFile(fixture("tagged_22k_mono.flac"));
  EXPECT_TRUE(slice(file, t.coverOffset, t.coverLength) == readFile(fixture("cover.jpg")));
  EXPECT_EQ(n, 0);
}

TEST(FixtureFlac, DecodeExactAndSeek) {
  Decoded d = decodeAll("tagged_22k_mono.flac", Format::Flac);
  ASSERT_TRUE(d.ok);
  EXPECT_EQ(d.rate, 22050u);
  EXPECT_EQ(d.ch, 1);
  EXPECT_EQ(d.frames, 22050u);
  checkSeek("tagged_22k_mono.flac", Format::Flac, 500, 1000, 2, 80);
  Decoded s = decodeAll("sweep_44k_st.flac", Format::Flac);
  ASSERT_TRUE(s.ok);
  EXPECT_EQ(s.rate, 44100u);
  EXPECT_EQ(s.ch, 2);
  EXPECT_EQ(s.frames, 13230u);
  checkSeek("sweep_44k_st.flac", Format::Flac, 150, 300, 2, 80);
}

TEST(FixtureFlac, TheDecoderCanFindTheEndOfTheFile) {
  // dr_flac sizes the file with a seek to its end. The callback treated that
  // as a seek to the start, so it read a size of 0, rejected every metadata
  // block as larger than the file and fell back to opening without them.
  class Watching : public MemFile {
   public:
    using MemFile::MemFile;
    bool sawEnd = false;
    bool seek(uint64_t p) override {
      if (p == size()) sawEnd = true;
      return MemFile::seek(p);
    }
  };
  for (const char* name : {"tagged_22k_mono.flac", "sweep_44k_st.flac"}) {
    Watching f(readFile(fixture(name)));
    Decoder* dec = makeDecoder(Format::Flac);
    ASSERT_TRUE(dec != nullptr);
    ASSERT_TRUE(dec->open(&f));
    EXPECT_TRUE(f.sawEnd);
    EXPECT_GT(dec->durationMs(), 0u);
    destroyDecoder(dec);
  }
}

// ---- Pipeline on real files ----
TEST(FixturePipeline, Mono22kMp3To48kStereo) {
  StdioFile f(fixture("cbr_22k_mono_v1.mp3").c_str());
  Decoder* dec = makeDecoder(Format::Mp3);
  ASSERT_TRUE(dec && dec->open(&f));
  Pipeline p;
  ASSERT_TRUE(p.open(dec, 48000));
  std::vector<int16_t> buf(2 * 1000);
  long frames = 0;
  int n;
  while ((n = p.pull(buf.data(), 1000)) > 0) {
    for (int i = 0; i < n; i++) ASSERT_EQ(buf[2 * i], buf[2 * i + 1]);
    frames += n;
  }
  EXPECT_NEAR(static_cast<double>(frames), 1.67 * 48000, 0.02 * 48000);
  destroyDecoder(dec);
}

TEST(FixturePipeline, AacAtDoubleSpeed) {
  StdioFile f(fixture("sweep_44k_st.m4a").c_str());
  Decoder* dec = makeDecoder(Format::Mp4Aac);
  ASSERT_TRUE(dec && dec->open(&f));
  Pipeline p;
  ASSERT_TRUE(p.open(dec, 44100));
  p.setSpeed(2.0f);
  std::vector<int16_t> buf(2 * 1000);
  long frames = 0;
  int n;
  while ((n = p.pull(buf.data(), 1000)) > 0) frames += n;
  EXPECT_NEAR(static_cast<double>(frames), 0.8 * 44100, 0.15 * 44100);
  destroyDecoder(dec);
}

TEST(Decoder, RejectsGarbageAndUnknownFormats) {
  Bytes junk(5000, 0x5A);
  MemFile f(junk);
  for (Format fmt : {Format::Mp3, Format::Mp4Aac, Format::Flac}) {
    Decoder* d = makeDecoder(fmt);
    ASSERT_TRUE(d != nullptr);
    EXPECT_FALSE(d->open(&f));
    destroyDecoder(d);
    TrackInfo t;
    int n;
    EXPECT_FALSE(readTrackInfo(f, fmt, t, nullptr, 0, n));
  }
  EXPECT_TRUE(makeDecoder(Format::Unknown) == nullptr);
}
