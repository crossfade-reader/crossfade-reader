// Host tests for a station logo that is an ICO (src/radio/IcoPicture.h, 7a-19): which picture is kept, and a BMP
// picture made into a plain PNG whose bytes, checksums and pixels are read back here.
// test/radio_handoff/run_host_tests.sh

#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

#include "radio/IcoPicture.h"

namespace ico = radio::ico;

namespace {

void put16(std::vector<uint8_t>& v, const uint32_t x) {
  v.push_back(static_cast<uint8_t>(x));
  v.push_back(static_cast<uint8_t>(x >> 8));
}
void put32(std::vector<uint8_t>& v, const uint32_t x) {
  put16(v, x & 0xFFFF);
  put16(v, x >> 16);
}

// A BMP picture as an ICO holds it: its 40-byte header (the height doubled), the palette, the rows bottom up, the
// mask bottom up. pixel(x, y) from the top: 0xRRGGBB (24, 32 bits: 0xAARRGGBB) or a palette index; seeThrough(x, y).
template <typename Px, typename Mask>
std::vector<uint8_t> bmp(const int w, const int h, const int bits, const std::vector<uint32_t>& palette, Px pixel,
                         Mask seeThrough, const bool withMask = true) {
  std::vector<uint8_t> v;
  put32(v, 40);
  put32(v, static_cast<uint32_t>(w));
  put32(v, static_cast<uint32_t>(h * 2));
  put16(v, 1);
  put16(v, static_cast<uint32_t>(bits));
  put32(v, 0);
  put32(v, 0);
  put32(v, 0);
  put32(v, 0);
  put32(v, static_cast<uint32_t>(palette.size()));
  put32(v, 0);
  for (const uint32_t c : palette) {
    v.push_back(static_cast<uint8_t>(c));
    v.push_back(static_cast<uint8_t>(c >> 8));
    v.push_back(static_cast<uint8_t>(c >> 16));
    v.push_back(0);
  }
  const int stride = (w * bits + 31) / 32 * 4;
  for (int y = h - 1; y >= 0; y--) {
    std::vector<uint8_t> row(static_cast<size_t>(stride), 0);
    for (int x = 0; x < w; x++) {
      const uint32_t p = pixel(x, y);
      if (bits == 24 || bits == 32) {
        const int bpp = bits / 8;
        row[x * bpp] = static_cast<uint8_t>(p);
        row[x * bpp + 1] = static_cast<uint8_t>(p >> 8);
        row[x * bpp + 2] = static_cast<uint8_t>(p >> 16);
        if (bits == 32) row[x * 4 + 3] = static_cast<uint8_t>(p >> 24);
      } else {
        const int perByte = 8 / bits;
        row[x / perByte] |= static_cast<uint8_t>(p << ((perByte - 1 - x % perByte) * bits));
      }
    }
    v.insert(v.end(), row.begin(), row.end());
  }
  if (withMask) {
    const int ms = (w + 31) / 32 * 4;
    for (int y = h - 1; y >= 0; y--) {
      std::vector<uint8_t> row(static_cast<size_t>(ms), 0);
      for (int x = 0; x < w; x++) {
        if (seeThrough(x, y)) row[x / 8] |= static_cast<uint8_t>(0x80 >> (x % 8));
      }
      v.insert(v.end(), row.begin(), row.end());
    }
  }
  return v;
}

struct Entry {
  int side;
  std::vector<uint8_t> bytes;
};
std::vector<uint8_t> icoOf(const std::vector<Entry>& entries) {
  std::vector<uint8_t> v;
  put16(v, 0);
  put16(v, 1);
  put16(v, static_cast<uint32_t>(entries.size()));
  uint32_t at = 6 + 16 * static_cast<uint32_t>(entries.size());
  for (const Entry& e : entries) {
    v.push_back(static_cast<uint8_t>(e.side >= 256 ? 0 : e.side));
    v.push_back(static_cast<uint8_t>(e.side >= 256 ? 0 : e.side));
    v.push_back(0);
    v.push_back(0);
    put16(v, 1);
    put16(v, 32);
    put32(v, static_cast<uint32_t>(e.bytes.size()));
    put32(v, at);
    at += static_cast<uint32_t>(e.bytes.size());
  }
  for (const Entry& e : entries) v.insert(v.end(), e.bytes.begin(), e.bytes.end());
  return v;
}

uint32_t be32(const uint8_t* p) {
  return (static_cast<uint32_t>(p[0]) << 24) | (p[1] << 16) | (p[2] << 8) | p[3];
}

// The plain PNG read back: its chunks' checksums, its size, and its RGB rows (stored blocks only).
bool readPng(const std::vector<uint8_t>& png, int& w, int& h, std::vector<uint8_t>& rgb) {
  static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
  if (png.size() < 8 || memcmp(png.data(), sig, 8) != 0) return false;
  size_t at = 8;
  std::vector<uint8_t> z;
  bool end = false;
  while (at + 12 <= png.size() && !end) {
    const uint32_t len = be32(&png[at]);
    if (at + 12 + len > png.size()) return false;
    const uint8_t* type = &png[at + 4];
    const uint32_t crc = ico::crcStep(0xFFFFFFFFu, type, 4 + len) ^ 0xFFFFFFFFu;
    if (crc != be32(&png[at + 8 + len])) return false;
    if (memcmp(type, "IHDR", 4) == 0) {
      w = static_cast<int>(be32(type + 4));
      h = static_cast<int>(be32(type + 8));
      if (type[12] != 8 || type[13] != 2) return false;
    } else if (memcmp(type, "IDAT", 4) == 0) {
      z.insert(z.end(), type + 4, type + 4 + len);
    } else if (memcmp(type, "IEND", 4) == 0) {
      end = true;
    }
    at += 12 + len;
  }
  if (!end || z.size() < 6 || z[0] != 0x78 || (z[0] * 256 + z[1]) % 31 != 0) return false;
  std::vector<uint8_t> raw;
  size_t p = 2;
  for (;;) {
    if (p + 5 > z.size()) return false;
    const bool last = z[p] & 1;
    if ((z[p] >> 1) & 3) return false;  // stored blocks only
    const uint16_t len = static_cast<uint16_t>(z[p + 1] | (z[p + 2] << 8));
    const uint16_t nlen = static_cast<uint16_t>(z[p + 3] | (z[p + 4] << 8));
    if (static_cast<uint16_t>(~len) != nlen || p + 5 + len > z.size()) return false;
    raw.insert(raw.end(), z.begin() + static_cast<long>(p + 5), z.begin() + static_cast<long>(p + 5 + len));
    p += 5 + len;
    if (last) break;
  }
  uint32_t s1 = 1, s2 = 0;
  for (const uint8_t b : raw) {
    s1 = (s1 + b) % 65521;
    s2 = (s2 + s1) % 65521;
  }
  if (p + 4 != z.size() || be32(&z[p]) != ((s2 << 16) | s1)) return false;
  if (raw.size() != static_cast<size_t>(h) * (1 + w * 3)) return false;
  rgb.clear();
  for (int y = 0; y < h; y++) {
    const size_t row = static_cast<size_t>(y) * (1 + w * 3);
    if (raw[row] != 0) return false;
    rgb.insert(rgb.end(), raw.begin() + static_cast<long>(row + 1), raw.begin() + static_cast<long>(row + 1 + w * 3));
  }
  return true;
}

uint32_t at(const std::vector<uint8_t>& rgb, const int w, const int x, const int y) {
  const size_t i = (static_cast<size_t>(y) * w + x) * 3;
  return (static_cast<uint32_t>(rgb[i]) << 16) | (rgb[i + 1] << 8) | rgb[i + 2];
}

std::vector<uint8_t> toPng(const std::vector<uint8_t>& file, ico::Pick& k) {
  std::vector<uint8_t> out;
  if (!ico::pick(file.data(), file.size(), k) || k.png) return out;
  out.resize(ico::pngSize(k.width, k.height));
  size_t n = 0;
  if (!ico::bmpToPng(file.data(), file.size(), k, out.data(), out.size(), n)) return {};
  out.resize(n);
  return out;
}

}  // namespace

// NTS's favicon.ico (2026-12-15): 48 x 48 and 32 x 32 at 24 bits, 16 x 16 at 8 bits: the 48 is kept, its see-through
// corners white.
TEST(IcoPicture, TheLargestBmpOnWhite) {
  const auto px24 = [](int x, int y) { return x == 0 && y == 0 ? 0xFF0000u : (x + y) % 2 ? 0x000000u : 0x00FF00u; };
  const auto corner = [](int x, int y) { return x == 47 && y == 47; };
  const auto none = [](int, int) { return false; };
  const std::vector<uint8_t> file = icoOf({{48, bmp(48, 48, 24, {}, px24, corner)},
                                          {32, bmp(32, 32, 24, {}, px24, none)},
                                          {16, bmp(16, 16, 8, {0x000000, 0xFFFFFF}, [](int, int) { return 1u; }, none)}});
  ASSERT_TRUE(ico::isIco(file.data(), file.size()));
  ico::Pick k;
  const std::vector<uint8_t> png = toPng(file, k);
  ASSERT_FALSE(png.empty());
  EXPECT_EQ(k.width, 48);
  EXPECT_EQ(k.bits, 24);
  EXPECT_LE(png.size(), ico::pngSize(48, 48));
  int w = 0, h = 0;
  std::vector<uint8_t> rgb;
  ASSERT_TRUE(readPng(png, w, h, rgb));
  EXPECT_EQ(w, 48);
  EXPECT_EQ(h, 48);
  EXPECT_EQ(at(rgb, w, 0, 0), 0xFF0000u);   // the top row is the top (the BMP's rows go bottom up)
  EXPECT_EQ(at(rgb, w, 1, 0), 0x000000u);
  EXPECT_EQ(at(rgb, w, 2, 0), 0x00FF00u);
  EXPECT_EQ(at(rgb, w, 47, 47), 0xFFFFFFu);  // see-through: white
}

TEST(IcoPicture, PaletteBitsAndAlpha) {
  const auto none = [](int, int) { return false; };
  // 4 bits a pixel, 5 wide (rows padded to 4 bytes), a palette of three.
  const std::vector<uint8_t> f4 =
      icoOf({{5, bmp(5, 2, 4, {0x000000, 0x0000FF, 0x808080}, [](int x, int) { return static_cast<uint32_t>(x % 3); },
                     none)}});
  ico::Pick k;
  std::vector<uint8_t> png = toPng(f4, k);
  int w = 0, h = 0;
  std::vector<uint8_t> rgb;
  ASSERT_TRUE(readPng(png, w, h, rgb));
  EXPECT_EQ(at(rgb, w, 0, 1), 0x000000u);
  EXPECT_EQ(at(rgb, w, 1, 1), 0x0000FFu);
  EXPECT_EQ(at(rgb, w, 2, 0), 0x808080u);
  EXPECT_EQ(at(rgb, w, 3, 0), 0x000000u);
  // 1 bit a pixel.
  const std::vector<uint8_t> f1 =
      icoOf({{9, bmp(9, 1, 1, {0x000000, 0xFFFFFF}, [](int x, int) { return x == 8 ? 0u : 1u; }, none)}});
  png = toPng(f1, k);
  ASSERT_TRUE(readPng(png, w, h, rgb));
  EXPECT_EQ(at(rgb, w, 7, 0), 0xFFFFFFu);
  EXPECT_EQ(at(rgb, w, 8, 0), 0x000000u);
  // 32 bits with alpha: half see-through black is mid grey on white; the mask is not needed.
  const std::vector<uint8_t> f32 = icoOf(
      {{2, bmp(2, 1, 32, {}, [](int x, int) { return x == 0 ? 0xFF000000u : 0x80000000u; }, none, false)}});
  png = toPng(f32, k);
  ASSERT_TRUE(readPng(png, w, h, rgb));
  EXPECT_EQ(at(rgb, w, 0, 0), 0x000000u);
  EXPECT_EQ(at(rgb, w, 1, 0), 0x7F7F7Fu);
  // 32 bits whose alpha is all 0 (an old one): its mask says.
  const std::vector<uint8_t> old = icoOf(
      {{2, bmp(2, 1, 32, {}, [](int, int) { return 0x00000000u; }, [](int x, int) { return x == 1; })}});
  png = toPng(old, k);
  ASSERT_TRUE(readPng(png, w, h, rgb));
  EXPECT_EQ(at(rgb, w, 0, 0), 0x000000u);
  EXPECT_EQ(at(rgb, w, 1, 0), 0xFFFFFFu);
}

// A PNG picture is kept as it is (the larger, or a PNG before a BMP of the same size).
TEST(IcoPicture, APngPictureAsItIs) {
  std::vector<uint8_t> fakePng = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A, 1, 2, 3, 4};
  const auto none = [](int, int) { return false; };
  const auto px = [](int, int) { return 0u; };
  const std::vector<uint8_t> file = icoOf({{32, bmp(32, 32, 24, {}, px, none)}, {256, fakePng}});
  ico::Pick k;
  ASSERT_TRUE(ico::pick(file.data(), file.size(), k));
  EXPECT_TRUE(k.png);
  EXPECT_EQ(k.size, fakePng.size());
  EXPECT_EQ(memcmp(file.data() + k.offset, fakePng.data(), fakePng.size()), 0);
  const std::vector<uint8_t> tie = icoOf({{32, bmp(32, 32, 24, {}, px, none)}, {32, fakePng}});
  ASSERT_TRUE(ico::pick(tie.data(), tie.size(), k));
  EXPECT_TRUE(k.png);
}

// What is not an ICO, or holds nothing this build can show, is no picture (the radio sign stays, as before).
TEST(IcoPicture, BrokenOrUnknownIsNoPicture) {
  const uint8_t jpeg[32] = {0xFF, 0xD8};
  EXPECT_FALSE(ico::isIco(jpeg, sizeof(jpeg)));
  ico::Pick k;
  const auto none = [](int, int) { return false; };
  const auto px = [](int, int) { return 0u; };
  std::vector<uint8_t> file = icoOf({{16, bmp(16, 16, 24, {}, px, none)}});
  // The picture's offset past the end.
  std::vector<uint8_t> bad = file;
  bad[6 + 12] = 0xFF;
  bad[6 + 13] = 0xFF;
  EXPECT_FALSE(ico::pick(bad.data(), bad.size(), k));
  // Cut short: the rows not all there.
  bad = file;
  bad.resize(bad.size() - 200);
  bad[6 + 8] = static_cast<uint8_t>(bad.size() - 22);
  bad[6 + 9] = static_cast<uint8_t>((bad.size() - 22) >> 8);
  EXPECT_FALSE(ico::pick(bad.data(), bad.size(), k));
  // Too large to be made here (a 256 px BMP), and 16 bits a pixel: not offered.
  EXPECT_FALSE(ico::pick(icoOf({{200, bmp(200, 200, 24, {}, px, none)}}).data(),
                         icoOf({{200, bmp(200, 200, 24, {}, px, none)}}).size(), k));
  std::vector<uint8_t> b16 = bmp(4, 4, 24, {}, px, none);
  b16[14] = 16;
  const std::vector<uint8_t> f16 = icoOf({{4, b16}});
  EXPECT_FALSE(ico::pick(f16.data(), f16.size(), k));
  // A buffer too small for the PNG: refused, nothing written past it.
  ASSERT_TRUE(ico::pick(file.data(), file.size(), k));
  std::vector<uint8_t> small(100, 0xEE);
  size_t n = 0;
  EXPECT_FALSE(ico::bmpToPng(file.data(), file.size(), k, small.data(), 90, n));
  EXPECT_EQ(small[95], 0xEE);
}
