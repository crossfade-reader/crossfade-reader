// Synthetic MP4 files: atom walking, sample tables (stsc runs, co64, constant size), tags, chapters.
#include <gtest/gtest.h>

#include <array>
#include <functional>
#include <string>
#include <vector>

#include "Mp4.h"
#include "TestUtil.h"

using namespace audio;
using namespace audiotest;

namespace {

struct Spec {
  uint32_t id = 1;
  const char* handler = "soun";
  const char* entry = "mp4a";
  uint32_t count = 0;           // samples
  std::vector<uint32_t> sizes;  // empty -> constSize
  uint32_t constSize = 0;
  std::vector<std::array<uint32_t, 3>> stsc{{1, 4, 1}};
  bool co64 = false;
  std::vector<std::array<uint32_t, 2>> stts{{0, 1024}};  // {count (0 = all remaining), delta}
  uint32_t timescale = 44100;
  uint32_t chapRef = 0;
  Bytes asc{0x12, 0x10};
  bool withEsds = true;
  std::function<Bytes(uint32_t, uint32_t)> content;  // sample bytes (default: marker = index & 0xFF)
};

struct Built {
  Bytes file;
  std::vector<std::vector<uint64_t>> off;  // per track, per sample
  std::vector<std::vector<uint32_t>> size;
};

Bytes full(const char* t, uint32_t verFlags, const Bytes& body) {
  Bytes p;
  be32(p, verFlags);
  put(p, body);
  return box(t, p);
}

uint32_t sizeOf(const Spec& s, uint32_t i) { return s.sizes.empty() ? s.constSize : s.sizes[i]; }

Bytes trakBox(const Spec& s, const std::vector<uint64_t>& chunkOffsets,
              const std::vector<std::array<uint32_t, 3>>& stscEntries) {
  Bytes esds;
  if (s.withEsds) {
    Bytes dec{0x40, 0x15, 0, 0, 0};
    be32(dec, 128000);  // max
    be32(dec, 96000);   // avg
    dec.push_back(0x05);
    dec.push_back(static_cast<uint8_t>(s.asc.size()));
    put(dec, s.asc);
    Bytes es{0, static_cast<uint8_t>(s.id), 0};  // ES_ID + flags
    es.push_back(0x04);
    es.push_back(static_cast<uint8_t>(dec.size()));
    put(es, dec);
    Bytes d3{0x03, static_cast<uint8_t>(es.size())};
    put(d3, es);
    esds = full("esds", 0, d3);
  }
  Bytes entryBody(6, 0);
  be16(entryBody, 1);   // data reference
  be16(entryBody, 0);   // version
  be16(entryBody, 0);   // revision
  be32(entryBody, 0);   // vendor
  be16(entryBody, 2);   // channels
  be16(entryBody, 16);  // sample size
  be16(entryBody, 0);
  be16(entryBody, 0);
  be32(entryBody, 44100u << 16);
  put(entryBody, esds);
  Bytes stsdBody;
  be32(stsdBody, 1);
  be32(stsdBody, static_cast<uint32_t>(entryBody.size() + 8));
  put(stsdBody, s.entry);
  put(stsdBody, entryBody);
  Bytes stts, stsc, stsz, stco;
  uint32_t sttsEntries = 0;
  uint32_t remaining = s.count;
  Bytes sttsBody;
  for (const auto& e : s.stts) {
    uint32_t c = e[0] ? e[0] : remaining;
    if (c > remaining) c = remaining;
    be32(sttsBody, c);
    be32(sttsBody, e[1]);
    remaining -= c;
    sttsEntries++;
  }
  Bytes t1;
  be32(t1, sttsEntries);
  put(t1, sttsBody);
  stts = full("stts", 0, t1);
  Bytes t2;
  be32(t2, static_cast<uint32_t>(stscEntries.size()));
  for (const auto& e : stscEntries) {
    be32(t2, e[0]);
    be32(t2, e[1]);
    be32(t2, e[2]);
  }
  stsc = full("stsc", 0, t2);
  Bytes t3;
  be32(t3, s.sizes.empty() ? s.constSize : 0);
  be32(t3, s.count);
  if (s.sizes.empty() == false)
    for (uint32_t v : s.sizes) be32(t3, v);
  stsz = full("stsz", 0, t3);
  Bytes t4;
  be32(t4, static_cast<uint32_t>(chunkOffsets.size()));
  for (uint64_t o : chunkOffsets) {
    if (s.co64)
      be64(t4, o);
    else
      be32(t4, static_cast<uint32_t>(o));
  }
  stco = full(s.co64 ? "co64" : "stco", 0, t4);
  Bytes stbl = box("stbl", {full("stsd", 0, stsdBody), stts, stsc, stsz, stco});
  Bytes mdhdBody;
  be32(mdhdBody, 0);
  be32(mdhdBody, 0);
  be32(mdhdBody, s.timescale);
  uint32_t total = 0;
  {
    uint32_t rem = s.count;
    for (const auto& e : s.stts) {
      uint32_t c = e[0] ? e[0] : rem;
      if (c > rem) c = rem;
      total += c * e[1];
      rem -= c;
    }
  }
  be32(mdhdBody, total);
  be32(mdhdBody, 0);
  Bytes hdlrBody(4, 0);  // pre_defined
  put(hdlrBody, s.handler);
  hdlrBody.resize(hdlrBody.size() + 13, 0);
  Bytes tkhdBody(8, 0);  // creation, modification
  be32(tkhdBody, s.id);
  tkhdBody.resize(tkhdBody.size() + 68, 0);
  Bytes minf = box("minf", {stbl});
  Bytes mdia = box("mdia", {full("mdhd", 0, mdhdBody), full("hdlr", 0, hdlrBody), minf});
  Bytes trak;
  put(trak, full("tkhd", 7, tkhdBody));
  if (s.chapRef) {
    Bytes r;
    be32(r, s.chapRef);
    put(trak, box("tref", {box("chap", r)}));
  }
  put(trak, mdia);
  return box("trak", trak);
}

// Chunk list for a spec: number of samples per chunk.
std::vector<uint32_t> chunkPlan(const Spec& s) {
  std::vector<uint32_t> plan;
  uint32_t left = s.count;
  for (size_t r = 0; left > 0; r++) {
    const uint32_t spc = s.stsc[std::min(r, s.stsc.size() - 1)][1];
    const uint32_t firstChunk = s.stsc[std::min(r, s.stsc.size() - 1)][0];
    const uint32_t nextFirst = r + 1 < s.stsc.size() ? s.stsc[r + 1][0] : 0xFFFFFFFFu;
    for (uint32_t c = firstChunk; c < nextFirst && left > 0; c++) {
      const uint32_t n = std::min(spc, left);
      plan.push_back(n);
      left -= n;
    }
  }
  return plan;
}

Built build(std::vector<Spec> specs, bool moovFirst = true, const Bytes& udta = {}) {
  Built b;
  Bytes ftyp = box("ftyp", Bytes{'M', '4', 'A', ' ', 0, 0, 0, 0});
  // mdat payload
  Bytes payload;
  std::vector<std::vector<uint64_t>> chunkRel(specs.size());
  b.off.resize(specs.size());
  b.size.resize(specs.size());
  std::vector<std::vector<uint64_t>> sampleRel(specs.size());
  for (size_t t = 0; t < specs.size(); t++) {
    const Spec& s = specs[t];
    uint32_t idx = 0;
    for (uint32_t n : chunkPlan(s)) {
      chunkRel[t].push_back(payload.size());
      for (uint32_t k = 0; k < n; k++, idx++) {
        const uint32_t sz = sizeOf(s, idx);
        sampleRel[t].push_back(payload.size());
        b.size[t].push_back(sz);
        Bytes c = s.content ? s.content(idx, sz) : Bytes(sz, static_cast<uint8_t>(idx & 0xFF));
        c.resize(sz, 0);
        put(payload, c);
      }
    }
  }
  Bytes mdat = box("mdat", payload);
  for (int pass = 0; pass < 2; pass++) {
    // moov with offsets assuming mdat data starts at `base`
    static uint64_t base;
    if (pass == 0) base = 0;
    Bytes moov;
    for (size_t t = 0; t < specs.size(); t++) {
      std::vector<uint64_t> abs;
      for (uint64_t r : chunkRel[t]) abs.push_back(base + r);
      std::vector<std::array<uint32_t, 3>> stscE = specs[t].stsc;
      put(moov, trakBox(specs[t], abs, stscE));
    }
    put(moov, udta);
    Bytes moovBox = box("moov", moov);
    b.file.clear();
    if (moovFirst) {
      put(b.file, ftyp);
      put(b.file, moovBox);
      put(b.file, mdat);
      base = ftyp.size() + moovBox.size() + 8;
    } else {
      put(b.file, ftyp);
      put(b.file, mdat);
      put(b.file, moovBox);
      base = ftyp.size() + 8;
    }
    if (pass == 1) {
      for (size_t t = 0; t < specs.size(); t++)
        for (uint64_t r : sampleRel[t]) b.off[t].push_back(base + r);
    }
  }
  return b;
}

// Checks a cursor against the expected layout, sequentially and with seeks.
void verify(const Spec& s, const Built& b, size_t track, Mp4Parsed* parsed = nullptr) {
  MemFile f(b.file);
  Mp4Parsed local;
  Mp4Parsed& p = parsed ? *parsed : local;
  ASSERT_TRUE(mp4Parse(f, p, nullptr, nullptr, 0, nullptr));
  Mp4Samples cur;
  ASSERT_TRUE(cur.init(&f, p.traks[track]));
  ASSERT_EQ(cur.sampleCount(), s.count);
  // sequential
  uint64_t ticks = 0;
  for (uint32_t i = 0; i < s.count; i++) {
    uint64_t off;
    uint32_t size;
    ASSERT_TRUE(cur.valid());
    ASSERT_TRUE(cur.current(off, size));
    ASSERT_EQ(off, b.off[track][i]);
    ASSERT_EQ(size, b.size[track][i]);
    ASSERT_EQ(cur.index(), i);
    ASSERT_EQ(cur.ticks(), ticks);
    ticks += i < 1000000 ? 0 : 0;
    // marker byte
    uint8_t m = 0;
    if (!s.content) {
      ASSERT_TRUE(f.readAt(off, &m, 1));
      ASSERT_EQ(m, static_cast<uint8_t>(i & 0xFF));
    }
    cur.advance();
    // expected ticks of the next sample from the stts spec
    uint32_t pos = 0;
    uint64_t t2 = 0;
    uint32_t rem = s.count;
    for (const auto& e : s.stts) {
      uint32_t c = e[0] ? e[0] : rem;
      if (c > rem) c = rem;
      if (i + 1 < pos + c) {
        t2 += static_cast<uint64_t>(i + 1 - pos) * e[1];
        pos = i + 1;
        break;
      }
      t2 += static_cast<uint64_t>(c) * e[1];
      pos += c;
      rem -= c;
    }
    ticks = t2;
  }
  EXPECT_FALSE(cur.valid());
  // random seeks
  const uint32_t picks[] = {0, 1, s.count / 3, s.count / 2, s.count - 1, 2, s.count / 7, s.count - 2};
  for (uint32_t k : picks) {
    if (k >= s.count) continue;
    ASSERT_TRUE(cur.seekSample(k));
    uint64_t off;
    uint32_t size;
    ASSERT_TRUE(cur.current(off, size));
    ASSERT_EQ(off, b.off[track][k]);
    ASSERT_EQ(size, b.size[track][k]);
    // and it can continue from there
    if (k + 1 < s.count) {
      ASSERT_TRUE(cur.advance());
      ASSERT_TRUE(cur.current(off, size));
      ASSERT_EQ(off, b.off[track][k + 1]);
    }
  }
  EXPECT_FALSE(cur.seekSample(s.count));
  EXPECT_FALSE(cur.valid());
}

}  // namespace

TEST(Mp4Atoms, HeaderForms) {
  Bytes f;
  be32(f, 1);  // 64-bit size follows
  put(f, "free");
  be64(f, 16 + 5);
  put(f, "hello");
  be32(f, 0);  // size 0: to the end of the parent
  put(f, "mdat");
  put(f, "tail!");
  be32(f, 2);  // invalid (< 8)
  put(f, "bad ");
  MemFile mf(f);
  Mp4Atom a;
  ASSERT_TRUE(mp4NextAtom(mf, 0, f.size(), a));
  EXPECT_EQ(a.type, fourcc('f', 'r', 'e', 'e'));
  EXPECT_EQ(a.dataOff, 16u);
  EXPECT_EQ(a.end, 21u);
  ASSERT_TRUE(mp4NextAtom(mf, a.end, f.size(), a));
  EXPECT_EQ(a.type, fourcc('m', 'd', 'a', 't'));
  EXPECT_EQ(a.end, f.size());                                // extends to the end of the parent
  EXPECT_FALSE(mp4NextAtom(mf, f.size() - 8, f.size(), a));  // size 2
  // a truncated atom is clipped to the parent
  Bytes t;
  be32(t, 1000);
  put(t, "moov");
  MemFile tf(t);
  ASSERT_TRUE(mp4NextAtom(tf, 0, t.size(), a));
  EXPECT_EQ(a.end, t.size());
  EXPECT_FALSE(mp4NextAtom(tf, 4, t.size(), a));
}

TEST(Mp4Samples, VariableSizesWithSeveralStscRuns) {
  Spec s;
  s.count = 3 * 4 + 2 * 7 + 5 * 3 + 1;  // runs: 4/chunk x3 chunks, 7/chunk x2, 3/chunk x5, then 1 in the last
  s.stsc = {{1, 4, 1}, {4, 7, 1}, {6, 3, 1}, {11, 1, 1}};
  for (uint32_t i = 0; i < s.count; i++) s.sizes.push_back(1 + (i * 37) % 23);
  s.stts = {{10, 1024}, {20, 512}, {0, 1000}};
  Built b = build({s});
  verify(s, b, 0);
}

TEST(Mp4Samples, Co64AndMoovAfterMdat) {
  Spec s;
  s.count = 50;
  s.co64 = true;
  s.stsc = {{1, 6, 1}, {5, 2, 1}};
  s.count = 6 * 4 + 2 * 13;
  for (uint32_t i = 0; i < s.count; i++) s.sizes.push_back(5 + (i % 9));
  Built b = build({s}, /*moovFirst=*/false);
  verify(s, b, 0);
  Built b2 = build({s}, true);
  verify(s, b2, 0);
}

TEST(Mp4Samples, ConstantSampleSize) {
  Spec s;
  s.constSize = 13;
  s.count = 4 * 9 + 3;
  s.stsc = {{1, 4, 1}, {10, 3, 1}};
  Built b = build({s});
  verify(s, b, 0);
}

TEST(Mp4Samples, SttsSeekByTicks) {
  Spec s;
  s.count = 100;
  s.stsc = {{1, 5, 1}};
  s.constSize = 4;
  s.stts = {{10, 1000}, {0, 2000}};  // 10 samples of 1000, then 90 of 2000
  Built b = build({s});
  MemFile f(b.file);
  Mp4Parsed p;
  ASSERT_TRUE(mp4Parse(f, p, nullptr, nullptr, 0, nullptr));
  Mp4Samples cur;
  ASSERT_TRUE(cur.init(&f, p.traks[0]));
  EXPECT_EQ(cur.totalTicks(), 10ull * 1000 + 90ull * 2000);
  ASSERT_TRUE(cur.seekTicks(0));
  EXPECT_EQ(cur.index(), 0u);
  ASSERT_TRUE(cur.seekTicks(9999));
  EXPECT_EQ(cur.index(), 9u);
  ASSERT_TRUE(cur.seekTicks(10000));
  EXPECT_EQ(cur.index(), 10u);
  EXPECT_EQ(cur.ticks(), 10000u);
  ASSERT_TRUE(cur.seekTicks(10000 + 2000 * 40 + 1));
  EXPECT_EQ(cur.index(), 50u);
  EXPECT_EQ(cur.ticks(), 10000u + 2000u * 40);
  EXPECT_FALSE(cur.seekTicks(10ull * 1000 + 90ull * 2000));  // past the end
}

TEST(Mp4Samples, HugeTablesAreReadThroughWindows) {
  // 120,000 samples, like a 40 hour book at 1024 samples/frame: tables stay in the "file", not in RAM
  Spec s;
  s.count = 120000;
  s.stsc = {{1, 100, 1}};
  for (uint32_t i = 0; i < s.count; i++) s.sizes.push_back(1 + (i * 13) % 5);
  s.content = [](uint32_t, uint32_t sz) { return Bytes(sz, 0); };
  Built b = build({s});
  EXPECT_LE(sizeof(Mp4Samples), 1600u);  // windows are a few hundred bytes each
  verify(s, b, 0);
}

TEST(Mp4Parse, PicksFirstMp4aTrackAndReadsEsds) {
  Spec video;
  video.id = 1;
  video.handler = "vide";
  video.entry = "avc1";
  video.count = 8;
  video.constSize = 20;
  video.withEsds = false;
  Spec text;
  text.id = 2;
  text.handler = "text";
  text.entry = "text";
  text.count = 3;
  text.constSize = 6;
  text.withEsds = false;
  Spec audioA;
  audioA.id = 3;
  audioA.count = 20;
  audioA.constSize = 9;
  audioA.asc = {0x11, 0x90};  // LC, 48 kHz, stereo
  Spec audioB;
  audioB.id = 4;
  audioB.count = 20;
  audioB.constSize = 9;
  Built b = build({video, text, audioA, audioB});
  MemFile f(b.file);
  Mp4Parsed p;
  ASSERT_TRUE(mp4Parse(f, p, nullptr, nullptr, 0, nullptr));
  ASSERT_EQ(p.ntraks, 4);
  ASSERT_EQ(p.audioIdx, 2);
  const Mp4Trak& a = p.traks[2];
  EXPECT_EQ(a.trackId, 3u);
  EXPECT_EQ(a.objectType, 0x40);
  EXPECT_EQ(a.avgBitrate, 96000u);
  ASSERT_EQ(a.ascLen, 2);
  int aot, cfg;
  uint32_t rate;
  ASSERT_TRUE(parseAsc(a.asc, a.ascLen, aot, rate, cfg));
  EXPECT_EQ(aot, 2);
  EXPECT_EQ(rate, 48000u);
  EXPECT_EQ(cfg, 2);
  EXPECT_EQ(p.traks[1].handler, fourcc('t', 'e', 'x', 't'));
}

TEST(Mp4Parse, AscVariants) {
  int aot, cfg;
  uint32_t rate;
  const uint8_t he[] = {0x2B, 0x92, 0x08, 0x00};  // explicit SBR: AOT 5, core 44.1 kHz idx 4? built below
  (void)he;
  // AOT 2, 22.05 kHz (idx 7), mono: 00010 0111 0001 000 -> 0x13 0x88
  const uint8_t mono[] = {0x13, 0x88};
  ASSERT_TRUE(parseAsc(mono, 2, aot, rate, cfg));
  EXPECT_EQ(aot, 2);
  EXPECT_EQ(rate, 22050u);
  EXPECT_EQ(cfg, 1);
  // AOT 5 (SBR), core idx 6 (24 kHz), stereo, ext idx 3 (48 kHz), core AOT 2:
  // 00101 0110 0010 0011 00010 0.. -> bits: 00101 0110 0010 0011 00010 -> 0x2B 0x11 0x88
  const uint8_t sbr[] = {0x2B, 0x11, 0x88};
  ASSERT_TRUE(parseAsc(sbr, 3, aot, rate, cfg));
  EXPECT_EQ(aot, 2);
  EXPECT_EQ(rate, 24000u);
  EXPECT_EQ(cfg, 2);
  EXPECT_FALSE(parseAsc(mono, 1, aot, rate, cfg));
}

// ---- tags and chapters ----
namespace {
Bytes str2(const char* s) { return Bytes(s, s + std::strlen(s)); }
Bytes dataBox(uint32_t type, const Bytes& payload) {
  Bytes d;
  be32(d, type);
  be32(d, 0);
  put(d, payload);
  return box("data", d);
}
Bytes ilstItem(const char* type4, uint32_t dtype, const Bytes& payload) {
  return box(type4, {dataBox(dtype, payload)});
}
Bytes itemA9(const char* three, uint32_t dtype, const Bytes& payload) {
  std::string t = std::string("\xA9") + three;
  return box(t.c_str(), {dataBox(dtype, payload)});
}
Bytes udtaWithIlst(const Bytes& ilstBody) {
  Bytes meta;
  be32(meta, 0);  // version/flags
  put(meta, box("hdlr", Bytes(24, 0)));
  put(meta, box("ilst", ilstBody));
  return box("udta", {box("meta", meta)});
}
}  // namespace

TEST(Mp4Tags, IlstItemsAndPngCover) {
  Bytes png = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A, 9, 9};
  Bytes il;
  put(il, itemA9("nam", 1, str2("Name")));
  put(il, itemA9("ART", 1, str2("Artist")));
  put(il, ilstItem("aART", 1, str2("AlbumArtist")));
  put(il, itemA9("alb", 1, str2("Album")));
  put(il, itemA9("gen", 1, str2("Genre X")));
  put(il, itemA9("day", 1, str2("1987-06")));
  put(il, ilstItem("trkn", 0, Bytes{0, 0, 0, 3, 0, 11, 0, 0}));
  put(il, ilstItem("disk", 0, Bytes{0, 0, 0, 2, 0, 4}));
  put(il, ilstItem("covr", 14, png));
  Spec s;
  s.count = 8;
  s.constSize = 4;
  Built b = build({s}, true, udtaWithIlst(il));
  MemFile f(b.file);
  TrackInfo t;
  int n = 0;
  ASSERT_TRUE(readTrackInfo(f, Format::Mp4Aac, t, nullptr, 0, n));
  EXPECT_STREQ(t.title, "Name");
  EXPECT_STREQ(t.artist, "Artist");
  EXPECT_STREQ(t.albumArtist, "AlbumArtist");
  EXPECT_STREQ(t.album, "Album");
  EXPECT_STREQ(t.genre, "Genre X");
  EXPECT_EQ(t.year, 1987);
  EXPECT_EQ(t.trackNo, 3);
  EXPECT_EQ(t.trackTotal, 11);
  EXPECT_EQ(t.discNo, 2);
  ASSERT_EQ(static_cast<int>(t.coverType), static_cast<int>(CoverType::Png));
  EXPECT_TRUE(Bytes(b.file.begin() + static_cast<long>(t.coverOffset),
                    b.file.begin() + static_cast<long>(t.coverOffset + t.coverLength)) == png);
  EXPECT_EQ(t.channels, 2);  // from the ASC (0x12 0x10 = stereo)
  EXPECT_EQ(t.sampleRate, 44100u);
  EXPECT_EQ(t.durationMs, static_cast<uint32_t>(8ull * 1024 * 1000 / 44100));
  EXPECT_EQ(t.bitrateKbps, 96u);
}

TEST(Mp4Tags, NeroChaptersBounded) {
  Bytes chpl;
  be32(chpl, 0x01000000);
  be32(chpl, 0);
  chpl.push_back(5);
  const char* names[] = {"One", "Two", "Three", "Four", "Five"};
  for (int i = 0; i < 5; i++) {
    be64(chpl, static_cast<uint64_t>(i) * 90000ull * 10000ull);  // i * 90 s in 100 ns units
    chpl.push_back(static_cast<uint8_t>(std::strlen(names[i])));
    put(chpl, names[i]);
  }
  Bytes udta = box("udta", {box("chpl", chpl)});
  Spec s;
  s.count = 8;
  s.constSize = 4;
  Built b = build({s}, true, udta);
  MemFile f(b.file);
  TrackInfo t;
  Chapter ch[8];
  int n = 0;
  ASSERT_TRUE(readTrackInfo(f, Format::Mp4Aac, t, ch, 8, n));
  ASSERT_EQ(n, 5);
  EXPECT_EQ(ch[4].startMs, 360000u);
  EXPECT_STREQ(ch[2].title, "Three");
  ASSERT_TRUE(readTrackInfo(f, Format::Mp4Aac, t, ch, 3, n));
  EXPECT_EQ(n, 3);
}

TEST(Mp4Tags, QuickTimeChaptersUtf16AndUtf8) {
  auto textSample = [](const Bytes& body) {
    Bytes b;
    be16(b, static_cast<uint32_t>(body.size()));
    put(b, body);
    return b;
  };
  std::vector<Bytes> samples = {textSample(str2("Plain")), textSample(Bytes{0xFE, 0xFF, 0x00, 'U', 0x00, 0xE9}),
                                textSample(str2("\xE2\x82\xAC uro"))};
  Spec audio;
  audio.id = 1;
  audio.count = 40;
  audio.constSize = 5;
  audio.chapRef = 2;
  Spec chap;
  chap.id = 2;
  chap.handler = "text";
  chap.entry = "text";
  chap.withEsds = false;
  chap.timescale = 1000;
  chap.count = 3;
  for (const Bytes& s : samples) chap.sizes.push_back(static_cast<uint32_t>(s.size()));
  chap.stsc = {{1, 2, 1}, {2, 1, 1}};
  chap.stts = {{1, 1500}, {1, 2500}, {1, 3000}};
  chap.content = [&](uint32_t i, uint32_t) { return samples[i]; };
  Built b = build({audio, chap});
  MemFile f(b.file);
  TrackInfo t;
  Chapter ch[8];
  int n = 0;
  ASSERT_TRUE(readTrackInfo(f, Format::Mp4Aac, t, ch, 8, n));
  ASSERT_EQ(n, 3);
  EXPECT_EQ(ch[0].startMs, 0u);
  EXPECT_STREQ(ch[0].title, "Plain");
  EXPECT_EQ(ch[1].startMs, 1500u);
  EXPECT_STREQ(ch[1].title, "U\xC3\xA9");
  EXPECT_EQ(ch[2].startMs, 4000u);
  EXPECT_STREQ(ch[2].title, "\xE2\x82\xAC uro");
}

TEST(Mp4Parse, NotMp4AndTruncated) {
  Bytes junk(300, 0xAB);
  MemFile f(junk);
  Mp4Parsed p;
  EXPECT_FALSE(mp4Parse(f, p, nullptr, nullptr, 0, nullptr));
  Spec s;
  s.count = 40;
  s.constSize = 7;
  Built b = build({s});
  for (size_t cut : {size_t(40), size_t(100), size_t(200), b.file.size() / 2}) {
    Bytes t(b.file.begin(), b.file.begin() + static_cast<long>(cut));
    MemFile tf(t);
    TrackInfo ti;
    int n;
    readTrackInfo(tf, Format::Mp4Aac, ti, nullptr, 0, n);  // must not crash
  }
}

// A corrupt sector can leave any 64-bit size in an atom header.
TEST(Mp4Atoms, A64BitSizeNearTheTopDoesNotWrapBackwards) {
  // MemFile that gives up after a bounded number of reads: the old parser
  // went round for ever (the atom's end wrapped to before its start).
  class Counted : public MemFile {
   public:
    using MemFile::MemFile;
    int reads = 0;
    int32_t read(void* dst, uint32_t n) override { return ++reads > 5000 ? -1 : MemFile::read(dst, n); }
  };
  Bytes file;
  const auto be = [&file](uint64_t v, int bytes) {
    for (int i = bytes - 1; i >= 0; i--) file.push_back(static_cast<uint8_t>(v >> (8 * i)));
  };
  be(16, 4);
  file.insert(file.end(), {'f', 't', 'y', 'p', 'M', '4', 'A', ' ', 0, 0, 0, 0});
  be(1, 4);  // size 1: the real size follows as 64 bits
  file.insert(file.end(), {'f', 'r', 'e', 'e'});
  be(0xFFFFFFFFFFFFFFF0ull, 8);
  file.resize(file.size() + 64, 0);

  Counted probe(file);
  Mp4Atom a;
  ASSERT_TRUE(mp4NextAtom(probe, 16, file.size(), a));
  EXPECT_EQ(a.end, file.size());  // clipped to its parent, never before its own start
  EXPECT_GT(a.end, a.start);

  Counted f(file);
  Mp4Parsed p;
  EXPECT_FALSE(mp4Parse(f, p, nullptr, nullptr, 0, nullptr));
  EXPECT_LT(f.reads, 5000);
  Counted g(file);
  TrackInfo ti;
  int n = 0;
  readTrackInfo(g, Format::Mp4Aac, ti, nullptr, 0, n);
  EXPECT_LT(g.reads, 5000);
}
