#pragma once

#include <expat.h>

#include <cstdlib>

#include "../Memory/PsramSwitch.h"
#if CROSSFADE_PSRAM_INDEXING
#include <esp_heap_caps.h>
#endif

// A parser as XML_ParserCreate(nullptr) makes it. In a build that routes (every reader; lib/Memory/PsramSwitch.h,
// the switch PsramAlloc.h reads too) its memory comes from PSRAM first (5i): expat takes many blocks of about 1 KB,
// which the default heap serves from the internal RAM the earbud link needs. The normal heap is the fallback when
// PSRAM has no room. (The rule is PsramAlloc.h's psram::alloc and grow, repeated here so this header needs nothing
// beyond expat and the switch; the header is relative so every build that finds this one finds it, with no
// library search.)
inline XML_Parser createXmlParser() {
#if CROSSFADE_PSRAM_INDEXING
  static const XML_Memory_Handling_Suite suite = {
      [](size_t bytes) -> void* {
        void* p = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        return p ? p : std::malloc(bytes);
      },
      [](void* ptr, size_t bytes) -> void* {
        void* p = heap_caps_realloc(ptr, bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        return (p || bytes == 0) ? p : std::realloc(ptr, bytes);
      },
      [](void* ptr) { std::free(ptr); }};
  return XML_ParserCreate_MM(nullptr, &suite, nullptr);
#else
  return XML_ParserCreate(nullptr);
#endif
}
