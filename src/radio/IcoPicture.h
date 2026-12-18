#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

// 7a-19: a station's logo that is an ICO file (a site's favicon.ico, e.g. NTS's): until now it was marked "not a
// picture" and the radio sign stayed. An ICO holds one or more pictures, each a PNG file or a BMP's pixels (with a mask
// for what is see-through). The largest is kept: a PNG one as it is; a BMP one (1, 4, 8, 24 or 32 bits a pixel, up to
// kMaxBmpSide) made into a plain PNG here (no compression, see-through parts on white), so the logo's picture is made
// by the PNG decoder the covers use (audio/CoverArt.cpp), as for any PNG logo. Pure: no Arduino, no card; the caller
// gives the ICO's bytes (in PSRAM) and a buffer for the PNG. Host tests: test/radio_handoff (IcoPictureTest).
namespace radio::ico {

constexpr int kMaxBmpSide = 128;  // a favicon's BMP pictures are 16 to 64 px; 256 px ones are PNGs

inline uint16_t le16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
inline uint32_t le32(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) |
         (static_cast<uint32_t>(p[3]) << 24);
}

// An ICO's head: reserved 0, type 1 (an icon), at least one picture, its list of pictures whole.
inline bool isIco(const uint8_t* b, const size_t n) {
  if (!b || n < 6 + 16 || le16(b) != 0 || le16(b + 2) != 1) return false;
  const uint16_t count = le16(b + 4);
  return count > 0 && 6 + static_cast<size_t>(count) * 16 <= n;
}

struct Pick {
  bool png = false;      // the picture is a PNG file at [offset, offset + size)
  uint32_t offset = 0;
  uint32_t size = 0;
  int width = 0;         // a BMP picture's size and bits a pixel (from its own header)
  int height = 0;
  int bits = 0;
  uint32_t headerSize = 0;
  uint32_t colours = 0;  // a BMP picture's palette entries
};

// A BMP picture's header read and checked (BI_RGB only; its pixels and mask inside the picture's bytes).
inline bool bmpOf(const uint8_t* p, const uint32_t size, Pick& out) {
  if (size < 40) return false;
  const uint32_t hs = le32(p);
  if (hs < 40 || hs > size) return false;
  const int32_t w = static_cast<int32_t>(le32(p + 4));
  const int32_t h2 = static_cast<int32_t>(le32(p + 8));
  const int bits = le16(p + 14);
  const uint32_t compression = le32(p + 16);
  if (w <= 0 || w > kMaxBmpSide || h2 <= 0 || (h2 & 1) || h2 / 2 > kMaxBmpSide || compression != 0) return false;
  if (bits != 1 && bits != 4 && bits != 8 && bits != 24 && bits != 32) return false;
  const int h = h2 / 2;
  uint32_t colours = 0;
  if (bits <= 8) {
    colours = le32(p + 32);
    if (colours == 0 || colours > (1u << bits)) colours = 1u << bits;
  }
  const uint64_t stride = (static_cast<uint64_t>(w) * bits + 31) / 32 * 4;
  const uint64_t maskStride = (static_cast<uint64_t>(w) + 31) / 32 * 4;
  const uint64_t need = hs + colours * 4ull + stride * h + maskStride * h;
  // A 32-bit picture may leave its mask out (its alpha says what is see-through).
  const uint64_t needNoMask = hs + colours * 4ull + stride * h;
  if (need > size && !(bits == 32 && needNoMask <= size)) return false;
  out.png = false;
  out.width = w;
  out.height = h;
  out.bits = bits;
  out.headerSize = hs;
  out.colours = colours;
  return true;
}

// The largest picture: a PNG one before a BMP one of the same size. False: none this file can give.
inline bool pick(const uint8_t* b, const size_t n, Pick& out) {
  if (!isIco(b, n)) return false;
  const uint16_t count = le16(b + 4);
  bool have = false;
  int bestSide = 0;
  for (uint16_t i = 0; i < count; i++) {
    const uint8_t* e = b + 6 + i * 16;
    const uint32_t size = le32(e + 8);
    const uint32_t offset = le32(e + 12);
    if (offset >= n || size < 8 || size > n - offset) continue;
    const uint8_t* p = b + offset;
    Pick c;
    c.offset = offset;
    c.size = size;
    int side = 0;
    if (p[0] == 0x89 && p[1] == 'P' && p[2] == 'N' && p[3] == 'G') {
      c.png = true;
      side = e[0] ? e[0] : 256;  // the list's size (0: 256)
    } else if (bmpOf(p, size, c)) {
      side = c.width > c.height ? c.width : c.height;
    } else {
      continue;
    }
    if (!have || side > bestSide || (side == bestSide && c.png && !out.png)) {
      out = c;
      bestSide = side;
      have = true;
    }
  }
  return have;
}

// The bytes a BMP picture's plain PNG takes (8-bit RGB rows, stored blocks).
inline size_t pngSize(const int w, const int h) {
  const size_t raw = static_cast<size_t>(h) * (1 + static_cast<size_t>(w) * 3);
  const size_t blocks = raw / 65535 + 1;
  return 8 + 25 + (12 + 2 + raw + blocks * 5 + 4) + 12;
}

// ---- The plain PNG ----
inline uint32_t crcStep(uint32_t c, const uint8_t* p, const size_t n) {
  for (size_t i = 0; i < n; i++) {
    c ^= p[i];
    for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
  }
  return c;
}

class PngWriter {
 public:
  PngWriter(uint8_t* out, const size_t cap) : out_(out), cap_(cap) {}
  bool ok() const { return ok_; }
  size_t size() const { return n_; }
  void bytes(const uint8_t* p, const size_t k) {
    if (!ok_ || k > cap_ - n_) {
      ok_ = false;
      return;
    }
    memcpy(out_ + n_, p, k);
    n_ += k;
  }
  void be32(const uint32_t v) {
    const uint8_t b[4] = {static_cast<uint8_t>(v >> 24), static_cast<uint8_t>(v >> 16), static_cast<uint8_t>(v >> 8),
                          static_cast<uint8_t>(v)};
    bytes(b, 4);
  }
  // A chunk's length and type; its CRC from the type on (endChunk()).
  void beginChunk(const char* type, const uint32_t length) {
    be32(length);
    crcFrom_ = n_;
    bytes(reinterpret_cast<const uint8_t*>(type), 4);
  }
  void endChunk() {
    if (!ok_) return;
    be32(crcStep(0xFFFFFFFFu, out_ + crcFrom_, n_ - crcFrom_) ^ 0xFFFFFFFFu);
  }

 private:
  uint8_t* out_;
  size_t cap_;
  size_t n_ = 0;
  size_t crcFrom_ = 0;
  bool ok_ = true;
};

// A BMP picture's pixel (x, y from the top) on white, as 8-bit R, G, B.
inline void pixelOf(const uint8_t* p, const Pick& k, const int x, const int y, const bool useAlpha, uint8_t rgb[3]) {
  const uint64_t stride = (static_cast<uint64_t>(k.width) * k.bits + 31) / 32 * 4;
  const uint64_t maskStride = (static_cast<uint64_t>(k.width) + 31) / 32 * 4;
  const uint8_t* palette = p + k.headerSize;
  const uint8_t* pixels = palette + k.colours * 4;
  const uint8_t* row = pixels + stride * static_cast<uint64_t>(k.height - 1 - y);  // the rows go bottom up
  uint8_t r = 255, g = 255, b = 255, a = 255;
  if (k.bits == 32) {
    const uint8_t* q = row + x * 4;
    b = q[0];
    g = q[1];
    r = q[2];
    a = useAlpha ? q[3] : 255;
  } else if (k.bits == 24) {
    const uint8_t* q = row + x * 3;
    b = q[0];
    g = q[1];
    r = q[2];
  } else {
    const int perByte = 8 / k.bits;
    const uint8_t byte = row[x / perByte];
    const int shift = (perByte - 1 - x % perByte) * k.bits;
    const uint32_t index = (byte >> shift) & ((1u << k.bits) - 1);
    if (index < k.colours) {
      b = palette[index * 4];
      g = palette[index * 4 + 1];
      r = palette[index * 4 + 2];
    }
  }
  if (!useAlpha) {
    // The mask: 1 is see-through (absent in a 32-bit picture that left it out: nothing is).
    const uint8_t* mask = pixels + stride * static_cast<uint64_t>(k.height);
    const uint64_t maskEnd = static_cast<uint64_t>(mask - p) + maskStride * k.height;
    if (maskEnd <= k.size) {
      const uint8_t* mrow = mask + maskStride * static_cast<uint64_t>(k.height - 1 - y);
      if ((mrow[x / 8] >> (7 - x % 8)) & 1) a = 0;
    }
  }
  rgb[0] = static_cast<uint8_t>((r * a + 255 * (255 - a)) / 255);
  rgb[1] = static_cast<uint8_t>((g * a + 255 * (255 - a)) / 255);
  rgb[2] = static_cast<uint8_t>((b * a + 255 * (255 - a)) / 255);
}

// A BMP picture (pick() said so) as a plain PNG in out (pngSize() bytes at most). False: it did not fit or is broken.
inline bool bmpToPng(const uint8_t* ico, const size_t n, const Pick& k, uint8_t* out, const size_t cap, size_t& outSize) {
  outSize = 0;
  if (k.png || k.offset >= n || k.size > n - k.offset || k.width <= 0 || k.height <= 0) return false;
  const uint8_t* p = ico + k.offset;
  // A 32-bit picture whose alpha is all 0 (an old one) uses its mask instead.
  bool useAlpha = false;
  if (k.bits == 32) {
    const uint64_t stride = static_cast<uint64_t>(k.width) * 4;
    const uint8_t* pixels = p + k.headerSize;
    for (uint64_t i = 0; i < stride * k.height && !useAlpha; i += 4) useAlpha = pixels[i + 3] != 0;
  }
  PngWriter w(out, cap);
  static const uint8_t kSignature[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
  w.bytes(kSignature, 8);
  w.beginChunk("IHDR", 13);
  w.be32(static_cast<uint32_t>(k.width));
  w.be32(static_cast<uint32_t>(k.height));
  const uint8_t ihdr[5] = {8, 2, 0, 0, 0};  // 8 bits, RGB, deflate, no filter method change, not interlaced
  w.bytes(ihdr, 5);
  w.endChunk();
  const size_t rowBytes = 1 + static_cast<size_t>(k.width) * 3;
  const size_t raw = rowBytes * k.height;
  const size_t blocks = raw / 65535 + 1;
  w.beginChunk("IDAT", static_cast<uint32_t>(2 + raw + blocks * 5 + 4));
  const uint8_t zhead[2] = {0x78, 0x01};
  w.bytes(zhead, 2);
  uint32_t s1 = 1, s2 = 0;  // Adler-32
  size_t left = raw;
  size_t inBlock = 0;
  for (int y = 0; y < k.height; y++) {
    for (size_t i = 0; i < rowBytes; i++) {
      if (inBlock == 0) {
        const size_t len = left < 65535 ? left : 65535;
        const uint8_t h[5] = {static_cast<uint8_t>(len == left ? 1 : 0), static_cast<uint8_t>(len),
                              static_cast<uint8_t>(len >> 8), static_cast<uint8_t>(~len),
                              static_cast<uint8_t>(~len >> 8)};
        w.bytes(h, 5);
        inBlock = len;
      }
      uint8_t v = 0;  // the row's filter: none
      if (i > 0) {
        uint8_t rgb[3];
        pixelOf(p, k, static_cast<int>((i - 1) / 3), y, useAlpha, rgb);
        v = rgb[(i - 1) % 3];
      }
      w.bytes(&v, 1);
      s1 = (s1 + v) % 65521;
      s2 = (s2 + s1) % 65521;
      inBlock--;
      left--;
    }
  }
  if (raw == 0) return false;
  w.be32((s2 << 16) | s1);
  w.endChunk();
  w.beginChunk("IEND", 0);
  w.endChunk();
  if (!w.ok()) return false;
  outSize = w.size();
  return true;
}

}  // namespace radio::ico
