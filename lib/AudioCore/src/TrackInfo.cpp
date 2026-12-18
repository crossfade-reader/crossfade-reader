#include "TrackInfo.h"

#include <cstring>

#include "Alloc.h"
#include "Id3.h"
#include "Mp3.h"
#include "Mp4.h"
#include "Text.h"

namespace audio {
namespace {

uint32_t be32(const uint8_t* p) {
  return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
         (static_cast<uint32_t>(p[2]) << 8) | p[3];
}
uint32_t le32(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) |
         (static_cast<uint32_t>(p[3]) << 24);
}

bool ieq(const char* a, const char* b) {
  for (; *a && *b; a++, b++) {
    const int x = (*a >= 'A' && *a <= 'Z') ? *a + 32 : *a;
    const int y = (*b >= 'A' && *b <= 'Z') ? *b + 32 : *b;
    if (x != y) return false;
  }
  return *a == *b;
}

bool readMp3(AudioFile& f, TrackInfo& t, Chapter* ch, int maxCh, int& chCount) {
  Mp3Scan s;
  const bool ok = scanMp3(f, s);
  readId3v2(f, t, ch, maxCh, chCount);
  readId3v1(f, t);
  if (!ok) return false;
  t.sampleRate = s.hdr.sampleRate;
  t.channels = s.hdr.channels;
  t.durationMs = s.durationMs;
  t.bitrateKbps = s.bitrateKbps;
  return true;
}

// QuickTime chapter track: text samples (u16 length + text) timed by the track's stts.
void readQtChapters(AudioFile& f, const Mp4Parsed& p, Chapter* ch, int maxCh, int& chCount) {
  const Mp4Trak* audio = &p.traks[p.audioIdx];
  uint32_t chapId = audio->chapRef;
  if (!chapId) {
    for (int i = 0; i < p.ntraks && !chapId; i++) chapId = p.traks[i].chapRef;
  }
  if (!chapId) return;
  const Mp4Trak* tt = nullptr;
  for (int i = 0; i < p.ntraks; i++)
    if (p.traks[i].trackId == chapId) tt = &p.traks[i];
  if (!tt || !tt->timescale) return;
  HeapObj<Mp4Samples> curHeap;  // ~1.4 KB: keep it off the task stack
  if (!curHeap.get()) return;
  Mp4Samples& cur = *curHeap.get();
  if (!cur.init(&f, *tt)) return;
  while (cur.valid() && chCount < maxCh) {
    uint64_t off;
    uint32_t size;
    if (!cur.current(off, size)) break;
    const uint64_t ticks = cur.ticks();
    uint8_t buf[200];
    if (size >= 2) {
      uint32_t n = size < sizeof(buf) ? size : static_cast<uint32_t>(sizeof(buf));
      if (f.readAt(off, buf, n)) {
        uint32_t len = static_cast<uint32_t>((buf[0] << 8) | buf[1]);
        if (len > n - 2) len = n - 2;
        Chapter& c = ch[chCount];
        c.startMs = static_cast<uint32_t>(ticks * 1000 / tt->timescale);
        c.title[0] = 0;
        Utf8Out o(c.title, sizeof(c.title));
        if (len >= 2 && ((buf[2] == 0xFE && buf[3] == 0xFF) || (buf[2] == 0xFF && buf[3] == 0xFE))) {
          decodeId3Text(1, buf + 2, len, o);
        } else {
          o.putUtf8(buf + 2, len);
        }
        chCount++;
      }
    }
    cur.advance();
  }
}

bool readMp4(AudioFile& f, TrackInfo& t, Chapter* ch, int maxCh, int& chCount) {
  HeapObj<Mp4Parsed> parsed;  // ~1.2 KB
  if (!parsed.get()) return false;
  Mp4Parsed& p = *parsed.get();
  int chplCount = 0;
  if (!mp4Parse(f, p, &t, ch, maxCh, ch ? &chplCount : nullptr)) return false;
  if (p.audioIdx < 0) return false;
  const Mp4Trak& a = p.traks[p.audioIdx];
  t.sampleRate = a.sampleRate;
  t.channels = static_cast<uint8_t>(a.channels > 2 ? 2 : a.channels);
  {  // the AudioSpecificConfig is more reliable than the sample entry (some muxers always write 2 channels)
    int aot, cfg;
    uint32_t rate;
    if (parseAsc(a.asc, a.ascLen, aot, rate, cfg) && cfg >= 1 && cfg <= 2) t.channels = static_cast<uint8_t>(cfg);
    if (!t.sampleRate) t.sampleRate = rate;
  }
  t.durationMs = static_cast<uint32_t>(a.duration * 1000 / a.timescale);
  if (a.avgBitrate)
    t.bitrateKbps = (a.avgBitrate + 500) / 1000;
  else if (t.durationMs)
    t.bitrateKbps = static_cast<uint32_t>(f.size() * 8 / t.durationMs);
  // ASC may carry a different (core/extension) rate than the sample entry; the entry is what players show.
  if (ch && maxCh > 0) {
    chCount = chplCount;
    if (chCount == 0) readQtChapters(f, p, ch, maxCh, chCount);
  }
  return true;
}

bool readFlac(AudioFile& f, TrackInfo& t, Chapter*, int, int&) {
  uint64_t pos = id3v2TotalSize(f);
  uint8_t h[4];
  if (!f.readAt(pos, h, 4) || std::memcmp(h, "fLaC", 4) != 0) return false;
  pos += 4;
  int pictPrio = 0;
  for (int guard = 0; guard < 64; guard++) {
    uint8_t bh[4];
    if (!f.readAt(pos, bh, 4)) break;
    const bool last = (bh[0] & 0x80) != 0;
    const int type = bh[0] & 0x7F;
    const uint32_t len = (static_cast<uint32_t>(bh[1]) << 16) | (static_cast<uint32_t>(bh[2]) << 8) | bh[3];
    const uint64_t body = pos + 4;
    if (type == 0 && len >= 34) {
      uint8_t si[34];
      if (f.readAt(body, si, 34)) {
        t.sampleRate = (static_cast<uint32_t>(si[10]) << 12) | (static_cast<uint32_t>(si[11]) << 4) | (si[12] >> 4);
        t.channels = static_cast<uint8_t>(((si[12] >> 1) & 7) + 1);
        if (t.channels > 2) t.channels = 2;
        const uint64_t total = (static_cast<uint64_t>(si[13] & 0x0F) << 32) | be32(si + 14);
        if (t.sampleRate) t.durationMs = static_cast<uint32_t>(total * 1000 / t.sampleRate);
      }
    } else if (type == 4) {
      // VORBIS_COMMENT: vendor, count, then len-prefixed "KEY=value"
      uint8_t w[4];
      uint64_t p = body;
      const uint64_t end = body + len;
      if (f.readAt(p, w, 4)) {
        p += 4 + le32(w);
        if (f.readAt(p, w, 4)) {
          uint32_t count = le32(w);
          p += 4;
          for (uint32_t i = 0; i < count && p + 4 <= end; i++) {
            if (!f.readAt(p, w, 4)) break;
            const uint32_t l = le32(w);
            p += 4;
            if (p + l > end) break;
            char kv[160];
            uint32_t n = l < sizeof(kv) - 1 ? l : static_cast<uint32_t>(sizeof(kv) - 1);
            if (!f.readAt(p, kv, n)) break;
            kv[n] = 0;
            p += l;
            char* eq = std::strchr(kv, '=');
            if (!eq) continue;
            *eq = 0;
            const char* v = eq + 1;
            if (ieq(kv, "TITLE"))
              copyTrunc(t.title, sizeof(t.title), v);
            else if (ieq(kv, "ARTIST"))
              copyTrunc(t.artist, sizeof(t.artist), v);
            else if (ieq(kv, "ALBUMARTIST"))
              copyTrunc(t.albumArtist, sizeof(t.albumArtist), v);
            else if (ieq(kv, "ALBUM"))
              copyTrunc(t.album, sizeof(t.album), v);
            else if (ieq(kv, "NARRATOR") || ieq(kv, "READER"))
              copyTrunc(t.narrator, sizeof(t.narrator), v);
            else if (ieq(kv, "COMPOSER")) {
              if (!t.narrator[0]) copyTrunc(t.narrator, sizeof(t.narrator), v);
            } else if (ieq(kv, "GENRE"))
              copyTrunc(t.genre, sizeof(t.genre), v);
            else if (ieq(kv, "DATE") || ieq(kv, "YEAR")) {
              if (!t.year || ieq(kv, "DATE")) t.year = parseYear(v);
            } else if (ieq(kv, "TRACKNUMBER")) {
              uint16_t a = 0, b = 0;
              parseNumberPair(v, a, b);
              t.trackNo = a;
              if (b) t.trackTotal = b;
            } else if (ieq(kv, "TRACKTOTAL") || ieq(kv, "TOTALTRACKS")) {
              uint16_t a = 0, b = 0;
              parseNumberPair(v, a, b);
              t.trackTotal = a;
            } else if (ieq(kv, "DISCNUMBER")) {
              uint16_t a = 0, b = 0;
              parseNumberPair(v, a, b);
              t.discNo = a;
            }
          }
        }
      }
    } else if (type == 6 && len >= 32) {
      uint8_t w[4];
      uint64_t p = body;
      if (f.readAt(p, w, 4)) {
        const uint32_t ptype = be32(w);
        if (f.readAt(p + 4, w, 4)) {
          const uint32_t ml = be32(w);
          p += 8 + ml;
          if (f.readAt(p, w, 4)) {
            const uint32_t dl = be32(w);
            p += 4 + dl + 16;  // description + width/height/depth/colours
            if (f.readAt(p, w, 4)) {
              const uint32_t picLen = be32(w);
              p += 4;
              uint8_t magic[8] = {};
              CoverType ct = CoverType::None;
              if (p + picLen <= body + len && f.readAt(p, magic, 8)) {
                if (magic[0] == 0xFF && magic[1] == 0xD8)
                  ct = CoverType::Jpeg;
                else if (magic[0] == 0x89 && magic[1] == 'P' && magic[2] == 'N' && magic[3] == 'G')
                  ct = CoverType::Png;
              }
              const int prio = ptype == 3 ? 2 : 1;
              if (ct != CoverType::None && prio > pictPrio) {
                pictPrio = prio;
                t.coverType = ct;
                t.coverOffset = p;
                t.coverLength = picLen;
              }
            }
          }
        }
      }
    }
    pos = body + len;
    if (last) break;
  }
  if (t.durationMs) t.bitrateKbps = static_cast<uint32_t>(f.size() * 8 / t.durationMs);
  return t.sampleRate != 0;
}

}  // namespace

Format formatFromPath(const char* path) {
  if (!path) return Format::Unknown;
  const char* dot = std::strrchr(path, '.');
  if (!dot) return Format::Unknown;
  if (ieq(dot, ".mp3")) return Format::Mp3;
  if (ieq(dot, ".m4a") || ieq(dot, ".m4b") || ieq(dot, ".mp4")) return Format::Mp4Aac;
  if (ieq(dot, ".flac")) return Format::Flac;
  return Format::Unknown;
}

bool readTrackInfo(AudioFile& f, Format fmt, TrackInfo& out, Chapter* chapters, int maxChapters, int& chapterCount) {
  std::memset(&out, 0, sizeof(out));
  out.format = fmt;
  chapterCount = 0;
  if (maxChapters < 0) maxChapters = 0;
  switch (fmt) {
    case Format::Mp3:
      return readMp3(f, out, chapters, maxChapters, chapterCount);
    case Format::Mp4Aac:
      return readMp4(f, out, chapters, maxChapters, chapterCount);
    case Format::Flac:
      return readFlac(f, out, chapters, maxChapters, chapterCount);
    case Format::Unknown:
      break;
  }
  return false;
}

}  // namespace audio
