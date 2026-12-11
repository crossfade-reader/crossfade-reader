#pragma once

#include <expat.h>

#include <cstdlib>

#if defined(ESP_PLATFORM) && defined(FREEINK_DEVICE_PICCO)
#include <esp_heap_caps.h>
#define XML_PARSER_CREATE_PSRAM 1
#else
#define XML_PARSER_CREATE_PSRAM 0
#endif

// A parser as XML_ParserCreate(nullptr) makes it. On the Picco its memory comes from PSRAM first (5i): expat takes
// many blocks of about 1 KB, which the default heap serves from the internal RAM the earbud link needs. The normal
// heap is the fallback when PSRAM has no room. (Same rule as lib/Memory/PsramAlloc.h; repeated here so this header
// needs nothing beyond expat.)
inline XML_Parser createXmlParser() {
#if XML_PARSER_CREATE_PSRAM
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
