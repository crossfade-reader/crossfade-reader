#pragma once

// The reader's fallback font (8a): what the reading font lacks (phonetic letters, Greek, arrows, maths, box drawing,
// shapes, symbols, dingbats; ReaderFallbackCoverage.h) drawn from one font embedded in flash
// (builtinFonts/reader_fallback.h, made by scripts/build-reader-fallback-font.py) at the reading size, through
// TtfEpdFont. Every reading family takes it (EpdFontFamily::setReaderFallback): the built-in Noto Sans, SD-card
// .cpfont families, sideloaded TTF families and a book's own fonts. Bold and italic text use its regular face.
//
// Boards with vector fonts only (CROSSPOINT_VECTOR_FONTS: PSRAM); elsewhere family() is nullptr and neither the font
// nor this code is in the image.
//
// Memory: nothing is loaded until a page asks for a character its reading font lacks and this font has (coverage is a
// table in flash). The first such glyph loads the FreeType face over the font in flash (FreeType's memory comes from
// PSRAM: FontAlloc); each point size then has a glyph cache of its own in PSRAM (kCacheBytes at most), let go with the
// other vector fonts' caches when memory runs short (a MemoryManager sink) and faulted back on the next draw. The
// face stays loaded until a restart.

#include <cstddef>
#include <cstdint>

class EpdFontFamily;

namespace readerfallback {

// The fallback for a reading family at this point size; the same object for every call with that size. nullptr
// without vector fonts, or when kMaxSizes sizes are taken.
const EpdFontFamily* family(uint16_t pointSize);

// Every size's glyph cache let go (the faces stay). Bytes freed, as the heap counts them.
size_t release();

// Point sizes whose face has been loaded (0 until a page needed the font).
int loadedSizes();

}  // namespace readerfallback
