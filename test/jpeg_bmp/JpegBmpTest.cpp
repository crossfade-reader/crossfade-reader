// The JPEG to BMP converter (lib/JpegToBmpConverter) as the cover thumbnails use it: a baseline picture at least
// twice the thumbnail's size is decoded at 1/2 (or less) before it is scaled, a progressive one at 1/8 and smoothed
// up, a book cover at full size. Built twice by run_host_tests.sh: against the simulator's JPEGDEC stand-in
// (sim/host/src/JPEGDEC.h), whose scale values once differed from the decoder's and left every scaled cover as a
// 62-byte header, and against the real JPEGDEC when its source is on this machine.
#include <JPEGDEC.h>
#include <JpegToBmpConverter.h>
#include <Print.h>
#include <gtest/gtest.h>

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#ifndef FIXTURES
#error "FIXTURES: the folder of the test pictures (run_host_tests.sh sets it)"
#endif

namespace {

class Out final : public Print {
 public:
  std::vector<uint8_t> bytes;
  size_t write(uint8_t v) override {
    bytes.push_back(v);
    return 1;
  }
  size_t write(const uint8_t* d, size_t n) override {
    bytes.insert(bytes.end(), d, d + n);
    return n;
  }
};

std::string fixture(const char* name) { return std::string(FIXTURES) + "/" + name; }

uint32_t le32(const std::vector<uint8_t>& b, const size_t at) {
  return static_cast<uint32_t>(b[at]) | (static_cast<uint32_t>(b[at + 1]) << 8) |
         (static_cast<uint32_t>(b[at + 2]) << 16) | (static_cast<uint32_t>(b[at + 3]) << 24);
}

// What the cover maker writes for a picture: a 1-bit BMP fitted into w x h (CoverArt.cpp: the scaled path, 232 px
// on the Picco), or a book cover's (the full-size path).
struct Made {
  bool ok = false;
  std::vector<uint8_t> bmp;
  int width = 0;
  int height = 0;  // rows, whichever way up
  int rowBytes = 0;
  size_t black = 0;  // pixels set to 0 (the palette's first entry is black)
  size_t pixels = 0;
};

Made convert(const char* name, const int w, const int h, const bool scaled) {
  Made m;
  HalFile f;
  if (!f.open(fixture(name).c_str())) {
    std::fprintf(stderr, "no fixture %s\n", fixture(name).c_str());
    return m;
  }
  Out out;
  m.ok = scaled ? JpegToBmpConverter::jpegFileTo1BitBmpStreamScaled(f, out, w, h)
                : JpegToBmpConverter::jpegFileTo1BitBmpStreamWithSize(f, out, w, h);
  m.bmp = out.bytes;
  if (m.bmp.size() < 62) return m;
  m.width = static_cast<int>(le32(m.bmp, 18));
  const int32_t rows = static_cast<int32_t>(le32(m.bmp, 22));
  m.height = rows < 0 ? -rows : rows;
  m.rowBytes = (m.width + 31) / 32 * 4;
  const size_t offset = le32(m.bmp, 10);
  for (int y = 0; y < m.height; ++y) {
    for (int x = 0; x < m.width; ++x) {
      const size_t at = offset + static_cast<size_t>(y) * m.rowBytes + x / 8;
      if (at >= m.bmp.size()) continue;
      ++m.pixels;
      if (((m.bmp[at] >> (7 - x % 8)) & 1) == 0) ++m.black;
    }
  }
  return m;
}

// Whole: the header's rows are all there. A picture: both black and white in good measure (the rings are about half
// dark), not a blank or flat square.
void expectWholePicture(const Made& m, const int width, const int height) {
  ASSERT_TRUE(m.ok);
  EXPECT_EQ(m.width, width);
  EXPECT_EQ(m.height, height);
  EXPECT_EQ(m.bmp.size(), static_cast<size_t>(62 + m.rowBytes * m.height));
  ASSERT_EQ(m.pixels, static_cast<size_t>(width) * height);
  EXPECT_GT(m.black, m.pixels / 5);
  EXPECT_LT(m.black, m.pixels * 4 / 5);
}

// The extent of what the decoder handed over: the right edge of the columns it said were in use, and the bottom of
// its blocks (a last row of blocks may reach a little past the picture: the converter stops at its height).
int g_widthSeen = 0;
int g_rowsSeen = 0;
int countRows(JPEGDRAW* d) {
  if (d->x + d->iWidthUsed > g_widthSeen) g_widthSeen = d->x + d->iWidthUsed;
  if (d->y + d->iHeight > g_rowsSeen) g_rowsSeen = d->y + d->iHeight;
  return 1;
}

HalFile* g_file = nullptr;
void* openFile(const char*, int32_t* size) {
  g_file->seek(0);
  *size = static_cast<int32_t>(g_file->size());
  return g_file;
}
void closeFile(void*) {}
int32_t readFile(JPEGFILE* f, uint8_t* buf, int32_t len) {
  const int n = static_cast<HalFile*>(f->fHandle)->read(buf, static_cast<size_t>(len));
  f->iPos += n > 0 ? n : 0;
  return n > 0 ? n : 0;
}
int32_t seekFile(JPEGFILE* f, int32_t pos) {
  if (!static_cast<HalFile*>(f->fHandle)->seek(static_cast<size_t>(pos))) return -1;
  f->iPos = pos;
  return pos;
}

}  // namespace

// The decoder hands over a picture at the scale it was asked for: 1/2 of 500 is 250 columns and rows. (The
// simulator's stand-in had JPEG_SCALE_HALF as 1: the converter's half, passed as JPEGDEC's number 2, came out as a
// quarter, 125 wide, and the converter waited for the rest of a 250-wide row that never came.)
TEST(JpegDecoder, AHalfScaleDecodeIsHalfTheSize) {
  HalFile f;
  ASSERT_TRUE(f.open(fixture("cover-500.jpg").c_str()));
  g_file = &f;
  JPEGDEC jpeg;
  ASSERT_EQ(jpeg.open("cover", openFile, closeFile, readFile, seekFile, countRows), 1);
  jpeg.setPixelType(EIGHT_BIT_GRAYSCALE);
  g_widthSeen = g_rowsSeen = 0;
  ASSERT_EQ(jpeg.decode(0, 0, JPEG_SCALE_HALF), 1);
  jpeg.close();
  EXPECT_EQ(g_widthSeen, 250);
  EXPECT_GE(g_rowsSeen, 250);
  EXPECT_LT(g_rowsSeen, 250 + 16);
}

// The covers that were blank: a 480 and a 500 px baseline JPEG for a 232 px thumbnail (decoded at 1/2).
TEST(CoverThumbnail, A480PxBaselineCoverIsWhole) {
  expectWholePicture(convert("cover-480.jpg", 232, 232, true), 232, 232);
}

TEST(CoverThumbnail, A500PxBaselineCoverIsWhole) {
  expectWholePicture(convert("cover-500.jpg", 232, 232, true), 232, 232);
}

// A progressive one: JPEGDEC decodes it at 1/8 (63 px) and the converter smooths it up to the thumbnail.
TEST(CoverThumbnail, A500PxProgressiveCoverIsWhole) {
  expectWholePicture(convert("cover-500-progressive.jpg", 232, 232, true), 232, 232);
}

// A larger thumbnail of the same picture (the player's big cover): 1/2 still covers 240, so the decode stays at 1/2.
TEST(CoverThumbnail, A240PxThumbnailOfA500PxCoverIsWhole) {
  expectWholePicture(convert("cover-500.jpg", 240, 240, true), 240, 240);
}

// The book covers' path (the full-size decode, no scale asked): as it was. A 2:3 cover into 127 x 212 is cropped
// to the height: 141 x 212.
TEST(BookThumbnail, TheFullSizePathIsWholeAsBefore) {
  expectWholePicture(convert("book-300x450.jpg", 127, 212, false), 141, 212);
}
