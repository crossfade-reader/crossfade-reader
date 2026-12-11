// FLAC decoding with dr_flac over the AudioFile interface.
#include <cstring>

#include "Codecs.h"

#define DR_FLAC_IMPLEMENTATION
#define DR_FLAC_NO_STDIO
#define DR_FLAC_NO_OGG
#define DR_FLAC_NO_SIMD
#define DR_FLAC_NO_WCHAR
#include "vendor/dr_flac/dr_flac.h"

namespace audio {
namespace {

// dr_flac allocation callbacks over the audio allocator. A 16-byte header remembers the block size for realloc.
void* flacAlloc(size_t sz, void*) {
  uint8_t* p = static_cast<uint8_t*>(allocate(sz + 16));
  if (!p) return nullptr;
  std::memcpy(p, &sz, sizeof(sz));
  return p + 16;
}
void flacFree(void* p, void*) {
  if (p) release(static_cast<uint8_t*>(p) - 16);
}
void* flacRealloc(void* p, size_t sz, void* ud) {
  if (!p) return flacAlloc(sz, ud);
  size_t old;
  std::memcpy(&old, static_cast<uint8_t*>(p) - 16, sizeof(old));
  void* n = flacAlloc(sz, ud);
  if (!n) return nullptr;
  std::memcpy(n, p, old < sz ? old : sz);
  flacFree(p, ud);
  return n;
}

size_t onRead(void* ud, void* dst, size_t n) {
  AudioFile* f = static_cast<AudioFile*>(ud);
  uint8_t* p = static_cast<uint8_t*>(dst);
  size_t total = 0;
  while (total < n) {
    const int32_t r = f->read(p + total, static_cast<uint32_t>(n - total));
    if (r <= 0) break;
    total += static_cast<size_t>(r);
  }
  return total;
}
drflac_bool32 onSeek(void* ud, int offset, drflac_seek_origin origin) {
  AudioFile* f = static_cast<AudioFile*>(ud);
  int64_t base = 0;
  if (origin == DRFLAC_SEEK_CUR) base = static_cast<int64_t>(f->tell());
  // dr_flac sizes the file this way. Taken for a seek from the start it read
  // a size of 0 and refused every metadata block, the seek table with them.
  if (origin == DRFLAC_SEEK_END) base = static_cast<int64_t>(f->size());
  const int64_t pos = base + offset;
  if (pos < 0) return DRFLAC_FALSE;
  return f->seek(static_cast<uint64_t>(pos)) ? DRFLAC_TRUE : DRFLAC_FALSE;
}
drflac_bool32 onTell(void* ud, drflac_int64* cursor) {
  *cursor = static_cast<drflac_int64>(static_cast<AudioFile*>(ud)->tell());
  return DRFLAC_TRUE;
}

class FlacDecoder : public Decoder {
 public:
  ~FlacDecoder() override {
    if (fl_) drflac_close(fl_);
    release(tmp_);
  }

  bool open(AudioFile* f) override {
    f_ = f;
    f->seek(0);
    drflac_allocation_callbacks cb;
    cb.pUserData = nullptr;
    cb.onMalloc = flacAlloc;
    cb.onRealloc = flacRealloc;
    cb.onFree = flacFree;
    fl_ = drflac_open(onRead, onSeek, onTell, f, &cb);
    if (!fl_) return false;
    srcCh_ = fl_->channels;
    ch_ = srcCh_ == 1 ? 1 : 2;
    rate_ = fl_->sampleRate;
    if (srcCh_ > 2) {
      tmp_ = static_cast<int16_t*>(allocate(sizeof(int16_t) * kTmpFrames * srcCh_));
      if (!tmp_) return false;
    }
    return rate_ != 0;
  }

  int decode(int16_t* out, int maxFrames) override {
    if (!fl_ || maxFrames <= 0) return -1;
    int done = 0;
    if (srcCh_ <= 2) {
      done = static_cast<int>(drflac_read_pcm_frames_s16(fl_, static_cast<drflac_uint64>(maxFrames), out));
    } else {
      while (done < maxFrames) {
        int want = maxFrames - done;
        if (want > kTmpFrames) want = kTmpFrames;
        const int got = static_cast<int>(drflac_read_pcm_frames_s16(fl_, static_cast<drflac_uint64>(want), tmp_));
        if (got <= 0) break;
        for (int i = 0; i < got; i++) downmix(tmp_ + i * srcCh_, out + (done + i) * 2);
        done += got;
        if (got < want) break;
      }
    }
    pos_ += static_cast<uint64_t>(done);
    return done;
  }

  uint32_t sampleRate() const override { return rate_; }
  uint8_t channels() const override { return ch_; }
  uint32_t durationMs() const override {
    return fl_ ? static_cast<uint32_t>(fl_->totalPCMFrameCount * 1000 / rate_) : 0;
  }
  uint32_t positionMs() const override { return rate_ ? static_cast<uint32_t>(pos_ * 1000 / rate_) : 0; }

  bool seekMs(uint32_t ms) override {
    if (!fl_) return false;
    uint64_t target = static_cast<uint64_t>(ms) * rate_ / 1000;
    if (fl_->totalPCMFrameCount && target >= fl_->totalPCMFrameCount)
      target = fl_->totalPCMFrameCount ? fl_->totalPCMFrameCount - 1 : 0;
    if (!drflac_seek_to_pcm_frame(fl_, target)) return false;
    pos_ = target;
    return true;
  }

 private:
  static constexpr int kTmpFrames = 256;
  // 3..8 channels -> stereo (centre mixed into both sides and surrounds added at -3 dB, then clipped).
  void downmix(const int16_t* in, int16_t* o) const {
    int l = in[0], r = in[1];
    if (srcCh_ >= 3) {
      const int c = in[2] * 724 / 1024;
      l += c;
      r += c;
    }
    for (int i = 4; i + 1 < srcCh_; i += 2) {
      l += in[i] * 724 / 1024;
      r += in[i + 1] * 724 / 1024;
    }
    o[0] = static_cast<int16_t>(l > 32767 ? 32767 : (l < -32768 ? -32768 : l));
    o[1] = static_cast<int16_t>(r > 32767 ? 32767 : (r < -32768 ? -32768 : r));
  }

  AudioFile* f_ = nullptr;
  drflac* fl_ = nullptr;
  int16_t* tmp_ = nullptr;
  uint32_t rate_ = 0;
  uint8_t srcCh_ = 2, ch_ = 2;
  uint64_t pos_ = 0;
};

}  // namespace

Decoder* newFlacDecoder() { return new (std::nothrow) FlacDecoder(); }

}  // namespace audio
