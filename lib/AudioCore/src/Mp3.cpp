#include "Mp3.h"

#include <cstring>

#include "Alloc.h"
#include "Id3.h"

namespace audio {
namespace {
const uint16_t kBr1L3[16] = {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0};
const uint16_t kBr2L3[16] = {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0};
const uint32_t kRate1[3] = {44100, 48000, 32000};

uint32_t be32(const uint8_t* p) {
  return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
         (static_cast<uint32_t>(p[2]) << 8) | p[3];
}
uint32_t be16(const uint8_t* p) { return (static_cast<uint32_t>(p[0]) << 8) | p[1]; }

// Do two headers belong to the same stream? Same version/layer, sample rate and mono/stereo class.
bool sameStreamStrict(const uint8_t* a, const uint8_t* b) {
  // same version/layer, same sample rate, same mono/stereo class
  return (a[1] & 0xFE) == (b[1] & 0xFE) && ((a[2] ^ b[2]) & 0x0C) == 0 && (((a[3] >> 6) == 3) == ((b[3] >> 6) == 3));
}
}  // namespace

bool parseMp3Header(const uint8_t* h, Mp3Header& o) {
  if (h[0] != 0xFF || (h[1] & 0xE0) != 0xE0) return false;
  const int verBits = (h[1] >> 3) & 3;
  const int layerBits = (h[1] >> 1) & 3;
  if (verBits == 1 || layerBits != 1) return false;  // reserved version; layer III only
  const int brIdx = h[2] >> 4, srIdx = (h[2] >> 2) & 3;
  if (brIdx == 0 || brIdx == 15 || srIdx == 3) return false;
  o.version = verBits == 3 ? 1 : (verBits == 2 ? 2 : 25);
  o.crc = !(h[1] & 1);
  o.channels = ((h[3] >> 6) == 3) ? 1 : 2;
  o.bitrateKbps = o.version == 1 ? kBr1L3[brIdx] : kBr2L3[brIdx];
  uint32_t sr = kRate1[srIdx];
  if (o.version == 2)
    sr /= 2;
  else if (o.version == 25)
    sr /= 4;
  o.sampleRate = sr;
  o.samplesPerFrame = o.version == 1 ? 1152 : 576;
  const uint32_t pad = (h[2] >> 1) & 1;
  o.frameBytes = (o.version == 1 ? 144u : 72u) * o.bitrateKbps * 1000u / sr + pad;
  return o.frameBytes >= 24;
}

bool mp3Resync(AudioFile& f, const Mp3Scan& s, uint64_t from, uint64_t& frameStart) {
  constexpr uint32_t kChunk = 4096;
  uint8_t* buf = static_cast<uint8_t*>(allocate(kChunk + 4));
  if (!buf) return false;
  bool found = false;
  uint64_t pos = from;
  const uint64_t limit = s.audioEnd;
  while (pos + 4 <= limit && !found) {
    uint64_t want = limit - pos;
    if (want > kChunk) want = kChunk;
    if (!f.seek(pos)) break;
    int32_t got = f.read(buf, static_cast<uint32_t>(want));
    if (got < 4) break;
    for (int32_t i = 0; i + 4 <= got; i++) {
      if (buf[i] != 0xFF || (buf[i + 1] & 0xE0) != 0xE0) continue;
      Mp3Header h;
      if (!parseMp3Header(buf + i, h)) continue;
      const uint64_t cand = pos + static_cast<uint64_t>(i);
      const uint64_t nextPos = cand + h.frameBytes;
      if (nextPos + 4 > limit) {  // last frame in the file: accept
        if (nextPos <= limit + 1 && cand + 4 <= limit) {
          frameStart = cand;
          found = true;
          break;
        }
        continue;
      }
      uint8_t nh[4];
      Mp3Header h2;
      if (f.readAt(nextPos, nh, 4) && parseMp3Header(nh, h2) && sameStreamStrict(buf + i, nh)) {
        frameStart = cand;
        found = true;
        break;
      }
    }
    pos += static_cast<uint64_t>(got > 3 ? got - 3 : got);
  }
  release(buf);
  return found;
}

bool scanMp3(AudioFile& f, Mp3Scan& s) {
  std::memset(&s, 0, sizeof(s));
  const uint64_t size = f.size();
  uint64_t start = 0;
  for (int i = 0; i < 4; i++) {  // stacked ID3v2 tags
    AudioFile& ff = f;
    uint8_t h[10];
    if (!ff.readAt(start, h, 10) || std::memcmp(h, "ID3", 3) != 0) break;
    const uint32_t body = (static_cast<uint32_t>(h[6] & 0x7F) << 21) | (static_cast<uint32_t>(h[7] & 0x7F) << 14) |
                          (static_cast<uint32_t>(h[8] & 0x7F) << 7) | (h[9] & 0x7F);
    start += 10 + body + ((h[3] == 4 && (h[5] & 0x10)) ? 10 : 0);
  }
  uint64_t end = size;
  {
    uint8_t t[3];
    if (end >= 128 && f.readAt(end - 128, t, 3) && std::memcmp(t, "TAG", 3) == 0) end -= 128;
    uint8_t ape[32];
    if (end >= 32 && f.readAt(end - 32, ape, 32) && std::memcmp(ape, "APETAGEX", 8) == 0) {
      uint32_t tsz = static_cast<uint32_t>(ape[12]) | (static_cast<uint32_t>(ape[13]) << 8) |
                     (static_cast<uint32_t>(ape[14]) << 16) | (static_cast<uint32_t>(ape[15]) << 24);
      const bool hasHeader = (ape[23] & 0x80) != 0;
      uint64_t total = tsz + (hasHeader ? 32 : 0);
      if (total <= end) end -= total;
    }
  }
  if (start >= end) return false;
  s.audioEnd = end;
  uint64_t first;
  // Limit the junk search to 256 KB.
  Mp3Scan lim = s;
  if (lim.audioEnd > start + 256 * 1024) lim.audioEnd = start + 256 * 1024 + 4096;
  if (!mp3Resync(f, lim, start, first)) return false;
  s.firstFrame = first;
  s.audioStart = first;
  uint8_t fr[192];
  uint32_t n = sizeof(fr);
  if (first + n > end) n = static_cast<uint32_t>(end - first);
  if (n < 4 || !f.readAt(first, fr, n)) return false;
  if (!parseMp3Header(fr, s.hdr)) return false;
  const Mp3Header& H = s.hdr;
  s.bitrateKbps = H.bitrateKbps;

  // Xing / Info
  const uint32_t side = H.version == 1 ? (H.channels == 1 ? 17 : 32) : (H.channels == 1 ? 9 : 17);
  const uint32_t xoffs[2] = {4 + side, 4 + 2 + side};
  for (uint32_t k = 0; k < (H.crc ? 2u : 1u) + 1u && k < 2; k++) {
    const uint32_t xo = xoffs[k];
    if (xo + 8 > n) continue;
    if (std::memcmp(fr + xo, "Xing", 4) == 0 || std::memcmp(fr + xo, "Info", 4) == 0) {
      s.hasInfoFrame = true;
      const uint32_t fl = be32(fr + xo + 4);
      uint32_t p = xo + 8;
      if ((fl & 1) && p + 4 <= n) {
        s.totalFrames = be32(fr + p);
        p += 4;
      }
      if ((fl & 2) && p + 4 <= n) {
        s.tagBytes = be32(fr + p);
        p += 4;
      }
      if ((fl & 4) && p + 100 <= n) {
        std::memcpy(s.xingToc, fr + p, 100);
        if (std::memcmp(fr + xo, "Xing", 4) == 0) s.toc = Mp3Scan::TocXing;  // CBR "Info" TOC is not useful
        p += 100;
      }
      if (fl & 8) p += 4;
      if (fl == 0xF && p + 9 + 12 <= n && std::memcmp(fr + p, "LAME", 4) == 0) {
        const uint8_t* d = fr + p + 21;
        s.encDelay = static_cast<uint16_t>((d[0] << 4) | (d[1] >> 4));
        s.encPadding = static_cast<uint16_t>(((d[1] & 0xF) << 8) | d[2]);
      }
      break;
    }
  }
  if (!s.hasInfoFrame && 4 + 32 + 26 <= n && std::memcmp(fr + 36, "VBRI", 4) == 0) {
    s.hasInfoFrame = true;
    s.tagBytes = be32(fr + 36 + 10);
    s.totalFrames = be32(fr + 36 + 14);
    s.vbriEntries = static_cast<uint16_t>(be16(fr + 36 + 18));
    s.vbriScale = static_cast<uint16_t>(be16(fr + 36 + 20));
    s.vbriEntrySize = static_cast<uint16_t>(be16(fr + 36 + 22));
    s.vbriFramesPerEntry = static_cast<uint16_t>(be16(fr + 36 + 24));
    s.vbriTocOff = first + 36 + 26;
    if (s.vbriEntrySize >= 1 && s.vbriEntrySize <= 4 && s.vbriEntries && s.vbriFramesPerEntry) s.toc = Mp3Scan::TocVbri;
  }
  if (s.hasInfoFrame) {
    // The Xing/Info/VBRI frame carries no audio.
    s.audioStart = first + H.frameBytes;
    if (s.audioStart >= end) return false;
  }
  if (s.totalFrames) {
    s.durationMs =
        static_cast<uint32_t>(static_cast<uint64_t>(s.totalFrames) * H.samplesPerFrame * 1000u / H.sampleRate);
    if (s.tagBytes && s.durationMs)
      s.bitrateKbps = static_cast<uint32_t>(static_cast<uint64_t>(s.tagBytes) * 8 / s.durationMs);
  } else {
    const uint64_t bytes = end - s.audioStart;
    s.durationMs = static_cast<uint32_t>(bytes * 8 / (H.bitrateKbps ? H.bitrateKbps : 1));
    s.totalFrames =
        static_cast<uint32_t>(static_cast<uint64_t>(s.durationMs) * H.sampleRate / (1000u * H.samplesPerFrame));
  }
  return true;
}

uint64_t mp3SeekOffset(AudioFile& f, const Mp3Scan& s, uint32_t ms) {
  const uint64_t base = s.firstFrame;
  uint64_t off;
  if (s.toc == Mp3Scan::TocXing && s.tagBytes && s.durationMs) {
    float pct = static_cast<float>(ms) * 100.0f / static_cast<float>(s.durationMs);
    if (pct > 99.999f) pct = 99.999f;
    const int a = static_cast<int>(pct);
    const float fa = s.xingToc[a];
    const float fb = a < 99 ? static_cast<float>(s.xingToc[a + 1]) : 256.0f;
    const float fx = fa + (fb - fa) * (pct - static_cast<float>(a));
    off = base + static_cast<uint64_t>(fx / 256.0f * static_cast<float>(s.tagBytes));
  } else if (s.toc == Mp3Scan::TocVbri) {
    const uint64_t frame = (static_cast<uint64_t>(ms) * s.hdr.sampleRate + 500ull * s.hdr.samplesPerFrame) /
                           (1000u * s.hdr.samplesPerFrame);
    uint32_t entry = static_cast<uint32_t>(frame / s.vbriFramesPerEntry);
    if (entry >= s.vbriEntries) entry = s.vbriEntries - 1u;
    uint64_t sum = 0;
    uint8_t buf[128];
    uint32_t done = 0;
    while (done < entry) {
      uint32_t cnt = entry - done;
      const uint32_t per = sizeof(buf) / s.vbriEntrySize;
      if (cnt > per) cnt = per;
      if (!f.readAt(s.vbriTocOff + static_cast<uint64_t>(done) * s.vbriEntrySize, buf, cnt * s.vbriEntrySize)) break;
      for (uint32_t i = 0; i < cnt; i++) {
        uint32_t v = 0;
        for (uint32_t b = 0; b < s.vbriEntrySize; b++) v = (v << 8) | buf[i * s.vbriEntrySize + b];
        sum += static_cast<uint64_t>(v) * (s.vbriScale ? s.vbriScale : 1);
      }
      done += cnt;
    }
    off = base + sum;
  } else {
    off = s.audioStart + static_cast<uint64_t>(ms) * s.bitrateKbps / 8;
    if (s.bitrateKbps == 0) off = s.audioStart;
  }
  if (off < s.audioStart) off = s.audioStart;
  if (off > s.audioEnd) off = s.audioEnd;
  return off;
}

}  // namespace audio
