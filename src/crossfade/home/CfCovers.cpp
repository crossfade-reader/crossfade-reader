#include "CfCovers.h"

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include <Bitmap.h>
#include <Epub.h>
#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <HalStorage.h>
#include <Logging.h>
#include <Memory.h>
#include <Xtc.h>
#include <esp_heap_caps.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

#include "audio/BlankArt.h"
#include "audio/CoverArt.h"
#include "components/UITheme.h"
#include "crossfade/ui/CfGfx.h"
#include "crossfade/ui/CfUi.h"

namespace cf::home {

namespace {

constexpr uint8_t kBayer[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
constexpr uint8_t kLevelOf[4] = {16, 11, 5, 0};  // 2-bit value -> ink

constexpr uint8_t kBlankTile = 7;  // the grey of a tile without a picture (of 16)

bool putOff = false;

// One picture pixel at an ink level, kept positive in night mode (the frame is inverted at the output).
inline void picturePixel(const GfxRenderer& r, const int x, const int y, const uint8_t level, const bool inverted) {
  if (!inverted && trueGreys(r)) {
    pixel(r, x, y, level);  // the picture's four levels are the panel's four
    return;
  }
  // As CfGfx: only the levels whose pattern repeats every 2 pixels.
  const uint8_t snapped = level >= 14 ? 16 : level >= 10 ? 12 : level >= 6 ? 8 : level >= 1 ? 4 : 0;
  const bool ink = kBayer[y & 3][x & 3] < snapped;
  r.drawPixel(x, y, ink != inverted);
}

void toAudioRef(const recent::Cover& c, audio::CoverRef& out) {
  snprintf(out.path, sizeof(out.path), "%s", c.path);
  out.offset = c.offset;
  out.length = c.length;
  out.type = static_cast<audio::CoverType>(c.type);
}

}  // namespace

void Thumb::release() {
  free(px);
  px = nullptr;
  w = h = 0;
}

uint8_t Thumb::at(const int x, const int y) const {
  if (!px || x < 0 || y < 0 || x >= w || y >= h) return 3;
  const uint8_t b = px[y * ((w + 3) / 4) + (x >> 2)];
  return (b >> (6 - 2 * (x & 3))) & 3;
}

bool loadThumb(const char* path, Thumb& t) {
  t.release();
  if (!path || !*path) return false;
  HalFile file;
  if (!Storage.openFileForRead("CFHOME", path, file)) return false;
  Bitmap bmp(file, false);
  if (bmp.parseHeaders() != BmpReaderError::Ok) return false;
  const int w = bmp.getWidth();
  const int h = bmp.getHeight();
  if (w <= 0 || h <= 0 || w > 480 || h > 480) return false;
  const int stride = (w + 3) / 4;
  auto* px = static_cast<uint8_t*>(heap_caps_malloc(static_cast<size_t>(stride) * h, MALLOC_CAP_SPIRAM));
  auto* row = static_cast<uint8_t*>(heap_caps_malloc(static_cast<size_t>(bmp.getRowBytes()), MALLOC_CAP_SPIRAM));
  if (!px || !row) {
    free(px);
    free(row);
    LOG_ERR("CFHOME", "OOM: thumbnail %dx%d", w, h);
    return false;
  }
  bool ok = true;
  for (int y = 0; y < h && ok; ++y) {
    const int dst = bmp.isTopDown() ? y : h - 1 - y;
    ok = bmp.readNextRow(px + static_cast<size_t>(dst) * stride, row) == BmpReaderError::Ok;
  }
  free(row);
  if (!ok) {
    free(px);
    return false;
  }
  t.px = px;
  t.w = w;
  t.h = h;
  return true;
}

bool thumbPath(const recent::Item& item, char* out, const int cap, const int slot) {
  if (cap <= 0) return false;
  out[0] = 0;
  if (item.kind == recent::Kind::Book) {
    if (!item.cover.path[0]) return false;
    const std::string p = UITheme::getCoverThumbPath(item.cover.path, bookThumbH(slot));
    if (!Storage.exists(p.c_str())) return false;
    snprintf(out, cap, "%s", p.c_str());
    return true;
  }
  if (item.cover.type == 0 || !item.cover.path[0]) return false;
  audio::CoverRef ref;
  toAudioRef(item.cover, ref);
  return audio::cover::thumbnail(ref, slot, out, static_cast<size_t>(cap), false);
}

std::string bookThumbPath(const std::string& bookPath, const int h) {
  // The constructors only derive the cache paths (as HomeActivity::resolveGridCoverPaths).
  if (FsHelpers::hasReflowableBookExtension(bookPath)) {
    auto epub = makeUniqueNoThrow<Epub>(bookPath, "/.crosspoint");
    return epub ? epub->getThumbBmpPath(h) : std::string();
  }
  if (FsHelpers::hasXtcExtension(bookPath)) {
    auto xtc = makeUniqueNoThrow<Xtc>(bookPath, "/.crosspoint");
    return xtc ? xtc->getThumbBmpPath(h) : std::string();
  }
  return {};
}

bool makeBookThumb(const std::string& bookPath, const int h) {
  // One parser at a time, off the task stack (as HomeActivity::loadRecentCovers).
  if (FsHelpers::hasReflowableBookExtension(bookPath)) {
    auto epub = makeUniqueNoThrow<Epub>(bookPath, "/.crosspoint");
    if (!epub) return false;
    const bool cached = epub->load(false, true);
    return cached ? epub->generateThumbBmp(h) : epub->generateThumbBmpFromSource(h);
  }
  if (FsHelpers::hasXtcExtension(bookPath)) {
    auto xtc = makeUniqueNoThrow<Xtc>(bookPath, "/.crosspoint");
    return xtc && xtc->load() && xtc->generateThumbBmp(h);
  }
  return false;
}

bool makeThumb(const recent::Item& item, const int slot) {
  putOff = false;
  if (item.kind == recent::Kind::Book) return makeBookThumb(item.key, bookThumbH(slot));
  if (item.cover.type == 0 || !item.cover.path[0]) return false;
  audio::CoverRef ref;
  toAudioRef(item.cover, ref);
  char out[160];
  const bool made = audio::cover::thumbnail(ref, slot, out, sizeof(out), true);
  putOff = !made && audio::cover::wasPutOff();
  return made;
}

bool thumbPutOff() { return putOff; }

namespace {
// The sign for an item without a picture: what it is. 7a: a radio station (a Music entry) has the radio sign, as
// the music sleep screen draws it.
audio::blankart::Kind signFor(const recent::Item& item) {
  switch (item.kind) {
    case recent::Kind::Book:
      return audio::blankart::Kind::Book;
    case recent::Kind::Episode:
      return audio::blankart::Kind::Podcast;
    case recent::Kind::Audiobook:
      return audio::blankart::Kind::Audiobook;
    case recent::Kind::Album:
    default:
      return recent::isStation(item) ? audio::blankart::Kind::Radio : audio::blankart::Kind::Music;
  }
}
}  // namespace

void centreBox(const Thumb& t, const recent::Item& item, const int x, const int y, const int size, int& bx, int& by,
               int& bw, int& bh) {
  const bool book = item.kind == recent::Kind::Book;
  if (t.valid()) {
    // Fit inside the slot (thumbnails are made at its size, so this is 1:1 except for an unusually wide book).
    const float scale = std::min(1.0f, std::min(static_cast<float>(size) / t.w,
                                                static_cast<float>(book ? bookThumbH(size) : size) / t.h));
    bw = static_cast<int>(t.w * scale);
    bh = static_cast<int>(t.h * scale);
  } else {
    // The grey tile: a book keeps its upright shape so it still reads as a book in the square slot.
    bw = book ? kBookThumbW * size / kAlbumThumb : size;
    bh = book ? bookThumbH(size) : size;
  }
  bx = x + (size - bw) / 2;
  by = y + (size - bh) / 2;
}

void drawCentre(const GfxRenderer& r, const Thumb& t, const recent::Item& item, const int x, const int y,
                const int size) {
  const bool inverted = display.isInverted();
  int dx = 0;
  int dy = 0;
  int dw = 0;
  int dh = 0;
  centreBox(t, item, x, y, size, dx, dy, dw, dh);
  if (t.valid()) {
    const bool book = item.kind == recent::Kind::Book;
    const float scale = std::min(1.0f, std::min(static_cast<float>(size) / t.w,
                                                static_cast<float>(book ? bookThumbH(size) : size) / t.h));
    for (int yy = 0; yy < dh; ++yy) {
      const int sy = scale >= 1.0f ? yy : static_cast<int>(yy / scale);
      for (int xx = 0; xx < dw; ++xx) {
        const int sx = scale >= 1.0f ? xx : static_cast<int>(xx / scale);
        picturePixel(r, dx + xx, dy + yy, kLevelOf[t.at(sx, sy)], inverted);
      }
    }
    return;
  }
  // No picture: a grey tile with a white sign for what the item is (audio::blankart), in centreBox()'s shape.
  fill(r, dx, dy, dw, dh, kBlankTile);
  audio::blankart::drawSign(signFor(item), dx, dy + (dh - dw) / 2, dw, [&](const int px, const int py) {
    pixel(r, px, py, kPaper);
    if (inverted) r.drawPixel(px, py, true);
  });
}

namespace {
void fitWithSign(const GfxRenderer& r, const Thumb& t, const audio::blankart::Kind sign, const int x, const int y,
                 const int w, const int h, const bool onPaper = false) {
  const bool inverted = display.isInverted();
  if (t.valid() && t.w > 0 && t.h > 0) {
    const float scale = std::min(static_cast<float>(w) / t.w, static_cast<float>(h) / t.h);
    const int dw = std::max(1, static_cast<int>(t.w * scale));
    const int dh = std::max(1, static_cast<int>(t.h * scale));
    const int dx = x + (w - dw) / 2;
    const int dy = y + (h - dh) / 2;
    // 6i: fixed-point steps through the source, a row's bytes read directly, and on untouched paper the white
    // pixels left alone (six grid covers took 430 ms a page on the Picco, a pixel at a time with a divide each).
    const bool skipWhite = onPaper && !inverted;
    const int stride = (t.w + 3) / 4;
    const uint32_t stepX = (static_cast<uint32_t>(t.w) << 16) / static_cast<uint32_t>(dw);
    const uint32_t stepY = (static_cast<uint32_t>(t.h) << 16) / static_cast<uint32_t>(dh);
    for (int yy = 0; yy < dh; ++yy) {
      const int sy = std::min(t.h - 1, static_cast<int>((static_cast<uint32_t>(yy) * stepY) >> 16));
      const uint8_t* row = t.px + static_cast<size_t>(sy) * stride;
      uint32_t fx = 0;
      for (int xx = 0; xx < dw; ++xx, fx += stepX) {
        const int sx = std::min(t.w - 1, static_cast<int>(fx >> 16));
        const uint8_t v = (row[sx >> 2] >> (6 - 2 * (sx & 3))) & 3;
        if (v == 3 && skipWhite) continue;
        picturePixel(r, dx + xx, dy + yy, kLevelOf[v], inverted);
      }
    }
    frame(r, dx, dy, dw, dh, 1);
    return;
  }
  fill(r, x, y, w, h, kBlankTile);
  const int side = std::min(w, h);
  audio::blankart::drawSign(sign, x + (w - side) / 2, y + (h - side) / 2, side, [&](const int px, const int py) {
    pixel(r, px, py, kPaper);
    if (inverted) r.drawPixel(px, py, true);
  });
}
}  // namespace

void drawFit(const GfxRenderer& r, const Thumb& t, const recent::Item& item, const int x, const int y, const int w,
             const int h) {
  fitWithSign(r, t, signFor(item), x, y, w, h);
}

void drawBookFit(const GfxRenderer& r, const Thumb& t, const int x, const int y, const int w, const int h,
                 const bool onPaper) {
  fitWithSign(r, t, audio::blankart::Kind::Book, x, y, w, h, onPaper);
}

bool shrinkThumb(Thumb& t, const int maxW, const int maxH) {
  if (!t.valid() || maxW <= 0 || maxH <= 0) return false;
  if (t.w <= maxW && t.h <= maxH) return true;
  // Whole-number arithmetic: the fitted size, then each new pixel is the average ink of the box it covers.
  int dw = maxW;
  int dh = t.h * maxW / t.w;
  if (dh > maxH) {
    dh = maxH;
    dw = t.w * maxH / t.h;
  }
  dw = std::max(1, dw);
  dh = std::max(1, dh);
  const int stride = (dw + 3) / 4;
  auto* px = static_cast<uint8_t*>(heap_caps_calloc(static_cast<size_t>(stride) * dh, 1, MALLOC_CAP_SPIRAM));
  if (!px) return false;
  for (int y = 0; y < dh; ++y) {
    const int y0 = y * t.h / dh;
    const int y1 = std::max(y0 + 1, (y + 1) * t.h / dh);
    for (int x = 0; x < dw; ++x) {
      const int x0 = x * t.w / dw;
      const int x1 = std::max(x0 + 1, (x + 1) * t.w / dw);
      int ink = 0;
      for (int sy = y0; sy < y1; ++sy) {
        for (int sx = x0; sx < x1; ++sx) ink += kLevelOf[t.at(sx, sy)];
      }
      const int n = (y1 - y0) * (x1 - x0);
      // The nearest of the four levels (16, 11, 5, 0 sixteenths of ink): the midpoints are 13.5, 8 and 2.5.
      const int twice = 2 * ink;
      const uint8_t v = twice >= 27 * n ? 0 : twice >= 16 * n ? 1 : twice >= 5 * n ? 2 : 3;
      px[y * stride + (x >> 2)] |= static_cast<uint8_t>(v << (6 - 2 * (x & 3)));
    }
  }
  free(t.px);
  t.px = px;
  t.w = dw;
  t.h = dh;
  return true;
}

bool markNoBookThumb(const std::string& bookPath, const int h) {
  const std::string file = bookThumbPath(bookPath, h);
  if (file.empty()) return false;
  if (Storage.exists(file.c_str())) return true;
  const size_t slash = file.find_last_of('/');
  if (slash != std::string::npos && slash > 0) Storage.mkdir(file.substr(0, slash).c_str());
  HalFile mark;
  if (!Storage.openFileForWrite("CFHOME", file, mark)) return false;
  mark.close();
  return true;
}

namespace {

// The mock-up's side faces: 200 px squares at top 16 of the 232 px carousel, rotateY(-62deg) on the left and
// rotateY(62deg) on the right, perspective 620 px from the carousel's centre (240, 116).
constexpr float kD = 620.0f;
constexpr float kOx = 240.0f;
constexpr float kOy = 116.0f;
constexpr float kHalf = 100.0f;
constexpr float kCos = 0.46947f;  // cos 62
constexpr float kSin = 0.88295f;  // sin 62
constexpr float kLeftCx[3] = {88.0f, 48.0f, 8.0f};
constexpr float kRightCx[3] = {392.0f, 432.0f, 472.0f};

// The measures above are the mock-up's 480 px screen with its 232 px carousel. On a larger screen's Home they grow
// with the carousel (g = carouselH / 232), and the whole carousel stands on the centre slot, centred on the screen.
int slotLeft(const int carouselH) { return (cf::ui::screenW() - carouselH) / 2; }

}  // namespace

void sideBounds(const int side, const int carouselH, int& x0, int& x1) {
  if (side < 0) {
    x0 = 0;
    x1 = slotLeft(carouselH);
  } else {
    x0 = slotLeft(carouselH) + carouselH;
    x1 = cf::ui::screenW();
  }
}

void drawSide(const GfxRenderer& r, const Thumb& t, const bool book, const int side, const int depth,
              const int carouselTop, const int carouselH, const uint8_t placeholderLevel) {
  if (depth < 0 || depth > 2) return;
  const bool inverted = display.isInverted();
  const float g = static_cast<float>(carouselH) / kAlbumThumb;  // 1 on the Picco
  const int sx = slotLeft(carouselH);
  const float d = kD * g;
  const float oy = kOy * g;
  const float half = kHalf * g;
  const float ox = sx + carouselH / 2.0f;  // the slot's centre: 240 on the Picco
  const float cx = ox + ((side < 0 ? kLeftCx[depth] : kRightCx[depth]) - kOx) * g;
  // z = k * u for a point u along the face (u = -100 .. 100 from its centre, at g = 1).
  const float k = side < 0 ? kSin : -kSin;
  const auto screenX = [&](const float u) { return ox + (cx + u * kCos - ox) * d / (d - k * u); };
  const float xa = screenX(-half);
  const float xb = screenX(half);
  int x0 = static_cast<int>(floorf(std::min(xa, xb)));
  int x1 = static_cast<int>(ceilf(std::max(xa, xb)));
  // Each stack stays clear of the centre slot.
  if (side < 0) x1 = std::min(x1, sx - 1);
  if (side > 0) x0 = std::max(x0, sx + carouselH + 1);
  x0 = std::max(x0, 0);
  x1 = std::min(x1, cf::ui::screenW() - 1);
  // The picture inside the 2 px border, in face units (-98 .. 98 at g = 1).
  const float inner = half - 2.0f;
  const float bookW = book && t.valid() ? 2 * inner * t.w / std::max(1, t.h) : 2 * inner;
  const float bookOff = (2 * inner - bookW) / 2;
  for (int X = x0; X <= x1; ++X) {
    const float fx = X + 0.5f;
    const float u = d * (fx - cx) / (d * kCos + (fx - ox) * k);
    if (u < -half || u > half) continue;
    const float s = d / (d - k * u);
    const int y0 = static_cast<int>(floorf(oy - half * s));
    const int y1 = static_cast<int>(ceilf(oy + half * s));
    const bool edgeU = u < -inner || u > inner;
    for (int Y = y0; Y < y1; ++Y) {
      if (Y < 0 || Y >= carouselH) continue;
      const float v = (Y + 0.5f - oy) / s;
      if (v < -half || v > half) continue;
      const int sy = carouselTop + Y;
      if (edgeU || v < -inner || v > inner) {
        r.drawPixel(X, sy, true);
        continue;
      }
      if (!t.valid()) {
        pixel(r, X, sy, placeholderLevel);
        continue;
      }
      const float fu = u + inner;  // 0 .. 196
      const float fv = v + inner;
      uint8_t value;
      if (book) {
        if (fu < bookOff || fu >= bookOff + bookW) {
          value = 3;
        } else {
          value = t.at(static_cast<int>((fu - bookOff) * t.h / (2 * inner)), static_cast<int>(fv * t.h / (2 * inner)));
        }
      } else {
        value = t.at(static_cast<int>(fu * t.w / (2 * inner)), static_cast<int>(fv * t.h / (2 * inner)));
      }
      picturePixel(r, X, sy, kLevelOf[value], inverted);
    }
  }
}

}  // namespace cf::home

#endif  // CROSSFADE_AUDIO
