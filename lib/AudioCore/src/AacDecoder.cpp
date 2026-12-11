// AAC in MP4 (.m4a, .m4b): the container, the sample cursor and seeking. The AAC frames themselves are decoded by
// the codec behind AacCodec.h (Espressif's esp_audio_codec on the device).
#include "Decoder.h"

#if CROSSFADE_AAC

#include <cstring>

#include "AacCodec.h"
#include "Codecs.h"
#include "Mp4.h"

namespace audio {
namespace {

class AacDecoder : public Decoder {
 public:
  ~AacDecoder() override {
    delete codec_;
    release(in_);
    release(pcm_);
  }

  bool open(AudioFile* f) override {
    f_ = f;
    if (!mp4Parse(*f, parsed_, nullptr, nullptr, 0, nullptr) || parsed_.audioIdx < 0) return false;
    const Mp4Trak& t = parsed_.traks[parsed_.audioIdx];
    if (t.objectType != 0x40 && t.objectType != 0x66 && t.objectType != 0x67 && t.objectType != 0x68) return false;
    int aot, cfg;
    uint32_t rate;
    if (!parseAsc(t.asc, t.ascLen, aot, rate, cfg)) return false;
    if (cfg < 1 || cfg > 2 || aot != 2) return false;  // an AAC-LC core, mono or stereo (the codec does not take Main)
    timescale_ = t.timescale;
    durationMs_ = static_cast<uint32_t>(t.duration * 1000 / t.timescale);
    if (!samples_.init(f, t)) return false;

    codec_ = newAacCodec();
    in_ = static_cast<uint8_t*>(allocate(kInCap));
    pcm_ = static_cast<int16_t*>(allocate(sizeof(int16_t) * kAacPcmSamples));
    if (!codec_ || !in_ || !pcm_) return false;
    if (!codec_->open(rate, cfg)) return false;
    rate_ = rate;
    ch_ = static_cast<uint8_t>(cfg);
    // Decode the first frame now: with SBR the output rate is only known afterwards.
    if (!nextFrame()) return false;
    return true;
  }

  int decode(int16_t* out, int maxFrames) override {
    if (!codec_ || maxFrames <= 0) return -1;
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
  uint32_t durationMs() const override { return durationMs_; }

  uint32_t positionMs() const override {
    if (pcmPos_ < pcmLen_)
      return rate_ ? static_cast<uint32_t>((frameStart_ + static_cast<uint64_t>(pcmPos_)) * 1000 / rate_) : 0;
    if (discard_)
      return static_cast<uint32_t>(targetTicks_ * 1000 / timescale_);  // seeked; priming frame still to skip
    if (samples_.valid()) return static_cast<uint32_t>(samples_.ticks() * 1000 / timescale_);
    return durationMs_;
  }

  bool seekMs(uint32_t ms) override {
    if (!codec_) return false;
    const uint64_t ticks = static_cast<uint64_t>(ms) * timescale_ / 1000;
    if (!samples_.seekTicks(ticks)) {
      pcmLen_ = pcmPos_ = 0;
      return samples_.index() >= samples_.sampleCount();  // parked at the end
    }
    // Start one frame earlier so the overlap-add has its previous block, and discard that frame's output.
    uint32_t target = samples_.index();
    targetTicks_ = samples_.ticks();
    uint32_t discard = 0;
    if (target > 0) {
      samples_.seekSample(target - 1);
      discard = 1;
    }
    codec_->flush();
    pcmLen_ = pcmPos_ = 0;
    discard_ = discard;
    return true;
  }

 private:
  static constexpr uint32_t kInCap = 8192;

  bool nextFrame() {
    int errors = 0;
    for (;;) {
      uint64_t off;
      uint32_t size;
      if (!samples_.current(off, size)) return false;
      const uint64_t startTicks = samples_.ticks();
      samples_.advance();
      if (size == 0 || size > kInCap || !f_->readAt(off, in_, size)) {
        if (++errors > 16) return false;
        continue;
      }
      int frames = 0, chans = 0;
      uint32_t outRate = 0;
      if (!codec_->decode(in_, size, pcm_, frames, chans, outRate)) {
        if (++errors > 16) return false;
        continue;
      }
      if (chans < 1 || chans > 2 || frames <= 0 || frames > kAacMaxFrames) continue;
      if (outRate > 0) rate_ = outRate;
      ch_ = static_cast<uint8_t>(chans);
      if (discard_) {
        discard_--;
        continue;
      }
      pcmLen_ = frames;
      pcmPos_ = 0;
      frameStart_ = startTicks * rate_ / timescale_;
      return true;
    }
  }

  AudioFile* f_ = nullptr;
  Mp4Parsed parsed_{};
  Mp4Samples samples_;
  AacCodec* codec_ = nullptr;
  uint8_t* in_ = nullptr;
  int16_t* pcm_ = nullptr;
  int pcmLen_ = 0, pcmPos_ = 0;
  uint64_t frameStart_ = 0, targetTicks_ = 0;
  uint32_t discard_ = 0;
  uint32_t timescale_ = 1, durationMs_ = 0, rate_ = 44100;
  uint8_t ch_ = 2;
};

}  // namespace

Decoder* newAacDecoder() { return new (std::nothrow) AacDecoder(); }

}  // namespace audio

#endif  // CROSSFADE_AAC
