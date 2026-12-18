#include "Id3.h"

#include <cstring>

#include "Alloc.h"
#include "Text.h"

namespace audio {
namespace {

const char* const kGenres[80] = {"Blues",
                                 "Classic Rock",
                                 "Country",
                                 "Dance",
                                 "Disco",
                                 "Funk",
                                 "Grunge",
                                 "Hip-Hop",
                                 "Jazz",
                                 "Metal",
                                 "New Age",
                                 "Oldies",
                                 "Other",
                                 "Pop",
                                 "R&B",
                                 "Rap",
                                 "Reggae",
                                 "Rock",
                                 "Techno",
                                 "Industrial",
                                 "Alternative",
                                 "Ska",
                                 "Death Metal",
                                 "Pranks",
                                 "Soundtrack",
                                 "Euro-Techno",
                                 "Ambient",
                                 "Trip-Hop",
                                 "Vocal",
                                 "Jazz+Funk",
                                 "Fusion",
                                 "Trance",
                                 "Classical",
                                 "Instrumental",
                                 "Acid",
                                 "House",
                                 "Game",
                                 "Sound Clip",
                                 "Gospel",
                                 "Noise",
                                 "AlternRock",
                                 "Bass",
                                 "Soul",
                                 "Punk",
                                 "Space",
                                 "Meditative",
                                 "Instrumental Pop",
                                 "Instrumental Rock",
                                 "Ethnic",
                                 "Gothic",
                                 "Darkwave",
                                 "Techno-Industrial",
                                 "Electronic",
                                 "Pop-Folk",
                                 "Eurodance",
                                 "Dream",
                                 "Southern Rock",
                                 "Comedy",
                                 "Cult",
                                 "Gangsta",
                                 "Top 40",
                                 "Christian Rap",
                                 "Pop/Funk",
                                 "Jungle",
                                 "Native American",
                                 "Cabaret",
                                 "New Wave",
                                 "Psychedelic",
                                 "Rave",
                                 "Showtunes",
                                 "Trailer",
                                 "Lo-Fi",
                                 "Tribal",
                                 "Acid Punk",
                                 "Acid Jazz",
                                 "Polka",
                                 "Retro",
                                 "Musical",
                                 "Rock & Roll",
                                 "Hard Rock"};

uint32_t be32(const uint8_t* p) {
  return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
         (static_cast<uint32_t>(p[2]) << 8) | p[3];
}
uint32_t synchsafe(const uint8_t* p) {
  return (static_cast<uint32_t>(p[0] & 0x7F) << 21) | (static_cast<uint32_t>(p[1] & 0x7F) << 14) |
         (static_cast<uint32_t>(p[2] & 0x7F) << 7) | (p[3] & 0x7F);
}

size_t deunsync(uint8_t* b, size_t n) {
  size_t o = 0;
  for (size_t i = 0; i < n; i++) {
    b[o++] = b[i];
    if (b[i] == 0xFF && i + 1 < n && b[i + 1] == 0) i++;
  }
  return o;
}

// Read-only AudioFile over a memory block (the de-unsynchronised tag body).
class BufFile : public AudioFile {
 public:
  BufFile(const uint8_t* d, uint32_t n) : d_(d), n_(n) {}
  int32_t read(void* dst, uint32_t n) override {
    if (pos_ >= n_) return 0;
    if (n > n_ - pos_) n = n_ - pos_;
    std::memcpy(dst, d_ + pos_, n);
    pos_ += n;
    return static_cast<int32_t>(n);
  }
  bool seek(uint64_t p) override {
    if (p > n_) return false;
    pos_ = static_cast<uint32_t>(p);
    return true;
  }
  uint64_t tell() const override { return pos_; }
  uint64_t size() const override { return n_; }

 private:
  const uint8_t* d_;
  uint32_t n_, pos_ = 0;
};

struct Ctx {
  TrackInfo* ti;
  Chapter* ch;
  int maxCh;
  int* chCount;
  bool allowCover;
  int coverPrio;
  int ver;
  bool tagUnsync;
  char* subTitle;  // sub-frame mode: only TIT2, into this buffer
  size_t subTitleCap;
};

bool idIs(const char* id, const char* s) { return std::memcmp(id, s, 4) == 0; }

bool asciiEqualNoCase(const char* a, const char* b) {
  for (; *a && *b; a++, b++) {
    const char x = (*a >= 'a' && *a <= 'z') ? static_cast<char>(*a - 32) : *a;
    const char y = (*b >= 'a' && *b <= 'z') ? static_cast<char>(*b - 32) : *b;
    if (x != y) return false;
  }
  return *a == *b;
}

void mapId22(char* id) {
  struct M {
    const char* a;
    const char* b;
  };
  static const M m[] = {{"TT2", "TIT2"}, {"TP1", "TPE1"}, {"TP2", "TPE2"}, {"TAL", "TALB"},
                        {"TCO", "TCON"}, {"TRK", "TRCK"}, {"TPA", "TPOS"}, {"TYE", "TYER"},
                        {"PIC", "APIC"}, {"TCM", "TCOM"}, {"TXX", "TXXX"}};
  for (const M& e : m) {
    if (std::memcmp(id, e.a, 3) == 0) {
      std::memcpy(id, e.b, 4);
      return;
    }
  }
  id[0] = 0;  // uninteresting
}

void setGenre(const char* s, char* dst, size_t cap) {
  // "(13)", "(13)Rock", "13" or plain text
  if (s[0] == '(' && s[1] >= '0' && s[1] <= '9') {
    int n = 0;
    const char* p = s + 1;
    while (*p >= '0' && *p <= '9') n = n * 10 + (*p++ - '0');
    if (*p == ')') {
      p++;
      if (*p && *p != '(') {
        copyTrunc(dst, cap, p);
        return;
      }
      const char* g = id3GenreName(n);
      if (g) copyTrunc(dst, cap, g);
      return;
    }
  }
  bool digits = s[0] != 0;
  int n = 0;
  for (const char* p = s; *p; p++) {
    if (*p < '0' || *p > '9') {
      digits = false;
      break;
    }
    n = n * 10 + (*p - '0');
    if (n > 1000) break;
  }
  if (digits) {
    const char* g = id3GenreName(n);
    if (g) copyTrunc(dst, cap, g);
    return;
  }
  copyTrunc(dst, cap, s);
}

bool parseFrames(AudioFile& src, uint64_t pos, uint64_t end, Ctx& c, int depth);

void handleChap(AudioFile& src, uint64_t dataPos, uint32_t size, Ctx& c, int depth) {
  if (!c.ch || !c.chCount || depth > 0) return;
  uint8_t buf[80];
  const uint32_t n = size < sizeof(buf) ? size : static_cast<uint32_t>(sizeof(buf));
  if (!src.readAt(dataPos, buf, n)) return;
  uint32_t i = 0;
  while (i < n && buf[i]) i++;
  if (i + 1 + 16 > size || i >= n) return;
  // element id may be longer than our buffer only for absurd tags
  uint8_t t[4];
  if (!src.readAt(dataPos + i + 1, t, 4)) return;
  const uint32_t startMs = be32(t);
  if (*c.chCount >= c.maxCh) return;
  Chapter& ch = c.ch[*c.chCount];
  ch.startMs = startMs;
  ch.title[0] = 0;
  Ctx sub = c;
  sub.subTitle = ch.title;
  sub.subTitleCap = sizeof(ch.title);
  sub.allowCover = false;
  parseFrames(src, dataPos + i + 1 + 16, dataPos + size, sub, depth + 1);
  (*c.chCount)++;
}

void handleApic(AudioFile& src, uint64_t dataPos, uint32_t size, Ctx& c) {
  if (!c.allowCover || size < 8) return;
  uint8_t buf[320];
  const uint32_t n = size < sizeof(buf) ? size : static_cast<uint32_t>(sizeof(buf));
  if (!src.readAt(dataPos, buf, n)) return;
  const uint8_t enc = buf[0];
  uint32_t i = 1;
  if (c.ver == 2) {
    i += 3;  // image format "JPG"/"PNG"
  } else {
    while (i < n && buf[i]) i++;
    i++;  // mime terminator
  }
  if (i >= n) return;
  const uint8_t type = buf[i++];
  // description
  const bool wide = (enc == 1 || enc == 2);
  if (wide) {
    while (i + 1 < n && !(buf[i] == 0 && buf[i + 1] == 0)) i += 2;
    i += 2;
  } else {
    while (i < n && buf[i]) i++;
    i++;
  }
  if (i >= n || i >= size) return;
  const uint32_t len = size - i;
  uint8_t magic[8] = {};
  if (!src.readAt(dataPos + i, magic, 8)) return;
  CoverType ct = CoverType::None;
  if (magic[0] == 0xFF && magic[1] == 0xD8)
    ct = CoverType::Jpeg;
  else if (magic[0] == 0x89 && magic[1] == 'P' && magic[2] == 'N' && magic[3] == 'G')
    ct = CoverType::Png;
  if (ct == CoverType::None) return;
  const int prio = type == 3 ? 2 : 1;
  if (prio <= c.coverPrio) return;
  c.coverPrio = prio;
  c.ti->coverType = ct;
  c.ti->coverOffset = dataPos + i;
  c.ti->coverLength = len;
}

bool parseFrames(AudioFile& src, uint64_t pos, uint64_t end, Ctx& c, int depth) {
  const int hs = c.ver == 2 ? 6 : 10;
  while (pos + static_cast<uint64_t>(hs) <= end) {
    uint8_t h[10];
    if (!src.readAt(pos, h, static_cast<uint32_t>(hs))) return false;
    if (h[0] == 0) break;  // padding
    char id[4] = {static_cast<char>(h[0]), static_cast<char>(h[1]), static_cast<char>(h[2]),
                  c.ver == 2 ? char(0) : static_cast<char>(h[3])};
    uint32_t size;
    uint8_t f1 = 0, f2 = 0;
    if (c.ver == 2) {
      size = (static_cast<uint32_t>(h[3]) << 16) | (static_cast<uint32_t>(h[4]) << 8) | h[5];
    } else {
      size = c.ver == 3 ? be32(h + 4) : synchsafe(h + 4);
      f1 = h[8];
      f2 = h[9];
    }
    uint64_t dataPos = pos + static_cast<uint64_t>(hs);
    if (size > end - dataPos) break;  // corrupt
    pos = dataPos + size;
    if (c.ver == 2) mapId22(id);
    if (!id[0]) continue;

    bool unsync = c.tagUnsync && c.ver == 4;
    bool skip = false;
    uint32_t extra = 0;
    if (c.ver == 3) {
      if (f2 & 0xC0) skip = true;  // compressed or encrypted
      if (f2 & 0x20) extra += 1;
    } else if (c.ver == 4) {
      if (f2 & 0x0C) skip = true;
      if (f2 & 0x40) extra += 1;
      if (f2 & 0x02) unsync = true;
      if (f2 & 0x01) extra += 4;
    }
    (void)f1;
    if (skip || extra >= size) continue;
    dataPos += extra;
    size -= extra;

    if (idIs(id, "CHAP")) {
      handleChap(src, dataPos, size, c, depth);
      continue;
    }
    if (idIs(id, "APIC")) {
      if (!unsync) handleApic(src, dataPos, size, c);
      continue;
    }
    if (id[0] != 'T') continue;
    const bool isTitle = idIs(id, "TIT2");
    if (c.subTitle) {
      if (!isTitle) continue;
    }
    uint8_t buf[600];
    uint32_t n = size < sizeof(buf) ? size : static_cast<uint32_t>(sizeof(buf));
    if (n < 2 || !src.readAt(dataPos, buf, n)) continue;
    if (unsync) n = static_cast<uint32_t>(deunsync(buf, n));
    if (n < 2) continue;
    char tmp[128];
    Utf8Out o(tmp, c.subTitle ? sizeof(tmp) : sizeof(tmp));
    const size_t used = decodeId3Text(buf[0], buf + 1, n - 1, o);
    TrackInfo& t = *c.ti;
    if (c.subTitle) {
      copyTrunc(c.subTitle, c.subTitleCap, tmp);
    } else if (isTitle) {
      copyTrunc(t.title, sizeof(t.title), tmp);
    } else if (idIs(id, "TPE1")) {
      copyTrunc(t.artist, sizeof(t.artist), tmp);
    } else if (idIs(id, "TPE2")) {
      copyTrunc(t.albumArtist, sizeof(t.albumArtist), tmp);
    } else if (idIs(id, "TALB")) {
      copyTrunc(t.album, sizeof(t.album), tmp);
    } else if (idIs(id, "TCOM")) {
      // The composer: where audiobook tools put the reader, unless a narrator tag says so.
      if (!t.narrator[0]) copyTrunc(t.narrator, sizeof(t.narrator), tmp);
    } else if (idIs(id, "TXXX")) {
      // A user text: its description, then its value. NARRATOR / READER name who reads an audiobook.
      if ((asciiEqualNoCase(tmp, "NARRATOR") || asciiEqualNoCase(tmp, "READER")) && used < n - 1) {
        char value[128];
        Utf8Out v(value, sizeof(value));
        decodeId3Text(buf[0], buf + 1 + used, n - 1 - used, v);
        if (value[0]) copyTrunc(t.narrator, sizeof(t.narrator), value);
      }
    } else if (idIs(id, "TCON")) {
      setGenre(tmp, t.genre, sizeof(t.genre));
    } else if (idIs(id, "TRCK")) {
      parseNumberPair(tmp, t.trackNo, t.trackTotal);
    } else if (idIs(id, "TPOS")) {
      uint16_t dummy = 0;
      parseNumberPair(tmp, t.discNo, dummy);
    } else if (idIs(id, "TYER") || idIs(id, "TDRC")) {
      const uint16_t y = parseYear(tmp);
      if (y && (!t.year || idIs(id, "TDRC"))) t.year = y;
    }
  }
  return true;
}

}  // namespace

const char* id3GenreName(int idx) { return (idx >= 0 && idx < 80) ? kGenres[idx] : nullptr; }

void parseNumberPair(const char* s, uint16_t& a, uint16_t& b) {
  uint32_t x = 0, y = 0;
  const char* p = s;
  while (*p == ' ') p++;
  while (*p >= '0' && *p <= '9' && x < 100000) x = x * 10 + static_cast<uint32_t>(*p++ - '0');
  if (*p == '/') {
    p++;
    while (*p >= '0' && *p <= '9' && y < 100000) y = y * 10 + static_cast<uint32_t>(*p++ - '0');
  }
  a = static_cast<uint16_t>(x > 65535 ? 0 : x);
  b = static_cast<uint16_t>(y > 65535 ? 0 : y);
}

uint16_t parseYear(const char* s) {
  while (*s == ' ') s++;
  for (int i = 0; i < 4; i++)
    if (s[i] < '0' || s[i] > '9') return 0;
  return static_cast<uint16_t>((s[0] - '0') * 1000 + (s[1] - '0') * 100 + (s[2] - '0') * 10 + (s[3] - '0'));
}

uint32_t id3v2TotalSize(AudioFile& f) {
  uint8_t h[10];
  if (f.size() < 10 || !f.readAt(0, h, 10)) return 0;
  if (std::memcmp(h, "ID3", 3) != 0 || h[3] == 0xFF || h[4] == 0xFF) return 0;
  if ((h[6] | h[7] | h[8] | h[9]) & 0x80) return 0;
  uint32_t total = 10 + synchsafe(h + 6);
  if (h[3] == 4 && (h[5] & 0x10)) total += 10;
  return total;
}

bool readId3v2(AudioFile& f, TrackInfo& out, Chapter* chapters, int maxChapters, int& chapterCount) {
  uint8_t h[10];
  if (!id3v2TotalSize(f) || !f.readAt(0, h, 10)) return false;
  const int ver = h[3];
  if (ver < 2 || ver > 4) return true;  // unknown version: tag exists but is unreadable
  const uint8_t flags = h[5];
  const uint32_t bodySize = synchsafe(h + 6);
  uint64_t pos = 10;
  uint64_t end = 10 + static_cast<uint64_t>(bodySize);
  if (end > f.size()) end = f.size();
  if (ver == 2 && (flags & 0x40)) return true;  // compressed v2.2 tag: ignore
  if (ver >= 3 && (flags & 0x40)) {
    uint8_t e[4];
    if (!f.readAt(pos, e, 4)) return true;
    pos += ver == 3 ? 4 + static_cast<uint64_t>(be32(e)) : synchsafe(e);
  }
  Ctx c{};
  c.ti = &out;
  c.ch = chapters;
  c.maxCh = maxChapters;
  c.chCount = &chapterCount;
  c.ver = ver;
  c.allowCover = true;
  c.tagUnsync = (flags & 0x80) != 0;
  const int before = chapterCount;
  if (c.tagUnsync && ver < 4) {
    // The whole body is unsynchronised: decode it into memory (bounded) and parse from there.
    constexpr uint32_t kCap = 96 * 1024;
    uint64_t len = end > pos ? end - pos : 0;
    if (len > kCap) len = kCap;
    uint8_t* mem = static_cast<uint8_t*>(allocate(static_cast<size_t>(len) + 1));
    if (!mem) return true;
    if (f.readAt(pos, mem, static_cast<uint32_t>(len))) {
      const size_t n = deunsync(mem, static_cast<size_t>(len));
      BufFile bf(mem, static_cast<uint32_t>(n));
      c.allowCover = false;
      c.tagUnsync = false;
      parseFrames(bf, 0, n, c, 0);
    }
    release(mem);
  } else {
    parseFrames(f, pos, end, c, 0);
  }
  // chapters: insertion sort by start time
  for (int i = before + 1; i < chapterCount && chapters; i++) {
    Chapter t = chapters[i];
    int j = i - 1;
    while (j >= before && chapters[j].startMs > t.startMs) {
      chapters[j + 1] = chapters[j];
      j--;
    }
    chapters[j + 1] = t;
  }
  return true;
}

bool readId3v1(AudioFile& f, TrackInfo& out) {
  const uint64_t sz = f.size();
  if (sz < 128) return false;
  uint8_t b[128];
  if (!f.readAt(sz - 128, b, 128) || std::memcmp(b, "TAG", 3) != 0) return false;
  auto field = [&](const uint8_t* p, size_t n, char* dst, size_t cap) {
    if (dst[0]) return;
    size_t e = n;
    while (e > 0 && (p[e - 1] == 0 || p[e - 1] == ' ')) e--;
    Utf8Out o(dst, cap);
    for (size_t i = 0; i < e && p[i]; i++) o.put(p[i]);
  };
  field(b + 3, 30, out.title, sizeof(out.title));
  field(b + 33, 30, out.artist, sizeof(out.artist));
  field(b + 63, 30, out.album, sizeof(out.album));
  if (!out.year) {
    char y[5] = {static_cast<char>(b[93]), static_cast<char>(b[94]), static_cast<char>(b[95]), static_cast<char>(b[96]),
                 0};
    out.year = parseYear(y);
  }
  if (b[125] == 0 && b[126] != 0 && !out.trackNo) out.trackNo = b[126];
  if (!out.genre[0]) {
    const char* g = id3GenreName(b[127]);
    if (g) copyTrunc(out.genre, sizeof(out.genre), g);
  }
  return true;
}

}  // namespace audio
