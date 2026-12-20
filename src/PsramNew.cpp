// 5i: operator new for builds that route the indexing path to PSRAM (every reader: lib/Memory/PsramSwitch.h). Outside
// a psram::Scope it is malloc, as the toolchain's own operator new; inside one it tries PSRAM first. operator delete
// stays the toolchain's (free(), which takes a block from either heap).
#include <PsramAlloc.h>

#if CROSSFADE_PSRAM_INDEXING

#include <cstdlib>
#include <new>

void* operator new(std::size_t bytes) {
  void* p = psram::newBytes(bytes);
  if (!p) std::abort();  // what the toolchain's operator new does in this build (no exceptions)
  return p;
}
void* operator new[](std::size_t bytes) {
  void* p = psram::newBytes(bytes);
  if (!p) std::abort();
  return p;
}
void* operator new(std::size_t bytes, const std::nothrow_t&) noexcept { return psram::newBytes(bytes); }
void* operator new[](std::size_t bytes, const std::nothrow_t&) noexcept { return psram::newBytes(bytes); }

#endif
