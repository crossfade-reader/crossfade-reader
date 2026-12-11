// MP3 decoding with minimp3. Stack need of decode(): minimp3's own frame state is on the heap (scratch_mem);
// what remains on the stack is roughly 2 KB (granule pointers/gr_info copies inside minimp3), so a 4 KB task
// stack is enough for this decoder; the device uses 8 KB for margin.
#include <cstring>

#include "Codecs.h"
#include "Mp3.h"

#define MINIMP3_IMPLEMENTATION
#ifndef MINIMP3_ONLY_MP3
#define MINIMP3_ONLY_MP3
#endif
#ifndef MINIMP3_NO_SIMD
#define MINIMP3_NO_SIMD
#endif
#include "vendor/minimp3/minimp3.h"

namespace audio {
namespace {

class Mp3Decoder : public Decoder {
 public:
  ~Mp3Decoder() override {
    release(scratch_);
    release(in_);
    release(pcm_);
  }

  bool open(AudioFile* f) override {
    f_ = f;
    if (!scanMp3(*f, scan_)) return false;
    if (!in_) {
      in_ = static_cast<uint8_t*>(allocate(kIn));
      pcm_ = static_cast<int16_t*>(allocate(sizeof(int16_t) * MINIMP3_MAX_SAMPLES_PER_FRAME));
      scratch_ = allocate(static_cast<size_t>(mp3dec_scratch_size()));
      if (!in_ || !pcm_ || !scratch_) return false;
    }
    ch_ = scan_.hdr.channels;
    rate_ = scan_.hdr.sampleRate;
    spf_ = scan_.hdr.samplesPerFrame;
    return restart(scan_.audioStart, 0, 0);
  }

  int decode(int16_t* out, int maxFrames) override {
    if (!f_ || maxFrames <= 0) return -1;
    int written = 0;
    while (written < maxFrames) {
      if (pcmPos_ >= pcmLen_) {
        if (!nextFrame()) break;
        continue;
      }
      int n = pcmLen_ - pcmPos_;
      if (n > maxFrames - written) n = maxFrames - written;
      std::memcpy(out + written * ch_, pcm_ + pcmPos_ * ch_, sizeof(int16_t) * static_cast<size_t>(n) * ch_);
      pcmPos_ += n;
      written += n;
    }
    return written;
  }

  uint32_t sampleRate() const override { return rate_; }
  uint8_t channels() const override { return ch_; }
  uint32_t durationMs() const override { return scan_.durationMs; }

  uint32_t positionMs() const override {
    const int64_t s = static_cast<int64_t>(frameIndex_ + discard_) * spf_ - (pcmLen_ - pcmPos_);
    return rate_ && s > 0 ? static_cast<uint32_t>(s * 1000 / rate_) : 0;
  }

  bool seekMs(uint32_t ms) override {
    if (!f_) return false;
    if (ms > scan_.durationMs) ms = scan_.durationMs;
    const uint64_t tf = static_cast<uint64_t>(ms) * rate_ / (1000ull * spf_);
    const uint32_t warm = tf < 2 ? static_cast<uint32_t>(tf) : 2u;  // let the bit reservoir / overlap settle
    const uint32_t offMs = static_cast<uint32_t>((tf - warm) * spf_ * 1000ull / rate_);
    uint64_t from = mp3SeekOffset(*f_, scan_, offMs);
    if (tf == 0) from = scan_.audioStart;
    uint64_t at;
    if (!mp3Resync(*f_, scan_, from, at)) {
      // Past the last frame: park at the end.
      return restart(scan_.audioEnd, static_cast<uint32_t>(tf), 0);
    }
    return restart(at, static_cast<uint32_t>(tf - warm), warm);
  }

 private:
  static constexpr uint32_t kIn = 6144;

  bool restart(uint64_t pos, uint32_t frameIndex, uint32_t discard) {
    mp3dec_init(&dec_);
    dec_.scratch_mem = scratch_;
    filePos_ = pos;
    off_ = len_ = 0;
    eof_ = false;
    pcmLen_ = pcmPos_ = 0;
    frameIndex_ = frameIndex;
    discard_ = discard;
    return f_->seek(pos);
  }

  void refill() {
    if (eof_) return;
    if (off_ > 0) {
      std::memmove(in_, in_ + off_, len_);
      off_ = 0;
    }
    while (len_ < kIn) {
      uint64_t room = scan_.audioEnd > filePos_ ? scan_.audioEnd - filePos_ : 0;
      uint32_t want = kIn - len_;
      if (want > room) want = static_cast<uint32_t>(room);
      if (!want) {
        eof_ = true;
        break;
      }
      if (f_->tell() != filePos_ && !f_->seek(filePos_)) {
        eof_ = true;
        break;
      }
      const int32_t r = f_->read(in_ + len_, want);
      if (r <= 0) {
        eof_ = true;
        break;
      }
      len_ += static_cast<uint32_t>(r);
      filePos_ += static_cast<uint64_t>(r);
    }
  }

  // Decodes the next frame into pcm_; false at the end of the stream.
  bool nextFrame() {
    for (;;) {
      if (len_ < 3200 && !eof_) refill();
      if (len_ == 0) return false;
      mp3dec_frame_info_t info;
      const int s = mp3dec_decode_frame(&dec_, in_ + off_, static_cast<int>(len_), pcm_, &info);
      off_ += static_cast<uint32_t>(info.frame_bytes);
      len_ -= static_cast<uint32_t>(info.frame_bytes);
      if (info.frame_bytes == 0) {
        if (eof_) return false;
        refill();
        if (len_ == 0) return false;
        continue;
      }
      if (info.hz == 0) continue;  // skipped junk
      frameIndex_++;
      if (s <= 0) {
        if (discard_) discard_--;
        continue;
      }
      if (discard_) {
        discard_--;
        continue;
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
  Mp3Scan scan_{};
  mp3dec_t dec_{};
  void* scratch_ = nullptr;
  uint8_t* in_ = nullptr;
  int16_t* pcm_ = nullptr;
  uint32_t off_ = 0, len_ = 0;
  uint64_t filePos_ = 0;
  bool eof_ = false;
  int pcmLen_ = 0, pcmPos_ = 0;
  uint32_t frameIndex_ = 0, discard_ = 0;
  uint32_t rate_ = 44100, spf_ = 1152;
  uint8_t ch_ = 2;
};

}  // namespace

Decoder* newMp3Decoder() { return new (std::nothrow) Mp3Decoder(); }

}  // namespace audio
