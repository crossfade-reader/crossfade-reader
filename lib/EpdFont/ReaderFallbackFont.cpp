#include "ReaderFallbackFont.h"

#include "VectorFontSupport.h"

#if CROSSPOINT_VECTOR_FONTS

#include <Logging.h>
#include <MemoryManager.h>
#include <esp_heap_caps.h>

#include <atomic>
#include <mutex>
#include <new>

#include "EpdFont.h"
#include "EpdFontFamily.h"
#include "ReaderFallbackCoverage.h"
#include "TtfEpdFont.h"
#include "builtinFonts/reader_fallback.h"

namespace readerfallback {

namespace {

// A page that needs the fallback uses a few dozen of its glyphs; 32 KB holds about a hundred at 18 pt.
constexpr size_t kCacheBytes = 32 * 1024;
constexpr uint16_t kMaxGlyphs = 256;
// The built-in reading sizes (12 to 18 pt), a card font's and the headings' sizes around them.
constexpr int kMaxSizes = 16;

enum State : uint8_t { NotLoaded, Loaded, Failed };

// One point size. Its EpdFont is a stand-in over the face: coverage from the table (no face needed), glyphs and their
// bitmaps from the TTF face, which is loaded on the first glyph asked for.
struct Size {
  explicit Size(const uint16_t pt) : pointSize(pt), family(pt, &font) {}
  uint16_t pointSize;
  EpdFontData data{};
  EpdFont font{&data};
  EpdFontFamily family;
  TtfEpdFont* ttf = nullptr;
  const EpdFontData* face = nullptr;  // ttf's regular face
  std::atomic<uint8_t> state{NotLoaded};
};

Size* g_sizes[kMaxSizes] = {};
TtfEpdFont* g_master = nullptr;  // the first size loaded: the others share its FreeType face
std::mutex g_lock;
bool g_sinkRegistered = false;

void* psramNew(const size_t bytes) {
  void* p = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  return p ? p : heap_caps_malloc(bytes, MALLOC_CAP_8BIT);
}

bool load(Size& s) {
  const uint8_t now = s.state.load(std::memory_order_acquire);
  if (now != NotLoaded) return now == Loaded;
  std::lock_guard<std::mutex> lock(g_lock);
  if (s.state.load(std::memory_order_relaxed) != NotLoaded) return s.state.load() == Loaded;
  void* mem = psramNew(sizeof(TtfEpdFont));
  auto* ttf = mem ? new (mem) TtfEpdFont() : nullptr;
  bool ok = false;
  if (ttf && !g_master) {
    ttf->addResidentSource(TtfEpdFont::Regular, reader_fallback::kTtf, reader_fallback::kTtfBytes);
    ok = ttf->load(s.pointSize, /*twoBit=*/true, kCacheBytes, kMaxGlyphs);
    if (ok) g_master = ttf;
  } else if (ttf) {
    ok = ttf->loadVariantOf(*g_master, s.pointSize, /*twoBit=*/true, kCacheBytes, kMaxGlyphs);
  }
  if (!ok) {
    if (ttf) ttf->~TtfEpdFont();
    heap_caps_free(mem);
    LOG_ERR("RFB", "Reader fallback font failed to load at %u pt", s.pointSize);
    s.state.store(Failed, std::memory_order_release);
    return false;
  }
  s.ttf = ttf;
  s.face = ttf->family().getData(EpdFontFamily::REGULAR);
  s.data.advanceY = s.face->advanceY;
  s.data.ascender = s.face->ascender;
  s.data.descender = s.face->descender;
  s.state.store(Loaded, std::memory_order_release);
  LOG_DBG("RFB", "Reader fallback font loaded at %u pt", s.pointSize);
  return true;
}

bool coverageThunk(void*, const uint32_t cp) { return covers(cp); }

// Only for what the table covers: a code point it lacks is not this font's to answer (the reading font's U+FFFD).
const EpdGlyph* missThunk(void* ctx, const uint32_t cp) {
  auto& s = *static_cast<Size*>(ctx);
  if (!covers(cp) || !load(s)) return nullptr;
  return s.face->glyphMissHandler(s.face->glyphMissCtx, cp);
}

const uint8_t* bitmapThunk(void* ctx, const EpdGlyph* glyph) {
  const auto& s = *static_cast<const Size*>(ctx);
  if (s.state.load(std::memory_order_acquire) != Loaded) return nullptr;
  return s.face->vectorBitmapHandler(s.face->glyphMissCtx, glyph);
}

Size* makeSize(const uint16_t pointSize) {
  void* mem = psramNew(sizeof(Size));
  if (!mem) return nullptr;
  auto* s = new (mem) Size(pointSize);
  s->data.is2Bit = true;  // TtfEpdFont::load(twoBit = true)
  s->data.coverageHandler = &coverageThunk;
  s->data.glyphMissHandler = &missThunk;
  s->data.vectorBitmapHandler = &bitmapThunk;
  s->data.glyphMissCtx = s;
  return s;
}

}  // namespace

const EpdFontFamily* family(const uint16_t pointSize) {
  if (pointSize == 0) return nullptr;
  std::lock_guard<std::mutex> lock(g_lock);
  if (!g_sinkRegistered) {
    g_sinkRegistered = true;
    // As the other vector fonts' glyph arenas (GfxRenderer's "gfx.ttfGlyphArenas"): cheap to fault back.
    freeink::MemoryManager::instance().registerSink(
        {"font.readerFallback", 70, [](size_t) -> size_t { return release(); }});
  }
  for (Size*& s : g_sizes) {
    if (s && s->pointSize == pointSize) return &s->family;
    if (!s) {
      s = makeSize(pointSize);
      return s ? &s->family : nullptr;
    }
  }
  LOG_ERR("RFB", "No reader fallback slot left for %u pt", pointSize);
  return nullptr;
}

size_t release() {
  const size_t before = freeink::MemoryManager::instance().freeBytes();
  for (Size* s : g_sizes) {
    if (!s) continue;
    const uint8_t st = s->state.load(std::memory_order_acquire);
    if (st == Loaded) s->ttf->releaseResidentCaches();
    // A load that failed for want of memory is tried again after memory was freed.
    if (st == Failed) s->state.store(NotLoaded, std::memory_order_release);
  }
  const size_t after = freeink::MemoryManager::instance().freeBytes();
  return after > before ? after - before : 0;
}

int loadedSizes() {
  int n = 0;
  for (const Size* s : g_sizes) n += s && s->state.load(std::memory_order_acquire) == Loaded;
  return n;
}

}  // namespace readerfallback

#else  // no vector fonts: no fallback

namespace readerfallback {
const EpdFontFamily* family(uint16_t) { return nullptr; }
size_t release() { return 0; }
int loadedSizes() { return 0; }
}  // namespace readerfallback

#endif  // CROSSPOINT_VECTOR_FONTS
