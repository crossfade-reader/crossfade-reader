// Synthetic byte streams: ID3 encodings, unsynchronisation, APIC, v1, MP3 headers, Xing/VBRI/CBR, TOC seek.
#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "Mp3.h"
#include "TestUtil.h"

using namespace audio;
using namespace audiotest;

namespace {

Bytes frame23(const char* id, const Bytes& payload, uint16_t flags = 0) {
  Bytes b;
  put(b, id);
  be32(b, static_cast<uint32_t>(payload.size()));
  be16(b, flags);
  put(b, payload);
  return b;
}
Bytes frame24(const char* id, const Bytes& payload, uint16_t flags = 0) {
  Bytes b;
  put(b, id);
  put(b, syncsafe(static_cast<uint32_t>(payload.size())));
  be16(b, flags);
  put(b, payload);
  return b;
}
Bytes frame22(const char* id, const Bytes& payload) {
  Bytes b;
  put(b, id);
  b.push_back(static_cast<uint8_t>(payload.size() >> 16));
  b.push_back(static_cast<uint8_t>(payload.size() >> 8));
  b.push_back(static_cast<uint8_t>(payload.size()));
  put(b, payload);
  return b;
}
Bytes text(uint8_t enc, const Bytes& body) {
  Bytes b{enc};
  put(b, body);
  return b;
}
Bytes tag(int ver, uint8_t flags, const Bytes& body) {
  Bytes b;
  put(b, "ID3");
  b.push_back(static_cast<uint8_t>(ver));
  b.push_back(0);
  b.push_back(flags);
  put(b, syncsafe(static_cast<uint32_t>(body.size())));
  put(b, body);
  return b;
}
Bytes cat(std::initializer_list<Bytes> parts) {
  Bytes b;
  for (const Bytes& p : parts) put(b, p);
  return b;
}
Bytes str(const char* s) { return Bytes(s, s + std::strlen(s)); }

// Wraps a tag in a file followed by a few valid frames so the MP3 scanner is happy.
Bytes mp3File(const Bytes& id3, int frames = 12) {
  Bytes f = id3;
  for (int i = 0; i < frames; i++) put(f, mp3Frame(1, 9, 0, false, false, 417));  // 128 kbps, 44.1 kHz
  return f;
}

TrackInfo info(const Bytes& file, int* chCount = nullptr, Chapter* ch = nullptr, int maxCh = 0) {
  MemFile f(file);
  TrackInfo t;
  int n = 0;
  readTrackInfo(f, Format::Mp3, t, ch, maxCh, n);
  if (chCount) *chCount = n;
  return t;
}

}  // namespace

TEST(Id3Text, AllEncodings) {
  const struct {
    uint8_t enc;
    Bytes body;
    const char* expect;
  } cases[] = {
      {0, {'C', 'a', 'f', 0xE9}, "Caf\xC3\xA9"},
      {1, {0xFF, 0xFE, 'C', 0, 'a', 0, 'f', 0, 0xE9, 0}, "Caf\xC3\xA9"},  // UTF-16LE with BOM
      {1, {0xFE, 0xFF, 0, 'C', 0, 'a', 0, 'f', 0, 0xE9}, "Caf\xC3\xA9"},  // UTF-16BE with BOM
      {2, {0, 'C', 0, 'a', 0, 'f', 0x26, 0x03}, "Caf\xE2\x98\x83"},       // UTF-16BE, no BOM
      {3, {'C', 'a', 'f', 0xC3, 0xA9}, "Caf\xC3\xA9"},                    // UTF-8
      {1,
       {0xFF, 0xFE, 0x34, 0xD8, 0x1E, 0xDD, 'x', 0},
       "\xF0\x9D\x84\x9E"
       "x"},                    // surrogate pair
      {0, {'a', 0, 'b'}, "a"},  // stops at terminator
  };
  for (const auto& c : cases) {
    Bytes f = mp3File(tag(3, 0, frame23("TIT2", text(c.enc, c.body))));
    {
      const TrackInfo ti_ = info(f);
      EXPECT_STREQ(ti_.title, c.expect);
    }
  }
}

TEST(Id3Text, NullSeparatedValuesTakeTheFirst) {
  Bytes f = mp3File(tag(4, 0, frame24("TPE1", text(3, {'A', 'n', 'n', 0, 'B', 'o', 'b'}))));
  {
    const TrackInfo ti_ = info(f);
    EXPECT_STREQ(ti_.artist, "Ann");
  }
}

TEST(Id3Text, TruncationKeepsCodePoints) {
  Bytes body;
  for (int i = 0; i < 100; i++) {
    body.push_back(0xC3);
    body.push_back(0xA9);
  }
  Bytes f = mp3File(tag(3, 0, frame23("TIT2", text(3, body))));
  const TrackInfo t = info(f);
  EXPECT_EQ(std::strlen(t.title), 94u);  // 47 two-byte characters fit in 95 bytes
  for (size_t i = 0; i < 94; i += 2) {
    EXPECT_EQ(static_cast<uint8_t>(t.title[i]), 0xC3);
    EXPECT_EQ(static_cast<uint8_t>(t.title[i + 1]), 0xA9);
  }
}

TEST(Id3v2, AllTextFramesV23) {
  Bytes f = mp3File(tag(3, 0,
                        cat({frame23("TIT2", text(0, str("T"))), frame23("TPE1", text(0, str("A"))),
                             frame23("TPE2", text(0, str("AA"))), frame23("TALB", text(0, str("B"))),
                             frame23("TCON", text(0, str("(13)"))), frame23("TRCK", text(0, str("3/12"))),
                             frame23("TPOS", text(0, str("2/3"))), frame23("TYER", text(0, str("1984")))})));
  const TrackInfo t = info(f);
  EXPECT_STREQ(t.title, "T");
  EXPECT_STREQ(t.artist, "A");
  EXPECT_STREQ(t.albumArtist, "AA");
  EXPECT_STREQ(t.album, "B");
  EXPECT_STREQ(t.genre, "Pop");
  EXPECT_EQ(t.trackNo, 3);
  EXPECT_EQ(t.trackTotal, 12);
  EXPECT_EQ(t.discNo, 2);
  EXPECT_EQ(t.year, 1984);
}

TEST(Id3v2, GenreForms) {
  const struct {
    const char* in;
    const char* out;
  } cases[] = {
      {"(17)", "Rock"}, {"(17)Hard Rock", "Hard Rock"}, {"17", "Rock"}, {"Lo-Fi Jazz", "Lo-Fi Jazz"}, {"(200)", ""}};
  for (const auto& c : cases) {
    Bytes f = mp3File(tag(3, 0, frame23("TCON", text(0, str(c.in)))));
    {
      const TrackInfo ti_ = info(f);
      EXPECT_STREQ(ti_.genre, c.out);
    }
  }
}

TEST(Id3v2, V24SynchsafeSizesUnsyncFrameAndExtendedHeader) {
  // frame-level unsynchronisation (flag 0x0002) on the title; Latin-1 "ÿà" is FF E0 -> FF 00 E0 on disk
  Bytes unsynced = text(0, {0xFF, 0x00, 0xE0});
  Bytes body = cat({frame24("TIT2", unsynced, 0x0002), frame24("TALB", text(3, str("Alb")))});
  // extended header: synchsafe size 6, one flag byte count, no flags
  Bytes ext;
  put(ext, syncsafe(6));
  ext.push_back(1);  // number of flag bytes
  ext.push_back(0);  // no flags: 6 bytes in total
  Bytes f = mp3File(tag(4, 0x40, cat({ext, body})));
  const TrackInfo t = info(f);
  EXPECT_STREQ(t.title, "\xC3\xBF\xC3\xA0");
  EXPECT_STREQ(t.album, "Alb");
}

TEST(Id3v2, V24FooterAndDataLengthIndicator) {
  Bytes pay = text(3, str("DLI"));
  Bytes withDli;
  put(withDli, syncsafe(static_cast<uint32_t>(pay.size())));  // data length indicator
  put(withDli, pay);
  Bytes body = frame24("TIT2", withDli, 0x0001);
  Bytes t = tag(4, 0x10, body);  // footer present
  Bytes footer;
  put(footer, "3DI");
  footer.insert(footer.end(), {4, 0, 0x10});
  put(footer, syncsafe(static_cast<uint32_t>(body.size())));
  put(t, footer);
  Bytes f = mp3File(t);
  {
    const TrackInfo ti_ = info(f);
    EXPECT_STREQ(ti_.title, "DLI");
  }
  Mp3Scan s;
  MemFile mf(f);
  ASSERT_TRUE(scanMp3(mf, s));
  EXPECT_EQ(s.firstFrame, t.size());  // audio starts after the footer
}

TEST(Id3v2, V23WholeTagUnsynchronised) {
  // title Latin-1 FF E0 stored as FF 00 E0; every frame header byte sequence is unsynchronised too
  // v2.3 sizes are those of the original frame (3 bytes: encoding, FF, E0); only the stored bytes gain the 00
  Bytes titleFrame = str("TIT2");
  be32(titleFrame, 3);
  be16(titleFrame, 0);
  put(titleFrame, Bytes{0x00, 0xFF, 0x00, 0xE0});
  Bytes body = cat({titleFrame, frame23("TPE1", text(0, str("Z")))});
  Bytes f = mp3File(tag(3, 0x80, body));
  const TrackInfo t = info(f);
  EXPECT_STREQ(t.title, "\xC3\xBF\xC3\xA0");
  EXPECT_STREQ(t.artist, "Z");
}

TEST(Id3v2, V22FramesAndPic) {
  Bytes jpg = {0xFF, 0xD8, 0xFF, 0xE0, 0, 0x10, 'J', 'F', 'I', 'F', 0, 1};
  Bytes pic = {0};
  put(pic, "JPG");
  pic.push_back(3);
  pic.push_back(0);  // empty description
  put(pic, jpg);
  Bytes body = cat({frame22("TT2", text(0, str("Old"))), frame22("TP1", text(0, str("Timer"))),
                    frame22("TAL", text(0, str("Alb"))), frame22("TRK", text(0, str("7"))),
                    frame22("TYE", text(0, str("1999"))), frame22("PIC", pic)});
  Bytes id3 = tag(2, 0, body);
  Bytes f = mp3File(id3);
  const TrackInfo t = info(f);
  EXPECT_STREQ(t.title, "Old");
  EXPECT_STREQ(t.artist, "Timer");
  EXPECT_STREQ(t.album, "Alb");
  EXPECT_EQ(t.trackNo, 7);
  EXPECT_EQ(t.year, 1999);
  ASSERT_EQ(static_cast<int>(t.coverType), static_cast<int>(CoverType::Jpeg));
  EXPECT_TRUE(Bytes(f.begin() + static_cast<long>(t.coverOffset),
                    f.begin() + static_cast<long>(t.coverOffset + t.coverLength)) == jpg);
}

TEST(Id3v2, ApicOffsetEncodingsAndPreference) {
  Bytes png = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A, 1, 2, 3};
  Bytes jpg = {0xFF, 0xD8, 0xFF, 0xDB, 9, 8, 7, 6};
  // "other" PNG first with a UTF-16 description, then the front cover JPEG
  Bytes a1 = {1};
  put(a1, "image/png");
  a1.push_back(0);
  a1.push_back(0);  // type 0
  a1.insert(a1.end(), {0xFF, 0xFE, 'd', 0, 0, 0});
  put(a1, png);
  Bytes a2 = {0};
  put(a2, "image/jpeg");
  a2.push_back(0);
  a2.push_back(3);
  put(a2, "front");
  a2.push_back(0);
  put(a2, jpg);
  Bytes id3 = tag(3, 0, cat({frame23("APIC", a1), frame23("APIC", a2)}));
  Bytes f = mp3File(id3);
  TrackInfo t = info(f);
  ASSERT_EQ(static_cast<int>(t.coverType), static_cast<int>(CoverType::Jpeg));
  EXPECT_EQ(t.coverLength, jpg.size());
  EXPECT_TRUE(Bytes(f.begin() + static_cast<long>(t.coverOffset),
                    f.begin() + static_cast<long>(t.coverOffset + t.coverLength)) == jpg);
  // only the PNG
  f = mp3File(tag(3, 0, frame23("APIC", a1)));
  t = info(f);
  ASSERT_EQ(static_cast<int>(t.coverType), static_cast<int>(CoverType::Png));
  EXPECT_EQ(t.coverLength, png.size());
}

TEST(Id3v2, NoCoverWhenUnsynchronisedOrCompressed) {
  Bytes jpg = {0xFF, 0xD8, 0xFF, 0xDB, 9, 8, 7, 6};
  Bytes a = {0};
  put(a, "image/jpeg");
  a.push_back(0);
  a.push_back(3);
  a.push_back(0);
  put(a, jpg);
  // v2.4 frame-level unsync
  EXPECT_EQ(static_cast<int>(info(mp3File(tag(4, 0, frame24("APIC", a, 0x0002)))).coverType),
            static_cast<int>(CoverType::None));
  // v2.4 compressed
  EXPECT_EQ(static_cast<int>(info(mp3File(tag(4, 0, frame24("APIC", a, 0x0008)))).coverType),
            static_cast<int>(CoverType::None));
  // v2.3 compressed
  EXPECT_EQ(static_cast<int>(info(mp3File(tag(3, 0, frame23("APIC", a, 0x0080)))).coverType),
            static_cast<int>(CoverType::None));
  // v2.3 whole tag unsynchronised
  EXPECT_EQ(static_cast<int>(info(mp3File(tag(3, 0x80, frame23("APIC", a)))).coverType),
            static_cast<int>(CoverType::None));
  // plain: found
  EXPECT_EQ(static_cast<int>(info(mp3File(tag(3, 0, frame23("APIC", a)))).coverType),
            static_cast<int>(CoverType::Jpeg));
}

TEST(Id3v2, ChapFramesWithTitlesAndSorting) {
  auto chap = [](const char* id, uint32_t start, const char* title, bool v24) {
    Bytes p = str(id);
    p.push_back(0);
    be32(p, start);
    be32(p, start + 10);
    be32(p, 0xFFFFFFFF);
    be32(p, 0xFFFFFFFF);
    Bytes sub = v24 ? frame24("TIT2", text(3, str(title))) : frame23("TIT2", text(0, str(title)));
    // a second sub-frame that must be ignored
    put(p, sub);
    put(p, v24 ? frame24("TALB", text(3, str("ignored"))) : frame23("TALB", text(0, str("ignored"))));
    return v24 ? frame24("CHAP", p) : frame23("CHAP", p);
  };
  for (bool v24 : {false, true}) {
    Bytes body = cat({chap("c2", 5000, "Second", v24), chap("c1", 0, "First", v24), chap("c3", 90000, "Third", v24),
                      v24 ? frame24("CTOC", str("toc")) : frame23("CTOC", str("toc"))});
    Bytes f = mp3File(tag(v24 ? 4 : 3, 0, body));
    Chapter ch[8];
    int n = 0;
    info(f, &n, ch, 8);
    ASSERT_EQ(n, 3);
    EXPECT_EQ(ch[0].startMs, 0u);
    EXPECT_STREQ(ch[0].title, "First");
    EXPECT_EQ(ch[1].startMs, 5000u);
    EXPECT_STREQ(ch[1].title, "Second");
    EXPECT_EQ(ch[2].startMs, 90000u);
    EXPECT_STREQ(ch[2].title, "Third");
    // the album text inside CHAP must not leak into the track tags
    {
      const TrackInfo ti_ = info(f);
      EXPECT_STREQ(ti_.album, "");
    }
  }
}

TEST(Id3v2, ChapterTitleTruncatedSafely) {
  Bytes longTitle;
  for (int i = 0; i < 60; i++) {
    longTitle.push_back(0xE2);  // 3-byte characters
    longTitle.push_back(0x82);
    longTitle.push_back(0xAC);
  }
  Bytes p = str("x");
  p.push_back(0);
  be32(p, 1000);
  be32(p, 2000);
  be32(p, 0);
  be32(p, 0);
  put(p, frame23("TIT2", text(3, longTitle)));
  Bytes f = mp3File(tag(3, 0, frame23("CHAP", p)));
  Chapter ch[2];
  int n = 0;
  info(f, &n, ch, 2);
  ASSERT_EQ(n, 1);
  EXPECT_EQ(std::strlen(ch[0].title), 69u);  // 23 characters in 71 bytes
}

TEST(Id3v2, CorruptTagsDoNotCrash) {
  Bytes good = tag(3, 0, frame23("TIT2", text(0, str("Hello"))));
  for (size_t cut = 10; cut < good.size(); cut++) {
    Bytes f(good.begin(), good.begin() + static_cast<long>(cut));
    put(f, mp3File({}, 3));
    info(f);  // must not crash or hang
  }
  Bytes bad = tag(3, 0, Bytes{'T', 'I', 'T', '2', 0x7F, 0xFF, 0xFF, 0xFF, 0, 0, 0, 'x'});
  {
    const TrackInfo ti_ = info(mp3File(bad));
    EXPECT_STREQ(ti_.title, "");
  }
}

TEST(Id3v1, FieldsAndFallback) {
  Bytes v1(128, 0);
  std::memcpy(v1.data(), "TAG", 3);
  std::memcpy(v1.data() + 3, "Title V1", 8);
  std::memcpy(v1.data() + 33, "Artist V1", 9);
  std::memcpy(v1.data() + 63, "Album V1", 8);
  std::memcpy(v1.data() + 93, "2001", 4);
  v1[126] = 9;
  v1[127] = 17;
  v1[64] = 0xE9;  // not used; keeps the album intact
  Bytes f = mp3File({});
  put(f, v1);
  TrackInfo t = info(f);
  EXPECT_STREQ(t.title, "Title V1");
  EXPECT_STREQ(t.artist, "Artist V1");
  EXPECT_EQ(t.year, 2001);
  EXPECT_EQ(t.trackNo, 9);
  EXPECT_STREQ(t.genre, "Rock");
  // v2 wins, v1 fills the gaps
  Bytes f2 = mp3File(tag(3, 0, frame23("TIT2", text(0, str("Title V2")))));
  put(f2, v1);
  t = info(f2);
  EXPECT_STREQ(t.title, "Title V2");
  EXPECT_STREQ(t.artist, "Artist V1");
  // the duration estimate must not count the 128 tag bytes
  MemFile mf(f2);
  Mp3Scan s;
  ASSERT_TRUE(scanMp3(mf, s));
  EXPECT_EQ(s.audioEnd, f2.size() - 128);
}

// ---- MP3 headers ----
TEST(Mp3Header, ParsesAndRejects) {
  Mp3Header h;
  const uint8_t a[4] = {0xFF, 0xFB, 0x90, 0x00};  // MPEG1 L3 128k 44.1k stereo
  ASSERT_TRUE(parseMp3Header(a, h));
  EXPECT_EQ(h.version, 1);
  EXPECT_EQ(h.bitrateKbps, 128u);
  EXPECT_EQ(h.sampleRate, 44100u);
  EXPECT_EQ(h.channels, 2);
  EXPECT_EQ(h.frameBytes, 417u);
  EXPECT_EQ(h.samplesPerFrame, 1152u);
  const uint8_t b[4] = {0xFF, 0xFB, 0x92, 0xC0};  // padding, mono
  ASSERT_TRUE(parseMp3Header(b, h));
  EXPECT_EQ(h.frameBytes, 418u);
  EXPECT_EQ(h.channels, 1);
  const uint8_t c[4] = {0xFF, 0xF3, 0x84, 0xC0};  // MPEG2 L3, 24 kbps? idx 8 -> 64k? (0x84 = br 8, sr 1)
  ASSERT_TRUE(parseMp3Header(c, h));
  EXPECT_EQ(h.version, 2);
  EXPECT_EQ(h.sampleRate, 24000u);
  EXPECT_EQ(h.samplesPerFrame, 576u);
  EXPECT_EQ(h.bitrateKbps, 64u);
  const uint8_t d[4] = {0xFF, 0xE3, 0x28, 0x00};  // MPEG2.5, sr idx 2 -> 8000
  ASSERT_TRUE(parseMp3Header(d, h));
  EXPECT_EQ(h.version, 25);
  EXPECT_EQ(h.sampleRate, 8000u);
  const uint8_t crc[4] = {0xFF, 0xFA, 0x90, 0x00};  // protection bit 0 => CRC
  ASSERT_TRUE(parseMp3Header(crc, h));
  EXPECT_TRUE(h.crc);
  const uint8_t bad[][4] = {{0xFF, 0xFB, 0x00, 0x00},   // free format
                            {0xFF, 0xFB, 0xF0, 0x00},   // bad bitrate
                            {0xFF, 0xFB, 0x9C, 0x00},   // reserved sample rate
                            {0xFF, 0xFD, 0x90, 0x00},   // layer II
                            {0xFF, 0xEB, 0x90, 0x00},   // reserved version
                            {0xFE, 0xFB, 0x90, 0x00},   // no sync
                            {0xFF, 0xFF, 0x90, 0x00}};  // layer I? (11 11): reserved? bits 00 -> layer reserved
  for (const auto& x : bad) EXPECT_FALSE(parseMp3Header(x, h));
}

TEST(Mp3Scan, CbrEstimateFromFirstFrameAndByteLength) {
  Bytes f;
  for (int i = 0; i < 200; i++) put(f, mp3Frame(1, 9, 0, false, false, 417));
  MemFile mf(f);
  Mp3Scan s;
  ASSERT_TRUE(scanMp3(mf, s));
  EXPECT_FALSE(s.hasInfoFrame);
  EXPECT_EQ(s.firstFrame, 0u);
  EXPECT_EQ(s.durationMs, static_cast<uint32_t>(200u * 417 * 8 / 128));
  EXPECT_EQ(s.bitrateKbps, 128u);
}

TEST(Mp3Scan, SkipsGarbageAndFalseSyncs) {
  Bytes f(300, 0x00);
  put(f, Bytes{0xFF, 0xFB, 0x90, 0x00, 1, 2, 3});  // a header-looking blob not followed by another frame
  put(f, Bytes(100, 0x11));
  const size_t start = f.size();
  for (int i = 0; i < 20; i++) put(f, mp3Frame(1, 9, 0, false, false, 417));
  MemFile mf(f);
  Mp3Scan s;
  ASSERT_TRUE(scanMp3(mf, s));
  EXPECT_EQ(s.firstFrame, start);
}

namespace {
// A Xing/Info frame (MPEG1 stereo, 128 kbps) in front of `n` audio frames.
Bytes xingFile(uint32_t frames, uint32_t bytes, bool toc, const char* id = "Xing", bool lame = false) {
  Bytes x = mp3Frame(1, 9, 0, false, false, 417);
  const size_t o = 4 + 32;
  std::memcpy(x.data() + o, id, 4);
  uint32_t flags = 1 | 2 | (toc ? 4 : 0) | (lame ? 8 : 0);
  x[o + 7] = static_cast<uint8_t>(flags);
  size_t p = o + 8;
  auto w32 = [&](uint32_t v) {
    x[p] = static_cast<uint8_t>(v >> 24);
    x[p + 1] = static_cast<uint8_t>(v >> 16);
    x[p + 2] = static_cast<uint8_t>(v >> 8);
    x[p + 3] = static_cast<uint8_t>(v);
    p += 4;
  };
  w32(frames);
  w32(bytes);
  if (toc) {
    for (int i = 0; i < 100; i++) x[p + static_cast<size_t>(i)] = static_cast<uint8_t>(i * 256 / 100);
    p += 100;
  }
  if (lame) {
    w32(0);
    std::memcpy(x.data() + p, "LAME3.99r", 9);
    // encoder delay 576, padding 1152 at +21: 576 = 0x240, 1152 = 0x480 -> bytes 0x24 0x04 0x80
    x[p + 21] = 0x24;
    x[p + 22] = 0x04;
    x[p + 23] = 0x80;
  }
  Bytes f = x;
  for (uint32_t i = 0; i < frames; i++) put(f, mp3Frame(1, 9, 0, false, false, 417));
  return f;
}
}  // namespace

TEST(Mp3Scan, XingDurationAndFrameSkip) {
  Bytes f = xingFile(300, 300 * 417 + 417, true);
  MemFile mf(f);
  Mp3Scan s;
  ASSERT_TRUE(scanMp3(mf, s));
  EXPECT_TRUE(s.hasInfoFrame);
  EXPECT_EQ(s.totalFrames, 300u);
  EXPECT_EQ(s.durationMs, static_cast<uint32_t>(300ull * 1152 * 1000 / 44100));
  EXPECT_EQ(s.audioStart, 417u);  // the Xing frame itself is not audio
  EXPECT_EQ(static_cast<int>(s.toc), static_cast<int>(Mp3Scan::TocXing));
  EXPECT_NEAR(static_cast<double>(s.bitrateKbps), 128.0, 2.0);
}

TEST(Mp3Scan, InfoTagIsCbrAndHasNoTocUse) {
  Bytes f = xingFile(100, 100 * 417 + 417, true, "Info");
  MemFile mf(f);
  Mp3Scan s;
  ASSERT_TRUE(scanMp3(mf, s));
  EXPECT_TRUE(s.hasInfoFrame);
  EXPECT_EQ(static_cast<int>(s.toc), static_cast<int>(Mp3Scan::TocNone));
  EXPECT_EQ(s.totalFrames, 100u);
}

TEST(Mp3Scan, LameDelayAndPadding) {
  Bytes f = xingFile(50, 50 * 417 + 417, true, "Xing", true);
  MemFile mf(f);
  Mp3Scan s;
  ASSERT_TRUE(scanMp3(mf, s));
  EXPECT_EQ(s.encDelay, 576);
  EXPECT_EQ(s.encPadding, 1152);
}

TEST(Mp3Scan, XingTocSeekOffsets) {
  const uint32_t frames = 1000;
  Bytes f = xingFile(frames, frames * 417 + 417, true);
  MemFile mf(f);
  Mp3Scan s;
  ASSERT_TRUE(scanMp3(mf, s));
  const uint32_t dur = s.durationMs;
  // toc[i] = i*256/100 -> linear: offset ~ i% of the bytes
  for (int pct : {0, 10, 33, 50, 99}) {
    const uint64_t off = mp3SeekOffset(mf, s, dur * static_cast<uint32_t>(pct) / 100);
    const double expected = static_cast<double>(pct) / 100.0 * (frames * 417 + 417);
    EXPECT_NEAR(static_cast<double>(off), expected + (pct == 0 ? 417 : 0), 417.0 * 3 + (frames * 417.0 / 100 * 0.6));
  }
  uint64_t at = 0;
  ASSERT_TRUE(mp3Resync(mf, s, mp3SeekOffset(mf, s, dur / 2) + 5, at));
  EXPECT_EQ((at - 0) % 417, 0u);  // lands on a frame boundary
}

TEST(Mp3Scan, VbriDurationAndTocSeek) {
  Bytes x = mp3Frame(1, 9, 0, false, false, 417);
  const size_t o = 36;
  std::memcpy(x.data() + o, "VBRI", 4);
  auto w16 = [&](size_t p, uint32_t v) {
    x[p] = static_cast<uint8_t>(v >> 8);
    x[p + 1] = static_cast<uint8_t>(v);
  };
  auto w32 = [&](size_t p, uint32_t v) {
    w16(p, v >> 16);
    w16(p + 2, v & 0xFFFF);
  };
  const uint32_t frames = 400, perEntry = 40, entries = 10;
  w16(o + 4, 1);
  w16(o + 6, 0);
  w16(o + 8, 0);
  w32(o + 10, frames * 417 + 417);
  w32(o + 14, frames);
  w16(o + 18, entries);
  w16(o + 20, 1);  // scale
  w16(o + 22, 2);  // entry size
  w16(o + 24, perEntry);
  for (uint32_t i = 0; i < entries; i++) w16(o + 26 + i * 2, perEntry * 417);
  Bytes f = x;
  for (uint32_t i = 0; i < frames; i++) put(f, mp3Frame(1, 9, 0, false, false, 417));
  MemFile mf(f);
  Mp3Scan s;
  ASSERT_TRUE(scanMp3(mf, s));
  EXPECT_TRUE(s.hasInfoFrame);
  EXPECT_EQ(s.totalFrames, frames);
  EXPECT_EQ(s.durationMs, static_cast<uint32_t>(400ull * 1152 * 1000 / 44100));
  EXPECT_EQ(static_cast<int>(s.toc), static_cast<int>(Mp3Scan::TocVbri));
  // half way: entry 5 -> 5 * 40 * 417 bytes after the VBRI frame start
  const uint64_t off = mp3SeekOffset(mf, s, s.durationMs / 2);
  EXPECT_EQ(off, 0u + 5ull * 40 * 417);
}

TEST(Mp3Scan, CbrSeekEstimateAndResync) {
  Bytes f;
  for (int i = 0; i < 400; i++) put(f, mp3Frame(1, 9, 0, false, false, 417));
  MemFile mf(f);
  Mp3Scan s;
  ASSERT_TRUE(scanMp3(mf, s));
  const uint64_t off = mp3SeekOffset(mf, s, 2000);  // 2 s at 128 kbps = 32000 bytes
  EXPECT_EQ(off, 32000u);
  uint64_t at = 0;
  ASSERT_TRUE(mp3Resync(mf, s, off, at));
  EXPECT_EQ(at, 32000u + (417u - 32000u % 417u) % 417u);
  EXPECT_FALSE(mp3Resync(mf, s, f.size() - 3, at));
}

TEST(Mp3Scan, TrailingApeTagIsNotAudio) {
  Bytes f;
  for (int i = 0; i < 50; i++) put(f, mp3Frame(1, 9, 0, false, false, 417));
  const size_t audio = f.size();
  Bytes ape(200, 0x41);
  put(f, ape);
  Bytes footer(32, 0);
  std::memcpy(footer.data(), "APETAGEX", 8);
  const uint32_t sz = 200 + 32;  // items + footer
  footer[12] = static_cast<uint8_t>(sz);
  footer[13] = static_cast<uint8_t>(sz >> 8);
  put(f, footer);
  MemFile mf(f);
  Mp3Scan s;
  ASSERT_TRUE(scanMp3(mf, s));
  EXPECT_EQ(s.audioEnd, audio);
}

TEST(Mp3Decoder, DecodesSyntheticSilenceAndSeeks) {
  // frames of zeros are valid (empty) Layer III frames: silence
  Bytes f = xingFile(100, 100 * 417 + 417, true);
  MemFile mf(f);
  Decoder* d = makeDecoder(Format::Mp3);
  ASSERT_TRUE(d && d->open(&mf));
  EXPECT_EQ(d->sampleRate(), 44100u);
  EXPECT_EQ(d->channels(), 2);
  std::vector<int16_t> buf(2 * 4096);
  long total = 0;
  int n;
  while ((n = d->decode(buf.data(), 4096)) > 0) total += n;
  EXPECT_NEAR(static_cast<double>(total), 100.0 * 1152, 1152.0 * 3);
  ASSERT_TRUE(d->seekMs(1000));
  EXPECT_NEAR(static_cast<double>(d->positionMs()), 1000.0, 27.0);
  EXPECT_GT(d->decode(buf.data(), 4096), 0);
  destroyDecoder(d);
}
