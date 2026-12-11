#pragma once
#include <cstddef>
#include <cstdint>

namespace audio {

// Natural ("human") order, case-insensitive ASCII, digit runs compared by value.
bool naturalLess(const char* a, const char* b);
int naturalCompare(const char* a, const char* b);
// Sort key: skips leading punctuation and a leading "The " / "A ".
void sortKey(const char* in, char* out, size_t outSize);

// UTF-8 output builder. Never splits a code point; always NUL terminated.
class Utf8Out {
 public:
  Utf8Out(char* dst, size_t cap) : d_(dst), cap_(cap) {
    if (cap_) d_[0] = 0;
  }
  void put(uint32_t cp);
  void putUtf8(const uint8_t* s, size_t n);  // validates; invalid bytes become '?'
  size_t length() const { return len_; }
  bool full() const { return full_; }

 private:
  char* d_;
  size_t cap_, len_ = 0;
  bool full_ = false;
};

// Decodes an ID3-style text payload (enc 0 Latin-1, 1 UTF-16 BOM, 2 UTF-16BE, 3 UTF-8) up to the first terminator.
// Returns bytes consumed from src including the terminator if present.
size_t decodeId3Text(uint8_t enc, const uint8_t* src, size_t n, Utf8Out& out);
// Same but for UTF-16 without terminators handling (used for descriptions): returns consumed bytes.
void copyTrunc(char* dst, size_t cap, const char* src);

}  // namespace audio
