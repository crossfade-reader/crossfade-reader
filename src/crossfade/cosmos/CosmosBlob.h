#pragma once

// The header of the Cosmos data's binary files (cache.bin, reading.bin, sky.bin): this header, then the struct's
// bytes. A change of a struct's layout changes its version (or its size, which is checked too), and the old file is
// then ignored. No card here: CosmosStore.cpp reads and writes the files, the host tests check the format
// (test/cosmos).

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO || defined(CF_HOST_TEST)

#include <cstddef>
#include <cstdint>

namespace cf::cosmos::blob {

constexpr uint32_t kMagic = 0x53434643;  // "CFCS"
enum class Kind : uint16_t { Cache = 1, Reading = 2, Sky = 3 };
constexpr uint16_t kCacheVersion = 3;  // 2: the forecast's next six hours; 3: nine days after today (was five)
constexpr uint16_t kCacheVersionFiveDays = 2;  // still read (CosmosModel.h CacheFiveDays), widened as it loads
constexpr uint16_t kReadingVersion = 1;
constexpr uint16_t kSkyVersion = 1;

struct Header {
  uint32_t magic;
  uint16_t kind;
  uint16_t version;
  uint32_t size;
};

constexpr Header head(const Kind kind, const uint16_t version, const size_t size) {
  return Header{kMagic, static_cast<uint16_t>(kind), version, static_cast<uint32_t>(size)};
}

// A file's header is this build's for `kind`: the bytes after it may be read into the struct.
constexpr bool accepts(const Header& h, const Kind kind, const uint16_t version, const size_t size) {
  return h.magic == kMagic && h.kind == static_cast<uint16_t>(kind) && h.version == version && h.size == size;
}

}  // namespace cf::cosmos::blob

#endif  // CROSSFADE_AUDIO || CF_HOST_TEST
