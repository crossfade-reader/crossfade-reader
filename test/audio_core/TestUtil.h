// Shared helpers for the AudioCore host tests.
#pragma once
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "AudioCore.h"
#include "StdioFile.h"

#ifndef AUDIO_FIXTURE_DIR
#define AUDIO_FIXTURE_DIR "fixtures"
#endif

namespace audiotest {

using Bytes = std::vector<uint8_t>;

inline std::string fixture(const char* name) { return std::string(AUDIO_FIXTURE_DIR) + "/" + name; }

inline Bytes readFile(const std::string& path) {
  Bytes b;
  std::FILE* f = std::fopen(path.c_str(), "rb");
  if (!f) return b;
  uint8_t tmp[4096];
  size_t n;
  while ((n = std::fread(tmp, 1, sizeof(tmp), f)) > 0) b.insert(b.end(), tmp, tmp + n);
  std::fclose(f);
  return b;
}

// AudioFile over memory.
class MemFile : public audio::AudioFile {
 public:
  MemFile() = default;
  explicit MemFile(Bytes b) : d_(std::move(b)) {}
  int32_t read(void* dst, uint32_t n) override {
    if (pos_ >= d_.size()) return 0;
    if (n > d_.size() - pos_) n = static_cast<uint32_t>(d_.size() - pos_);
    std::memcpy(dst, d_.data() + pos_, n);
    pos_ += n;
    return static_cast<int32_t>(n);
  }
  bool seek(uint64_t p) override {
    if (p > d_.size()) return false;
    pos_ = static_cast<size_t>(p);
    return true;
  }
  uint64_t tell() const override { return pos_; }
  uint64_t size() const override { return d_.size(); }
  Bytes& bytes() { return d_; }

 private:
  Bytes d_;
  size_t pos_ = 0;
};

class VecSink : public audio::ByteSink {
 public:
  bool write(const void* p, uint32_t n) override {
    if (pos_ + n > d.size()) d.resize(pos_ + n);
    std::memcpy(d.data() + pos_, p, n);
    pos_ += n;
    return true;
  }
  bool seek(uint64_t p) override {
    pos_ = static_cast<size_t>(p);
    return true;
  }
  Bytes d;

 private:
  size_t pos_ = 0;
};

inline void put(Bytes& b, const void* p, size_t n) {
  const uint8_t* s = static_cast<const uint8_t*>(p);
  b.insert(b.end(), s, s + n);
}
inline void put(Bytes& b, const char* s) { put(b, s, std::strlen(s)); }
inline void put(Bytes& b, const Bytes& o) { b.insert(b.end(), o.begin(), o.end()); }
inline void be32(Bytes& b, uint32_t v) {
  b.push_back(static_cast<uint8_t>(v >> 24));
  b.push_back(static_cast<uint8_t>(v >> 16));
  b.push_back(static_cast<uint8_t>(v >> 8));
  b.push_back(static_cast<uint8_t>(v));
}
inline void be64(Bytes& b, uint64_t v) {
  be32(b, static_cast<uint32_t>(v >> 32));
  be32(b, static_cast<uint32_t>(v));
}
inline void be16(Bytes& b, uint32_t v) {
  b.push_back(static_cast<uint8_t>(v >> 8));
  b.push_back(static_cast<uint8_t>(v));
}
inline Bytes syncsafe(uint32_t n) {
  return {static_cast<uint8_t>((n >> 21) & 0x7F), static_cast<uint8_t>((n >> 14) & 0x7F),
          static_cast<uint8_t>((n >> 7) & 0x7F), static_cast<uint8_t>(n & 0x7F)};
}

// ---- MP4 atoms ----
inline Bytes box(const char* type, const Bytes& payload) {
  Bytes b;
  be32(b, static_cast<uint32_t>(payload.size() + 8));
  put(b, type);
  put(b, payload);
  return b;
}
inline Bytes box(const char* type, std::initializer_list<Bytes> kids) {
  Bytes p;
  for (const Bytes& k : kids) put(p, k);
  return box(type, p);
}

// ---- MP3 frames ----
// bitrate index / sample-rate index as in the header; MPEG1 Layer III unless version is 2 (22.05 kHz family).
inline Bytes mp3Frame(int version, int brIdx, int srIdx, bool mono, bool pad, size_t size) {
  Bytes f(size, 0);
  f[0] = 0xFF;
  f[1] = static_cast<uint8_t>(version == 1 ? 0xFB : 0xF3);  // MPEG1 or MPEG2, layer III, no CRC
  f[2] = static_cast<uint8_t>((brIdx << 4) | (srIdx << 2) | (pad ? 2 : 0));
  f[3] = static_cast<uint8_t>(mono ? 0xC0 : 0x00);
  return f;
}

// Zero-crossing frequency estimate over n frames of one channel (interleaved with `ch` channels).
inline double zeroCrossHz(const int16_t* s, int frames, int ch, uint32_t rate) {
  int crossings = 0;
  for (int i = 1; i < frames; i++) {
    const int a = s[(i - 1) * ch], b = s[i * ch];
    if ((a < 0) != (b < 0)) crossings++;
  }
  return crossings * 0.5 * rate / frames;
}

// The fixtures all carry a chirp 300..3300 Hz over `durMs`; position estimated from the first samples.
inline double chirpPositionMs(double hz, double durMs) { return (hz - 300.0) / 3000.0 * durMs; }

}  // namespace audiotest
