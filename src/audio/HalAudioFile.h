#pragma once

#include <Arduino.h>
#include <AudioCore.h>
#include <HalStorage.h>

// AudioCore's byte source over the SD card (HalStorage is mutex-protected, so
// the decode task may read while the main task draws).
namespace audio {

class HalAudioFile : public AudioFile {
 public:
  bool open(const char* path) {
    file_ = Storage.open(path, O_RDONLY);
    if (!file_) return false;
    size_ = file_.fileSize64();
    pos_ = 0;
    return true;
  }
  // Upstream's HalFile asserts when a never-opened file is closed.
  void close() {
    if (file_.isOpen()) file_.close();
  }
  bool isOpen() const { return file_.isOpen(); }

  int32_t read(void* dst, const uint32_t n) override {
    const unsigned long t0 = micros();
    const int got = file_.read(dst, n);
    ioUs_ += static_cast<uint32_t>(micros() - t0);
    if (got > 0) pos_ += static_cast<uint64_t>(got);
    return got;
  }
  bool seek(const uint64_t pos) override {
    const unsigned long t0 = micros();
    const bool ok = file_.seek64(pos);
    ioUs_ += static_cast<uint32_t>(micros() - t0);
    if (!ok) return false;
    pos_ = pos;
    return true;
  }
  // Microseconds spent waiting in SD reads and seeks so far (c.9.3: the decoder's slow-chunk line).
  uint32_t ioUs() const { return ioUs_; }
  uint64_t tell() const override { return pos_; }
  uint64_t size() const override { return size_; }

 private:
  HalFile file_;
  uint64_t size_ = 0;
  uint64_t pos_ = 0;
  uint32_t ioUs_ = 0;
};

}  // namespace audio
