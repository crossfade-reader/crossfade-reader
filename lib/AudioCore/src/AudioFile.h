// Byte source used by every parser and decoder. The device implements it over its SD card file class.
#pragma once
#include <cstdint>

namespace audio {

class AudioFile {
 public:
  virtual ~AudioFile() = default;
  virtual int32_t read(void* dst, uint32_t n) = 0;  // bytes read, 0 at EOF, <0 error
  virtual bool seek(uint64_t pos) = 0;
  virtual uint64_t tell() const = 0;
  virtual uint64_t size() const = 0;

  // Helpers built on the virtuals.
  // Reads exactly n bytes at pos; false on short read. Virtual so a file
  // shared between tasks can make the seek and the read one step (the music
  // index: every IndexReader read comes through here).
  virtual bool readAt(uint64_t pos, void* dst, uint32_t n) {
    if (!seek(pos)) return false;
    return readFully(dst, n);
  }
  bool readFully(void* dst, uint32_t n) {
    uint8_t* p = static_cast<uint8_t*>(dst);
    while (n) {
      const int32_t r = read(p, n);
      if (r <= 0) return false;
      p += r;
      n -= static_cast<uint32_t>(r);
    }
    return true;
  }
};

}  // namespace audio
