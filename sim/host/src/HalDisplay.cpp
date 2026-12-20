#include "HalDisplay.h"

#include <GfxRenderer.h>
#include <SDL.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <mutex>
#include <vector>

#include "SimShot.h"

// Grey levels the four panel tones are shown as. The SSD1677 gray LUT gives four tones; the exact
// luminance of a real panel depends on temperature and waveform, so these are evenly spaced.
static constexpr uint8_t kGrayWhite = 255;
static constexpr uint8_t kGrayLight = 170;
static constexpr uint8_t kGrayDark = 85;
static constexpr uint8_t kGrayBlack = 0;

static SDL_Window* window = nullptr;
static SDL_Renderer* sdl_renderer = nullptr;
static SDL_Texture* texture = nullptr;
static bool headless = false;

// The panel's native size: the board profile's (800x480 on the Picco and the X4 Classic), or SIM_SIZE=<w>x<h> read
// as the portrait picture, so native <h> x <w>.
namespace {
struct PanelSize {
  int w = HalDisplay::DISPLAY_WIDTH;
  int h = HalDisplay::DISPLAY_HEIGHT;
};

PanelSize readPanelSize() {
  PanelSize p;
  if (BoardConfig::ACTIVE.displayWidth % 8 == 0 && BoardConfig::ACTIVE.displayWidth <= HalDisplay::SIM_MAX_WIDTH &&
      BoardConfig::ACTIVE.displayHeight <= HalDisplay::SIM_MAX_HEIGHT) {
    p.w = BoardConfig::ACTIVE.displayWidth;
    p.h = BoardConfig::ACTIVE.displayHeight;
  }
  const char* v = getenv("SIM_SIZE");
  if (!v || !*v) return p;
  int portraitW = 0, portraitH = 0;
  if (sscanf(v, "%dx%d", &portraitW, &portraitH) != 2 || portraitH % 8 != 0 || portraitH <= 0 || portraitW <= 0 ||
      portraitH > HalDisplay::SIM_MAX_WIDTH || portraitW > HalDisplay::SIM_MAX_HEIGHT) {
    fprintf(stderr, "[SIM] SIM_SIZE=%s ignored: <w>x<h>, h a multiple of 8, at most %dx%d\n", v, HalDisplay::SIM_MAX_HEIGHT,
            HalDisplay::SIM_MAX_WIDTH);
    return p;
  }
  p.w = portraitH;
  p.h = portraitW;
  return p;
}

const PanelSize& panel() {
  static const PanelSize p = readPanelSize();
  return p;
}
int panelW() { return panel().w; }
int panelH() { return panel().h; }
int panelWB() { return panel().w / 8; }
size_t bufferBytes() { return static_cast<size_t>(panelWB()) * panelH(); }
}  // namespace

uint16_t HalDisplay::getDisplayWidth() const { return static_cast<uint16_t>(panelW()); }
uint16_t HalDisplay::getDisplayHeight() const { return static_cast<uint16_t>(panelH()); }

// Composed frame (grey values 0..255), written by the render task, read by the main thread.
static uint8_t pixelBuf[HalDisplay::SIM_MAX_WIDTH * HalDisplay::SIM_MAX_HEIGHT];
static std::mutex pixelMutex;
static std::atomic<bool> pendingPresent{false};
static std::atomic<unsigned long> frames{0};
std::atomic<bool> quitRequested{false};

static int currentWindowWidth = 0;
static int currentWindowHeight = 0;

namespace {
struct GrayState {
  std::array<uint8_t, HalDisplay::SIM_MAX_BUFFER_SIZE> bwBase{};
  std::array<uint8_t, HalDisplay::SIM_MAX_BUFFER_SIZE> lsb{};
  std::array<uint8_t, HalDisplay::SIM_MAX_BUFFER_SIZE> msb{};
  bool lsbValid = false, msbValid = false, bwValid = false;
} gray;

bool getBit(const uint8_t* buffer, int x, int y) {
  return (buffer[(y * panelW() + x) / 8] & (1 << (7 - (x % 8)))) != 0;
}

void publishBw(const uint8_t* fb) {
  std::lock_guard<std::mutex> lock(pixelMutex);
  const int W = panelW(), H = panelH();
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++) pixelBuf[y * W + x] = getBit(fb, x, y) ? kGrayWhite : kGrayBlack;
  frames++;
  pendingPresent.store(true);
}

void clearPlanes() {
  gray.lsb.fill(0);
  gray.msb.fill(0);
  gray.lsbValid = gray.msbValid = false;
}

void snapshotBase(const uint8_t* fb) {
  memcpy(gray.bwBase.data(), fb, bufferBytes());
  gray.bwValid = true;
  clearPlanes();
}

// Overlay masks (see GrayscaleCapabilities.h): (LSB,MSB) 11 = dark, 01 = light, 00 = unchanged B/W.
void composeGray() {
  const uint8_t* base = gray.bwValid ? gray.bwBase.data() : display.getFrameBuffer();
  std::lock_guard<std::mutex> lock(pixelMutex);
  const int W = panelW(), H = panelH();
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++) {
      const bool white = getBit(base, x, y);
      const bool l = gray.lsbValid && getBit(gray.lsb.data(), x, y);
      const bool m = gray.msbValid && getBit(gray.msb.data(), x, y);
      uint8_t level = white ? kGrayWhite : kGrayBlack;
      if (!white) {
        if (m) level = l ? kGrayDark : kGrayLight;
        else if (l) level = kGrayDark;
      }
      pixelBuf[y * W + x] = level;
    }
  frames++;
  pendingPresent.store(true);
}
}  // namespace

static bool isPortrait(GfxRenderer::Orientation o) {
  return o == GfxRenderer::Portrait || o == GfxRenderer::PortraitInverted;
}

static void logicalSize(GfxRenderer::Orientation o, int* w, int* h) {
  *w = isPortrait(o) ? panelH() : panelW();
  *h = isPortrait(o) ? panelW() : panelH();
}

// Logical (user-visible) pixel (lx,ly) -> panel pixel; the inverse of GfxRenderer::tapToLogical.
static void logicalToPanel(GfxRenderer::Orientation o, int lx, int ly, int* px, int* py) {
  const int W = panelW(), H = panelH();
  switch (o) {
    case GfxRenderer::Portrait: *px = ly; *py = H - 1 - lx; break;
    case GfxRenderer::PortraitInverted: *px = W - 1 - ly; *py = lx; break;
    case GfxRenderer::LandscapeClockwise: *px = W - 1 - lx; *py = H - 1 - ly; break;
    default: *px = lx; *py = ly; break;
  }
}

HalDisplay::HalDisplay() {}
HalDisplay::~HalDisplay() {}

HalDisplay::GrayscaleCapabilities HalDisplay::grayscaleCapabilities(GrayscaleMode mode) const {
  GrayscaleCapabilities caps;
  if (mode == GrayscaleMode::Overlay) {
    caps.encoding = freeink::GrayscaleEncoding::OverlayMasks;
    caps.stripUploads = true;
  }
  return caps;
}

void HalDisplay::begin(bool) {
  headless = SimShot::headless();
  memset(pixelBuf, kGrayWhite, sizeof(pixelBuf));
  if (headless) return;
  if (SDL_Init(SDL_INIT_VIDEO) < 0) {
    std::cerr << "SDL could not initialize: " << SDL_GetError() << std::endl;
    headless = true;
    return;
  }
  extern GfxRenderer renderer;
  int winW = 0, winH = 0;
  logicalSize(renderer.getOrientation(), &winW, &winH);
  window = SDL_CreateWindow("CrossFade picco-sim", SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED, winW, winH,
                            SDL_WINDOW_SHOWN | SDL_WINDOW_ALLOW_HIGHDPI);
  sdl_renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED);
  SDL_RenderSetLogicalSize(sdl_renderer, winW, winH);
  currentWindowWidth = winW;
  currentWindowHeight = winH;
  SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "1");
  texture = SDL_CreateTexture(sdl_renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, panelW(), panelH());
}

void HalDisplay::clearScreen(uint8_t color) const { memset(getFrameBuffer(), color, bufferBytes()); }

void HalDisplay::drawImage(const uint8_t* imageData, uint16_t x, uint16_t y, uint16_t w, uint16_t h, bool) const {
  uint8_t* fb = getFrameBuffer();
  const uint16_t imageWidthBytes = w / 8;
  for (uint16_t row = 0; row < h; row++) {
    const uint16_t destY = y + row;
    if (destY >= panelH()) break;
    for (uint16_t col = 0; col < imageWidthBytes; col++) {
      if ((x / 8 + col) >= panelWB()) break;
      fb[destY * panelWB() + x / 8 + col] = imageData[row * imageWidthBytes + col];
    }
  }
}

// SIM_SLOW_PANEL=1: refreshes take about as long as the Picco's (a frame 450 ms, a small area 150 ms), so input made
// meanwhile waits for them as on the device (the on-screen keyboard's presses during a refresh). Off by default.
static void slowPanel(const unsigned long ms) {
  static const bool slow = getenv("SIM_SLOW_PANEL") && *getenv("SIM_SLOW_PANEL") == '1';
  if (slow) delay(ms);
}

void HalDisplay::displayBuffer(RefreshMode, bool) {
  const uint8_t* fb = getFrameBuffer();
  snapshotBase(fb);
  publishBw(fb);
  slowPanel(450);
}

void HalDisplay::displayBufferAsync(RefreshMode mode) { displayBuffer(mode, false); }

bool HalDisplay::displayRegion(const uint16_t x, const uint16_t y, const uint16_t w, const uint16_t h,
                               uint32_t* bytesSent) {
  if (bytesSent) *bytesSent = 0;
  const int W = panelW(), H = panelH();
  if (!canDisplayRegion() || !w || !h || x >= W || y >= H || w > W - x || h > H - y) return false;
  // Whole bytes, as the panel's driver sends them.
  const int x0 = x / 8 * 8;
  const int x1 = std::min(W, (x + w + 7) / 8 * 8);
  const uint8_t* fb = getFrameBuffer();
  {
    std::lock_guard<std::mutex> lock(pixelMutex);
    for (int py = y; py < y + h; py++)
      for (int px = x0; px < x1; px++) pixelBuf[py * W + px] = getBit(fb, px, py) ? kGrayWhite : kGrayBlack;
    frames++;
    pendingPresent.store(true);
  }
  // The black-and-white base a later grey pass composes over follows the glass.
  for (int py = y; py < y + h; py++)
    memcpy(gray.bwBase.data() + static_cast<size_t>(py) * panelWB() + x0 / 8,
           fb + static_cast<size_t>(py) * panelWB() + x0 / 8, (x1 - x0) / 8);
  if (bytesSent) *bytesSent = static_cast<uint32_t>((x1 - x0) / 8) * 2 * h;
  slowPanel(150);
  return true;
}

void HalDisplay::displayGrayscaleBase(RefreshMode fallback, bool turnOffScreen) { displayBuffer(fallback, turnOffScreen); }

bool HalDisplay::displayGrayscaleBase(GrayscaleMode mode, RefreshMode fallback, bool turnOffScreen) {
  if (!grayscaleCapabilities(mode).supported()) return false;
  displayBuffer(fallback, turnOffScreen);
  return true;
}

void HalDisplay::copyGrayscaleLsbBuffers(const uint8_t* p) {
  if (p) { memcpy(gray.lsb.data(), p, bufferBytes()); gray.lsbValid = true; }
}
void HalDisplay::copyGrayscaleMsbBuffers(const uint8_t* p) {
  if (p) { memcpy(gray.msb.data(), p, bufferBytes()); gray.msbValid = true; }
}
void HalDisplay::cleanupGrayscaleBuffers(const uint8_t* bwBuffer) {
  if (bwBuffer) snapshotBase(bwBuffer);
  else { gray.bwValid = false; clearPlanes(); }
}
void HalDisplay::displayGrayBuffer(bool) { composeGray(); }

void HalDisplay::writeGrayscalePlaneStrip(bool lsbPlane, const uint8_t* rows, uint16_t yStart, uint16_t numRows) {
  const int H = panelH(), WB = panelWB();
  if (!rows || numRows == 0 || yStart >= H) return;
  const uint16_t n = (yStart + numRows > H) ? (H - yStart) : numRows;
  auto& plane = lsbPlane ? gray.lsb : gray.msb;
  memcpy(plane.data() + static_cast<size_t>(yStart) * WB, rows, static_cast<size_t>(n) * WB);
  (lsbPlane ? gray.lsbValid : gray.msbValid) = true;
}

uint8_t* HalDisplay::getFrameBuffer() const {
  static uint8_t buffer[SIM_MAX_BUFFER_SIZE];
  return buffer;
}

uint8_t* HalDisplay::lendFrameBufferStorage(uint32_t* sizeOut) {
  if (lent_) return nullptr;
  lent_ = true;
  if (sizeOut) *sizeOut = static_cast<uint32_t>(bufferBytes());
  return getFrameBuffer();
}

void HalDisplay::returnFrameBufferStorage() {
  if (!lent_) return;
  lent_ = false;
  memset(getFrameBuffer(), 0xFF, bufferBytes());
}

void HalDisplay::deepSleep() { presentIfNeeded(); }

unsigned long HalDisplay::frameCount() const { return frames.load(); }
bool HalDisplay::shouldQuit() const { return quitRequested.load(); }
void HalDisplay::requestQuit() { quitRequested.store(true); }

void HalDisplay::presentIfNeeded() {
  if (!pendingPresent.exchange(false)) return;
  if (headless || !texture || !sdl_renderer) return;

  extern GfxRenderer renderer;
  const GfxRenderer::Orientation orientation = renderer.getOrientation();
  int winW = 0, winH = 0;
  logicalSize(orientation, &winW, &winH);
  if (winW != currentWindowWidth || winH != currentWindowHeight) {
    SDL_SetWindowSize(window, winW, winH);
    SDL_RenderSetLogicalSize(sdl_renderer, winW, winH);
    currentWindowWidth = winW;
    currentWindowHeight = winH;
  }
  {
    std::lock_guard<std::mutex> lock(pixelMutex);
    static uint32_t argb[SIM_MAX_WIDTH * SIM_MAX_HEIGHT];
    for (int i = 0; i < panelW() * panelH(); i++)
      argb[i] = 0xFF000000u | (pixelBuf[i] << 16) | (pixelBuf[i] << 8) | pixelBuf[i];
    SDL_UpdateTexture(texture, nullptr, argb, panelW() * sizeof(uint32_t));
  }
  SDL_RenderClear(sdl_renderer);
  const int W = panelW(), H = panelH();
  SDL_Rect land = {0, 0, W, H};
  SDL_Rect port = {(H - W) / 2, W / 2 - H / 2, W, H};
  switch (orientation) {
    case GfxRenderer::Portrait: SDL_RenderCopyEx(sdl_renderer, texture, nullptr, &port, 90.0, nullptr, SDL_FLIP_NONE); break;
    case GfxRenderer::PortraitInverted: SDL_RenderCopyEx(sdl_renderer, texture, nullptr, &port, -90.0, nullptr, SDL_FLIP_NONE); break;
    case GfxRenderer::LandscapeClockwise: SDL_RenderCopyEx(sdl_renderer, texture, nullptr, &land, 180.0, nullptr, SDL_FLIP_NONE); break;
    default: SDL_RenderCopy(sdl_renderer, texture, nullptr, &land); break;
  }
  SDL_RenderPresent(sdl_renderer);
}

// Minimal PNG writer: 8-bit greyscale, stored (uncompressed) deflate blocks. No zlib needed.
static uint32_t crc32Update(uint32_t crc, const uint8_t* d, size_t n) {
  static uint32_t table[256];
  static bool init = false;
  if (!init) {
    for (uint32_t i = 0; i < 256; i++) {
      uint32_t c = i;
      for (int k = 0; k < 8; k++) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
      table[i] = c;
    }
    init = true;
  }
  for (size_t i = 0; i < n; i++) crc = table[(crc ^ d[i]) & 0xFF] ^ (crc >> 8);
  return crc;
}

static void putBE32(std::vector<uint8_t>& v, uint32_t x) {
  v.push_back(x >> 24); v.push_back(x >> 16); v.push_back(x >> 8); v.push_back(x);
}

static void putChunk(FILE* f, const char* type, const std::vector<uint8_t>& data) {
  std::vector<uint8_t> hdr;
  putBE32(hdr, static_cast<uint32_t>(data.size()));
  fwrite(hdr.data(), 1, 4, f);
  uint32_t crc = 0xFFFFFFFFu;
  crc = crc32Update(crc, reinterpret_cast<const uint8_t*>(type), 4);
  fwrite(type, 1, 4, f);
  if (!data.empty()) {
    crc = crc32Update(crc, data.data(), data.size());
    fwrite(data.data(), 1, data.size(), f);
  }
  std::vector<uint8_t> tail;
  putBE32(tail, crc ^ 0xFFFFFFFFu);
  fwrite(tail.data(), 1, 4, f);
}

static bool writeGrayPng(const char* path, const uint8_t* pix, int w, int h) {
  FILE* f = fopen(path, "wb");
  if (!f) return false;
  static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
  fwrite(sig, 1, 8, f);
  std::vector<uint8_t> ihdr;
  putBE32(ihdr, w); putBE32(ihdr, h);
  ihdr.push_back(8); ihdr.push_back(0); ihdr.push_back(0); ihdr.push_back(0); ihdr.push_back(0);
  putChunk(f, "IHDR", ihdr);
  std::vector<uint8_t> raw;
  raw.reserve(static_cast<size_t>(h) * (w + 1));
  for (int y = 0; y < h; y++) {
    raw.push_back(0);
    raw.insert(raw.end(), pix + static_cast<size_t>(y) * w, pix + static_cast<size_t>(y + 1) * w);
  }
  std::vector<uint8_t> z = {0x78, 0x01};
  size_t pos = 0;
  uint32_t a = 1, b = 0;
  for (uint8_t c : raw) { a = (a + c) % 65521; b = (b + a) % 65521; }
  while (pos < raw.size()) {
    const size_t n = std::min<size_t>(65535, raw.size() - pos);
    z.push_back(pos + n >= raw.size() ? 1 : 0);
    z.push_back(n & 0xFF); z.push_back(n >> 8);
    z.push_back(~n & 0xFF); z.push_back((~n >> 8) & 0xFF);
    z.insert(z.end(), raw.begin() + pos, raw.begin() + pos + n);
    pos += n;
  }
  putBE32(z, (b << 16) | a);
  putChunk(f, "IDAT", z);
  putChunk(f, "IEND", {});
  fclose(f);
  return true;
}

bool HalDisplay::savePng(const char* path) const {
  extern GfxRenderer renderer;
  int w = 0, h = 0;
  logicalSize(renderer.getOrientation(), &w, &h);
  std::vector<uint8_t> out(static_cast<size_t>(w) * h);
  {
    std::lock_guard<std::mutex> lock(pixelMutex);
    for (int ly = 0; ly < h; ly++)
      for (int lx = 0; lx < w; lx++) {
        int px, py;
        logicalToPanel(renderer.getOrientation(), lx, ly, &px, &py);
        out[static_cast<size_t>(ly) * w + lx] = pixelBuf[py * panelW() + px];
      }
  }
  return writeGrayPng(path, out.data(), w, h);
}

HalDisplay display;
