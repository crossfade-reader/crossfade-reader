// Test / simulator helpers over stdio. Not used by firmware code.
#pragma once
#include <cstdio>

#include "AudioFile.h"
#include "MusicIndex.h"

namespace audio {

class StdioFile : public AudioFile {
 public:
  StdioFile() = default;
  explicit StdioFile(const char* path) { open(path); }
  ~StdioFile() override { close(); }
  bool open(const char* path) {
    close();
    fp_ = std::fopen(path, "rb");
    if (!fp_) return false;
    std::fseek(fp_, 0, SEEK_END);
    size_ = static_cast<uint64_t>(std::ftell(fp_));
    std::fseek(fp_, 0, SEEK_SET);
    pos_ = 0;
    return true;
  }
  void close() {
    if (fp_) std::fclose(fp_);
    fp_ = nullptr;
  }
  bool isOpen() const { return fp_ != nullptr; }
  int32_t read(void* dst, uint32_t n) override {
    if (!fp_) return -1;
    const size_t r = std::fread(dst, 1, n, fp_);
    pos_ += r;
    return static_cast<int32_t>(r);
  }
  bool seek(uint64_t pos) override {
    if (!fp_) return false;
    if (std::fseek(fp_, static_cast<long>(pos), SEEK_SET) != 0) return false;
    pos_ = pos;
    return true;
  }
  uint64_t tell() const override { return pos_; }
  uint64_t size() const override { return size_; }

 private:
  std::FILE* fp_ = nullptr;
  uint64_t size_ = 0, pos_ = 0;
};

class StdioSink : public ByteSink {
 public:
  explicit StdioSink(const char* path) { fp_ = std::fopen(path, "wb"); }
  ~StdioSink() override {
    if (fp_) std::fclose(fp_);
  }
  bool ok() const { return fp_ != nullptr; }
  bool write(const void* p, uint32_t n) override { return fp_ && std::fwrite(p, 1, n, fp_) == n; }
  bool seek(uint64_t pos) override { return fp_ && std::fseek(fp_, static_cast<long>(pos), SEEK_SET) == 0; }

 private:
  std::FILE* fp_ = nullptr;
};

}  // namespace audio
