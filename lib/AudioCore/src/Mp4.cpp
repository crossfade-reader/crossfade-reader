#include "Mp4.h"

#include <cstring>

#include "Id3.h"
#include "Text.h"

namespace audio {
namespace {

uint32_t be32(const uint8_t* p) {
  return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
         (static_cast<uint32_t>(p[2]) << 8) | p[3];
}
uint16_t be16(const uint8_t* p) { return static_cast<uint16_t>((p[0] << 8) | p[1]); }
uint64_t be64(const uint8_t* p) { return (static_cast<uint64_t>(be32(p)) << 32) | be32(p + 4); }

struct Parser {
  AudioFile& f;
  Mp4Parsed& out;
  TrackInfo* ti;
  Chapter* ch;
  int maxCh;
  int* chCount;
  bool haveMoov = false;
  bool chplDone = false;
  uint16_t coverPrio = 0;
};

bool readStr(Parser& p, uint64_t off, uint32_t len, char* dst, size_t cap) {
  uint8_t buf[200];
  if (len > sizeof(buf)) len = sizeof(buf);
  if (!p.f.readAt(off, buf, len)) return false;
  Utf8Out o(dst, cap);
  o.putUtf8(buf, len);
  return true;
}

void parseIlstItem(Parser& p, const Mp4Atom& item) {
  if (!p.ti) return;
  Mp4Atom d;
  uint64_t pos = item.dataOff;
  while (mp4NextAtom(p.f, pos, item.end, d)) {
    pos = d.end;
    if (d.type != fourcc('d', 'a', 't', 'a') || d.end < d.dataOff + 8) continue;
    uint8_t hdr[8];
    if (!p.f.readAt(d.dataOff, hdr, 8)) return;
    const uint32_t dtype = be32(hdr) & 0xFFFFFF;
    const uint64_t pOff = d.dataOff + 8;
    const uint32_t pLen = static_cast<uint32_t>(d.end - pOff);
    TrackInfo& t = *p.ti;
    switch (item.type) {
      case fourcc(0xA9, 'n', 'a', 'm'):
        readStr(p, pOff, pLen, t.title, sizeof(t.title));
        return;
      case fourcc(0xA9, 'A', 'R', 'T'):
        readStr(p, pOff, pLen, t.artist, sizeof(t.artist));
        return;
      case fourcc('a', 'A', 'R', 'T'):
        readStr(p, pOff, pLen, t.albumArtist, sizeof(t.albumArtist));
        return;
      case fourcc(0xA9, 'a', 'l', 'b'):
        readStr(p, pOff, pLen, t.album, sizeof(t.album));
        return;
      case fourcc(0xA9, 'n', 'r', 't'):  // narrator
        readStr(p, pOff, pLen, t.narrator, sizeof(t.narrator));
        return;
      case fourcc(0xA9, 'w', 'r', 't'):  // composer: the reader, as audiobook tools write it, unless ©nrt says
        if (!t.narrator[0]) readStr(p, pOff, pLen, t.narrator, sizeof(t.narrator));
        return;
      case fourcc(0xA9, 'g', 'e', 'n'):
        readStr(p, pOff, pLen, t.genre, sizeof(t.genre));
        return;
      case fourcc('g', 'n', 'r', 'e'): {
        uint8_t g[2];
        if (!t.genre[0] && pLen >= 2 && p.f.readAt(pOff, g, 2)) {
          const char* n = id3GenreName(be16(g) - 1);
          if (n) copyTrunc(t.genre, sizeof(t.genre), n);
        }
        return;
      }
      case fourcc(0xA9, 'd', 'a', 'y'): {
        char tmp[16];
        readStr(p, pOff, pLen < 15 ? pLen : 15, tmp, sizeof(tmp));
        t.year = parseYear(tmp);
        return;
      }
      case fourcc('t', 'r', 'k', 'n'):
      case fourcc('d', 'i', 's', 'k'): {
        uint8_t b[8] = {};
        if (pLen >= 6 && p.f.readAt(pOff, b, 6)) {
          if (item.type == fourcc('t', 'r', 'k', 'n')) {
            t.trackNo = be16(b + 2);
            t.trackTotal = be16(b + 4);
          } else {
            t.discNo = be16(b + 2);
          }
        }
        return;
      }
      case fourcc('c', 'o', 'v', 'r'): {
        if (t.coverType != CoverType::None) return;
        if (dtype == 13)
          t.coverType = CoverType::Jpeg;
        else if (dtype == 14)
          t.coverType = CoverType::Png;
        else
          return;
        t.coverOffset = pOff;
        t.coverLength = pLen;
        return;
      }
      default:
        return;
    }
  }
}

void parseMeta(Parser& p, const Mp4Atom& meta) {
  uint64_t pos = meta.dataOff + 4;  // full box
  Mp4Atom a;
  // Some QuickTime files have a plain 'meta' without the version field.
  if (mp4NextAtom(p.f, meta.dataOff, meta.end, a) && a.type == fourcc('h', 'd', 'l', 'r')) pos = meta.dataOff;
  while (mp4NextAtom(p.f, pos, meta.end, a)) {
    pos = a.end;
    if (a.type != fourcc('i', 'l', 's', 't')) continue;
    Mp4Atom item;
    uint64_t ip = a.dataOff;
    while (mp4NextAtom(p.f, ip, a.end, item)) {
      ip = item.end;
      parseIlstItem(p, item);
    }
  }
}

void parseChpl(Parser& p, const Mp4Atom& a) {
  if (!p.ch || !p.chCount || p.chplDone) return;
  uint8_t h[9];
  if (!p.f.readAt(a.dataOff, h, 9)) return;
  // version(1) flags(3) reserved(4) count(1)
  uint32_t count = h[8];
  uint64_t pos = a.dataOff + 9;
  p.chplDone = true;
  *p.chCount = 0;
  for (uint32_t i = 0; i < count && *p.chCount < p.maxCh; i++) {
    uint8_t e[9];
    if (pos + 9 > a.end || !p.f.readAt(pos, e, 9)) break;
    const uint64_t t100ns = be64(e);
    const uint32_t len = e[8];
    Chapter& c = p.ch[*p.chCount];
    c.startMs = static_cast<uint32_t>(t100ns / 10000);
    c.title[0] = 0;
    readStr(p, pos + 9, len, c.title, sizeof(c.title));
    pos += 9 + len;
    (*p.chCount)++;
  }
}

void parseUdta(Parser& p, const Mp4Atom& udta) {
  Mp4Atom a;
  uint64_t pos = udta.dataOff;
  while (mp4NextAtom(p.f, pos, udta.end, a)) {
    pos = a.end;
    if (a.type == fourcc('c', 'h', 'p', 'l'))
      parseChpl(p, a);
    else if (a.type == fourcc('m', 'e', 't', 'a'))
      parseMeta(p, a);
  }
}

// MPEG-4 descriptor length (1..4 bytes, 7 bits each).
bool descLen(const uint8_t* b, int n, int& i, uint32_t& len) {
  len = 0;
  for (int k = 0; k < 4; k++) {
    if (i >= n) return false;
    const uint8_t c = b[i++];
    len = (len << 7) | (c & 0x7F);
    if (!(c & 0x80)) return true;
  }
  return true;
}

void parseEsds(Parser& p, const Mp4Atom& a, Mp4Trak& t) {
  uint8_t b[96];
  uint32_t n = static_cast<uint32_t>(a.end - a.dataOff);
  if (n > sizeof(b)) n = sizeof(b);
  if (n < 8 || !p.f.readAt(a.dataOff, b, n)) return;
  int i = 4;  // version/flags
  uint32_t len;
  if (b[i] == 0x03) {
    i++;
    if (!descLen(b, static_cast<int>(n), i, len)) return;
    if (i + 3 > static_cast<int>(n)) return;
    const uint8_t fl = b[i + 2];
    i += 3;
    if (fl & 0x80) i += 2;
    if (fl & 0x40) {
      if (i >= static_cast<int>(n)) return;
      i += 1 + b[i];
    }
    if (fl & 0x20) i += 2;
  }
  if (i >= static_cast<int>(n) || b[i] != 0x04) return;
  i++;
  if (!descLen(b, static_cast<int>(n), i, len)) return;
  if (i + 13 > static_cast<int>(n)) return;
  t.objectType = b[i];
  t.avgBitrate = be32(b + i + 9);
  i += 13;
  if (i < static_cast<int>(n) && b[i] == 0x05) {
    i++;
    if (!descLen(b, static_cast<int>(n), i, len)) return;
    if (len > sizeof(t.asc)) len = sizeof(t.asc);
    if (i + static_cast<int>(len) > static_cast<int>(n)) len = static_cast<uint32_t>(static_cast<int>(n) - i);
    std::memcpy(t.asc, b + i, len);
    t.ascLen = static_cast<uint8_t>(len);
  }
}

void parseStsd(Parser& p, const Mp4Atom& a, Mp4Trak& t) {
  uint8_t h[8];
  if (!p.f.readAt(a.dataOff, h, 8) || be32(h + 4) == 0) return;
  Mp4Atom e;
  if (!mp4NextAtom(p.f, a.dataOff + 8, a.end, e)) return;
  t.entryType = e.type;
  if (e.type != fourcc('m', 'p', '4', 'a')) return;
  uint8_t s[28];
  if (!p.f.readAt(e.dataOff, s, 28)) return;
  const uint16_t ver = be16(s + 8);
  t.channels = be16(s + 16);
  t.sampleRate = be32(s + 24) >> 16;
  uint64_t pos = e.dataOff + 28;
  if (ver == 1)
    pos += 16;
  else if (ver == 2)
    pos += 36;
  Mp4Atom c;
  while (mp4NextAtom(p.f, pos, e.end, c)) {
    pos = c.end;
    if (c.type == fourcc('e', 's', 'd', 's'))
      parseEsds(p, c, t);
    else if (c.type == fourcc('w', 'a', 'v', 'e')) {
      Mp4Atom w;
      uint64_t wp = c.dataOff;
      while (mp4NextAtom(p.f, wp, c.end, w)) {
        wp = w.end;
        if (w.type == fourcc('e', 's', 'd', 's')) parseEsds(p, w, t);
      }
    }
  }
}

void parseStbl(Parser& p, const Mp4Atom& stbl, Mp4Trak& t) {
  Mp4Atom a;
  uint64_t pos = stbl.dataOff;
  while (mp4NextAtom(p.f, pos, stbl.end, a)) {
    pos = a.end;
    uint8_t h[12];
    switch (a.type) {
      case fourcc('s', 't', 's', 'd'):
        parseStsd(p, a, t);
        break;
      case fourcc('s', 't', 't', 's'):
        if (p.f.readAt(a.dataOff, h, 8)) {
          t.sttsCount = be32(h + 4);
          t.sttsOff = a.dataOff + 8;
        }
        break;
      case fourcc('s', 't', 's', 'c'):
        if (p.f.readAt(a.dataOff, h, 8)) {
          t.stscCount = be32(h + 4);
          t.stscOff = a.dataOff + 8;
        }
        break;
      case fourcc('s', 't', 's', 'z'):
        if (p.f.readAt(a.dataOff, h, 12)) {
          t.constSampleSize = be32(h + 4);
          t.stszCount = be32(h + 8);
          t.stszOff = a.dataOff + 12;
        }
        break;
      case fourcc('s', 't', 'c', 'o'):
      case fourcc('c', 'o', '6', '4'):
        if (p.f.readAt(a.dataOff, h, 8)) {
          t.stcoCount = be32(h + 4);
          t.stcoOff = a.dataOff + 8;
          t.co64 = a.type == fourcc('c', 'o', '6', '4');
        }
        break;
      default:
        break;
    }
  }
}

void parseTrak(Parser& p, const Mp4Atom& trak) {
  if (p.out.ntraks >= Mp4Parsed::kMaxTraks) return;
  Mp4Trak t;
  std::memset(&t, 0, sizeof(t));
  Mp4Atom a;
  uint64_t pos = trak.dataOff;
  while (mp4NextAtom(p.f, pos, trak.end, a)) {
    pos = a.end;
    uint8_t h[40];
    if (a.type == fourcc('t', 'k', 'h', 'd')) {
      if (p.f.readAt(a.dataOff, h, 24)) t.trackId = h[0] == 1 ? be32(h + 20) : be32(h + 12);
    } else if (a.type == fourcc('t', 'r', 'e', 'f')) {
      Mp4Atom r;
      uint64_t rp = a.dataOff;
      while (mp4NextAtom(p.f, rp, a.end, r)) {
        rp = r.end;
        if (r.type == fourcc('c', 'h', 'a', 'p') && r.end >= r.dataOff + 4 && p.f.readAt(r.dataOff, h, 4))
          t.chapRef = be32(h);
      }
    } else if (a.type == fourcc('m', 'd', 'i', 'a')) {
      Mp4Atom m;
      uint64_t mp = a.dataOff;
      while (mp4NextAtom(p.f, mp, a.end, m)) {
        mp = m.end;
        if (m.type == fourcc('m', 'd', 'h', 'd')) {
          if (p.f.readAt(m.dataOff, h, 32)) {
            if (h[0] == 1) {
              t.timescale = be32(h + 20);
              t.duration = be64(h + 24);
            } else {
              t.timescale = be32(h + 12);
              t.duration = be32(h + 16);
            }
          }
        } else if (m.type == fourcc('h', 'd', 'l', 'r')) {
          if (p.f.readAt(m.dataOff, h, 12)) t.handler = be32(h + 8);
        } else if (m.type == fourcc('m', 'i', 'n', 'f')) {
          Mp4Atom s;
          uint64_t sp = m.dataOff;
          while (mp4NextAtom(p.f, sp, m.end, s)) {
            sp = s.end;
            if (s.type == fourcc('s', 't', 'b', 'l')) parseStbl(p, s, t);
          }
        }
      }
    }
  }
  p.out.traks[p.out.ntraks++] = t;
}

void parseMoov(Parser& p, const Mp4Atom& moov) {
  Mp4Atom a;
  uint64_t pos = moov.dataOff;
  while (mp4NextAtom(p.f, pos, moov.end, a)) {
    pos = a.end;
    switch (a.type) {
      case fourcc('t', 'r', 'a', 'k'):
        parseTrak(p, a);
        break;
      case fourcc('u', 'd', 't', 'a'):
        parseUdta(p, a);
        break;
      case fourcc('m', 'e', 't', 'a'):
        parseMeta(p, a);
        break;
      default:
        break;
    }
  }
}

}  // namespace

bool mp4NextAtom(AudioFile& f, uint64_t pos, uint64_t parentEnd, Mp4Atom& a) {
  if (pos + 8 > parentEnd) return false;
  uint8_t h[16];
  if (!f.readAt(pos, h, 8)) return false;
  uint64_t size = be32(h);
  a.type = be32(h + 4);
  a.start = pos;
  uint32_t hs = 8;
  if (size == 1) {
    if (pos + 16 > parentEnd || !f.readAt(pos + 8, h + 8, 8)) return false;
    size = be64(h + 8);
    hs = 16;
  } else if (size == 0) {
    size = parentEnd - pos;
  }
  if (size < hs) return false;
  // Clip truncated atoms to the parent before adding: a 64-bit size near the
  // top (a corrupt header) made pos + size wrap to before the atom, and every
  // caller's "pos = a.end" then went round for ever.
  if (size > parentEnd - pos) size = parentEnd - pos;
  a.dataOff = pos + hs;
  a.end = pos + size;
  return true;
}

bool mp4Parse(AudioFile& f, Mp4Parsed& out, TrackInfo* ti, Chapter* chapters, int maxChapters, int* chapterCount) {
  std::memset(&out, 0, sizeof(out));
  out.audioIdx = -1;
  Parser p{f, out, ti, chapters, maxChapters, chapterCount};
  Mp4Atom a;
  uint64_t pos = 0;
  const uint64_t size = f.size();
  while (mp4NextAtom(f, pos, size, a)) {
    pos = a.end;
    if (a.type == fourcc('m', 'o', 'o', 'v')) {
      parseMoov(p, a);
      p.haveMoov = true;
      break;
    }
  }
  if (!p.haveMoov) return false;
  for (int i = 0; i < out.ntraks; i++) {
    if (out.traks[i].entryType == fourcc('m', 'p', '4', 'a') && out.traks[i].stszCount && out.traks[i].timescale) {
      out.audioIdx = i;
      break;
    }
  }
  return true;
}

// ---- sample cursor ----------------------------------------------------------------------------

const uint8_t* Mp4Samples::Table::entry(uint32_t i) {
  if (i >= count) return nullptr;
  if (i < base || i >= base + n || n == 0) {
    const uint32_t per = sizeof(win) / es;
    uint32_t want = count - i;
    if (want > per) want = per;
    if (!f->readAt(off + static_cast<uint64_t>(i) * es, win, want * es)) return nullptr;
    base = i;
    n = want;
  }
  return win + static_cast<size_t>(i - base) * es;
}

bool Mp4Samples::init(AudioFile* f, const Mp4Trak& t) {
  f_ = f;
  t_ = t;
  if (!t.stszCount || !t.stscCount || !t.stcoCount || !t.sttsCount) return false;
  stts_.init(f, t.sttsOff, t.sttsCount, 8);
  stsc_.init(f, t.stscOff, t.stscCount, 12);
  stsz_.init(f, t.stszOff, t.constSampleSize ? 0 : t.stszCount, 4);
  stco_.init(f, t.stcoOff, t.stcoCount, t.co64 ? 8 : 4);
  return seekSample(0);
}

bool Mp4Samples::sizeOf(uint32_t s, uint32_t& size) {
  if (t_.constSampleSize) {
    size = t_.constSampleSize;
    return true;
  }
  const uint8_t* e = stsz_.entry(s);
  if (!e) return false;
  size = rd32(e);
  return true;
}

bool Mp4Samples::loadRun(uint32_t run) {
  const uint8_t* e = stsc_.entry(run);
  if (!e) return false;
  run_ = run;
  runFirst_ = rd32(e) ? rd32(e) - 1 : 0;
  runSpc_ = rd32(e + 4);
  if (!runSpc_) return false;
  if (run + 1 < t_.stscCount) {
    const uint8_t* n = stsc_.entry(run + 1);
    if (!n) return false;
    runEnd_ = rd32(n) ? rd32(n) - 1 : 0;
  } else {
    runEnd_ = t_.stcoCount;
  }
  return true;
}

bool Mp4Samples::enterChunk(uint32_t chunk) {
  const uint8_t* e = stco_.entry(chunk);
  if (!e) return false;
  chunk_ = chunk;
  chunkOff_ = t_.co64 ? ((static_cast<uint64_t>(rd32(e)) << 32) | rd32(e + 4)) : rd32(e);
  return true;
}

bool Mp4Samples::loadStts(uint32_t idx) {
  const uint8_t* e = stts_.entry(idx);
  if (!e) return false;
  sttsIdx_ = idx;
  sttsLeft_ = rd32(e);
  delta_ = rd32(e + 4);
  return true;
}

bool Mp4Samples::seekSample(uint32_t n) {
  valid_ = false;
  if (n >= t_.stszCount) {
    sample_ = t_.stszCount;
    return false;
  }
  // locate the chunk
  uint64_t s = 0;
  uint32_t run = 0;
  for (;; run++) {
    if (!loadRun(run)) return false;
    const uint64_t nChunks = runEnd_ > runFirst_ ? runEnd_ - runFirst_ : 0;
    const uint64_t inRun = nChunks * runSpc_;
    if (run + 1 >= t_.stscCount || n < s + inRun) {
      const uint64_t rel = n - s;
      const uint32_t chunk = runFirst_ + static_cast<uint32_t>(rel / runSpc_);
      idxInChunk_ = static_cast<uint32_t>(rel % runSpc_);
      if (!enterChunk(chunk)) return false;
      const uint32_t first = n - idxInChunk_;
      offInChunk_ = 0;
      if (t_.constSampleSize) {
        offInChunk_ = static_cast<uint64_t>(idxInChunk_) * t_.constSampleSize;
      } else {
        for (uint32_t k = first; k < n; k++) {
          uint32_t sz;
          if (!sizeOf(k, sz)) return false;
          offInChunk_ += sz;
        }
      }
      break;
    }
    s += inRun;
  }
  sample_ = n;
  // time of sample n
  uint64_t acc = 0, idx = 0;
  for (uint32_t i = 0; i < t_.sttsCount; i++) {
    const uint8_t* e = stts_.entry(i);
    if (!e) return false;
    const uint32_t cnt = rd32(e), d = rd32(e + 4);
    if (n < idx + cnt) {
      time_ = acc + static_cast<uint64_t>(n - idx) * d;
      sttsIdx_ = i;
      sttsLeft_ = cnt - static_cast<uint32_t>(n - idx);
      delta_ = d;
      valid_ = true;
      return true;
    }
    acc += static_cast<uint64_t>(cnt) * d;
    idx += cnt;
  }
  // stts shorter than stsz: continue with the last delta
  time_ = acc;
  sttsLeft_ = 0xFFFFFFFFu;
  sttsIdx_ = t_.sttsCount;
  valid_ = true;
  return true;
}

bool Mp4Samples::seekTicks(uint64_t ticks) {
  uint64_t acc = 0, idx = 0;
  for (uint32_t i = 0; i < t_.sttsCount; i++) {
    const uint8_t* e = stts_.entry(i);
    if (!e) return false;
    const uint32_t cnt = rd32(e), d = rd32(e + 4);
    const uint64_t span = static_cast<uint64_t>(cnt) * d;
    if (ticks < acc + span) {
      return seekSample(static_cast<uint32_t>(idx + (d ? (ticks - acc) / d : 0)));
    }
    acc += span;
    idx += cnt;
  }
  return seekSample(t_.stszCount);
}

uint64_t Mp4Samples::totalTicks() {
  uint64_t acc = 0;
  for (uint32_t i = 0; i < t_.sttsCount; i++) {
    const uint8_t* e = stts_.entry(i);
    if (!e) break;
    acc += static_cast<uint64_t>(rd32(e)) * rd32(e + 4);
  }
  return acc;
}

bool Mp4Samples::current(uint64_t& offset, uint32_t& size) {
  if (!valid_ || !sizeOf(sample_, size)) return false;
  offset = chunkOff_ + offInChunk_;
  return true;
}

bool Mp4Samples::advance() {
  if (!valid_) return false;
  uint32_t sz;
  if (!sizeOf(sample_, sz)) {
    valid_ = false;
    return false;
  }
  offInChunk_ += sz;
  time_ += delta_;
  sample_++;
  idxInChunk_++;
  if (sample_ >= t_.stszCount) {
    valid_ = false;
    return false;
  }
  if (sttsLeft_ != 0xFFFFFFFFu && --sttsLeft_ == 0) {
    if (sttsIdx_ + 1 < t_.sttsCount) {
      if (!loadStts(sttsIdx_ + 1)) {
        valid_ = false;
        return false;
      }
    } else {
      sttsLeft_ = 0xFFFFFFFFu;
    }
  }
  if (idxInChunk_ >= runSpc_) {
    idxInChunk_ = 0;
    offInChunk_ = 0;
    if (chunk_ + 1 >= runEnd_ && run_ + 1 < t_.stscCount) {
      if (!loadRun(run_ + 1)) {
        valid_ = false;
        return false;
      }
    }
    if (!enterChunk(chunk_ + 1)) {
      valid_ = false;
      return false;
    }
  }
  return true;
}

bool parseAsc(const uint8_t* d, int n, int& aot, uint32_t& rate, int& chanCfg) {
  static const uint32_t kRates[13] = {96000, 88200, 64000, 48000, 44100, 32000, 24000,
                                      22050, 16000, 12000, 11025, 8000,  7350};
  int bit = 0;
  auto get = [&](int cnt) -> uint32_t {
    uint32_t v = 0;
    for (int i = 0; i < cnt; i++, bit++) {
      const int byte = bit >> 3;
      const int b = byte < n ? (d[byte] >> (7 - (bit & 7))) & 1 : 0;
      v = (v << 1) | static_cast<uint32_t>(b);
    }
    return v;
  };
  if (n < 2) return false;
  aot = static_cast<int>(get(5));
  if (aot == 31) aot = 32 + static_cast<int>(get(6));
  const uint32_t idx = get(4);
  if (idx == 15)
    rate = get(24);
  else if (idx < 13)
    rate = kRates[idx];
  else
    return false;
  chanCfg = static_cast<int>(get(4));
  if (aot == 5 || aot == 29) {  // explicit SBR: extension rate, then the core object type
    const uint32_t ei = get(4);
    if (ei == 15) get(24);
    aot = static_cast<int>(get(5));
    if (aot == 31) aot = 32 + static_cast<int>(get(6));
  }
  return true;
}

}  // namespace audio
