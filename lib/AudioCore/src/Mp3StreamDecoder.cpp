// MP3 from a byte source that only goes forward (a live station): no scan, no length, no seeking. The frames are
// found and decoded by minimp3 as they come (its code is compiled in Mp3Decoder.cpp).
#include <cstring>
#include <new>

#include "Codecs.h"
#include "Decoder.h"

#ifndef MINIMP3_ONLY_MP3
#define MINIMP3_ONLY_MP3
#endif
#ifndef MINIMP3_NO_SIMD
#define MINIMP3_NO_SIMD
#endif
#include "vendor/minimp3/minimp3.h"

namespace audio {
namespace {

class Mp3StreamDecoder : public Decoder {
 public:
  ~Mp3StreamDecoder() override {
    release(scratch_);
    release(in_);
    release(pcm_);
  }

  bool open(AudioFile* f) override {
    f_ = f;
    if (!f_) return false;
    in_ = static_cast<uint8_t*>(allocate(kIn));
    pcm_ = static_cast<int16_t*>(allocate(sizeof(int16_t) * MINIMP3_MAX_SAMPLES_PER_FRAME));
    scratch_ = allocate(static_cast<size_t>(mp3dec_scratch_size()));
    if (!in_ || !pcm_ || !scratch_) return false;
    mp3dec_init(&dec_);
    dec_.scratch_mem = scratch_;
    // The first frame that decodes gives the rate and channels the stream keeps.
    if (!nextFrame(true)) return false;
    return rate_ != 0;
  }

  int decode(int16_t* out, int maxFrames) override {
    if (!f_ || maxFrames <= 0) return -1;
    int written = 0;
    while (written < maxFrames) {
      if (pcmPos_ >= pcmLen_) {
        if (!nextFrame(false)) break;
        continue;
      }
      int n = pcmLen_ - pcmPos_;
      if (n > maxFrames - written) n = maxFrames - written;
      std::memcpy(out + written * ch_, pcm_ + pcmPos_ * ch_, sizeof(int16_t) * static_cast<size_t>(n) * ch_);
      pcmPos_ += n;
      written += n;
    }
    played_ += static_cast<uint64_t>(written);
    return written;
  }

  uint32_t sampleRate() const override { return rate_; }
  uint8_t channels() const override { return ch_; }
  bool seekMs(const uint32_t ms) override { return ms == 0; }
  uint32_t positionMs() const override { return rate_ ? static_cast<uint32_t>(played_ * 1000 / rate_) : 0; }
  uint32_t durationMs() const override { return 0; }

 private:
  static constexpr uint32_t kIn = 8192;

  bool refill() {
    if (off_ > 0) {
      std::memmove(in_, in_ + off_, len_);
      off_ = 0;
    }
    if (len_ >= kIn) return true;
    const int32_t r = f_->read(in_ + len_, kIn - len_);
    if (r <= 0) return false;
    len_ += static_cast<uint32_t>(r);
    return true;
  }

  bool nextFrame(const bool first) {
    uint32_t junk = 0;
    for (;;) {
      if (len_ < 3200 && !refill() && len_ == 0) return false;
      mp3dec_frame_info_t info;
      const int s = mp3dec_decode_frame(&dec_, in_ + off_, static_cast<int>(len_), pcm_, &info);
      off_ += static_cast<uint32_t>(info.frame_bytes);
      len_ -= static_cast<uint32_t>(info.frame_bytes);
      if (info.frame_bytes == 0) {
        // Not a whole frame in what is buffered: more is needed (a full buffer without one is not MP3).
        if (len_ >= kIn) {
          off_ = len_ = 0;
          if (++junk > 64) return false;
        }
        if (!refill()) return false;
        continue;
      }
      if (info.hz == 0 || s <= 0) {
        if (first && ++junk > 400) return false;
        continue;
      }
      if (first || rate_ == 0) {
        rate_ = static_cast<uint32_t>(info.hz);
        ch_ = static_cast<uint8_t>(info.channels == 1 ? 1 : 2);
      } else if (static_cast<uint32_t>(info.hz) != rate_) {
        continue;  // a frame of another rate in a live stream: left out
      }
      if (info.channels != ch_) convert(s, info.channels);
      pcmLen_ = s;
      pcmPos_ = 0;
      return true;
    }
  }

  void convert(int frames, int fromCh) {
    if (fromCh == 1 && ch_ == 2) {
      for (int i = frames - 1; i >= 0; i--) pcm_[2 * i] = pcm_[2 * i + 1] = pcm_[i];
    } else if (fromCh == 2 && ch_ == 1) {
      for (int i = 0; i < frames; i++) pcm_[i] = static_cast<int16_t>((pcm_[2 * i] + pcm_[2 * i + 1]) / 2);
    }
  }

  AudioFile* f_ = nullptr;
  mp3dec_t dec_{};
  void* scratch_ = nullptr;
  uint8_t* in_ = nullptr;
  int16_t* pcm_ = nullptr;
  uint32_t off_ = 0, len_ = 0;
  int pcmLen_ = 0, pcmPos_ = 0;
  uint64_t played_ = 0;
  uint32_t rate_ = 0;
  uint8_t ch_ = 2;
};

}  // namespace

Decoder* newMp3StreamDecoder() { return new (std::nothrow) Mp3StreamDecoder(); }

}  // namespace audio
