// 6t-8 TEST ONLY: AAC in ADTS frames from a byte source that only goes forward (a live station). The header of each
// frame is read and left out, and the raw access unit goes to the same codec the MP4 decoder uses (AacCodec.h).
#include "RadioSource.h"

#include "AudioConfig.h"

#if CROSSFADE_AUDIO && CROSSFADE_AAC

#include <AacCodec.h>
#include <Alloc.h>
#include <Arduino.h>

#include <atomic>
#include <cstring>
#include <new>

#include "AacDryRule.h"
#include "AudioLog.h"
#include "AudioOutput.h"

namespace audio {
namespace {

std::atomic<AudioFile*> g_radioSource{nullptr};
std::atomic<uint32_t (*)()> g_bufferedProbe{nullptr};  // 7a-13: RadioSource.h setRadioBufferedProbe()

constexpr uint32_t kRates[12] = {96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000};

// How long the codec takes per access unit, against the time that unit plays. One log line per 10 s of sound.
constexpr uint64_t kLogEveryUs = 10000000;
// Full decode with SBR that takes more than this share of real time, over a window of about 3 s of sound, switches
// the stream to plain decode for good. Well under 100 %: the decoder task shares its core with the earbud encoder and
// Wi-Fi, which take their time in bursts, and the time measured here is only the codec call (the encoder running
// between two calls is not in it), while reading the stream and resampling need time too. A decoder near 100 % keeps
// the ring at about one frame, and the earbuds run dry many times a second.
constexpr uint32_t kPlainAbovePercent = 70;
constexpr uint64_t kWindowUs = 3000000;

struct Header {
  uint32_t length = 0;  // the whole frame, header included
  uint32_t header = 0;  // 7, or 9 with a CRC
  uint32_t rate = 0;
  int channels = 0;
};

bool parse(const uint8_t* p, Header& h) {
  if (p[0] != 0xFF || (p[1] & 0xF6) != 0xF0) return false;  // syncword, layer 0
  if ((p[2] >> 6) != 1) return false;                       // AAC-LC (SBR, if any, is signalled inside)
  const int rateIndex = (p[2] >> 2) & 0x0F;
  if (rateIndex >= 12) return false;
  h.channels = ((p[2] & 1) << 2) | (p[3] >> 6);
  if (h.channels < 1 || h.channels > 2) return false;
  h.length = (static_cast<uint32_t>(p[3] & 3) << 11) | (static_cast<uint32_t>(p[4]) << 3) | (p[5] >> 5);
  h.header = (p[1] & 1) ? 7 : 9;
  h.rate = kRates[rateIndex];
  return h.length > h.header;
}

class AdtsStreamDecoder : public Decoder {
 public:
  ~AdtsStreamDecoder() override {
    delete codec_;
    release(buf_);
    release(pcm_);
  }

  bool open(AudioFile* f) override {
    f_ = f;
    if (!f_) return false;
    buf_ = static_cast<uint8_t*>(allocate(kBuf));
    pcm_ = static_cast<int16_t*>(allocate(sizeof(int16_t) * kAacPcmSamples));
    codec_ = newAacCodec();
    if (!buf_ || !pcm_ || !codec_) return false;
    Header h;
    if (!sync(h)) return false;
    if (!codec_->open(h.rate, h.channels)) return false;
    openedMs_ = millis();
    coreRate_ = h.rate;
    coreCh_ = h.channels;
    rate_ = h.rate;
    ch_ = static_cast<uint8_t>(h.channels);
    return nextFrame();  // with SBR the output rate is only known after the first frame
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
    played_ += static_cast<uint64_t>(written);
    return written;
  }

  uint32_t sampleRate() const override { return rate_; }
  uint8_t channels() const override { return ch_; }
  bool seekMs(const uint32_t ms) override { return ms == 0; }
  uint32_t positionMs() const override { return rate_ ? static_cast<uint32_t>(played_ * 1000 / rate_) : 0; }
  uint32_t durationMs() const override { return 0; }

 private:
  static constexpr uint32_t kBuf = 16384;  // an ADTS frame is at most 8191 bytes

  // At least `need` bytes from pos_ on; false when the source ends first.
  bool fill(const uint32_t need) {
    if (len_ - pos_ >= need) return true;
    if (pos_ > 0) {
      std::memmove(buf_, buf_ + pos_, len_ - pos_);
      len_ -= pos_;
      pos_ = 0;
    }
    while (len_ < need) {
      const uint32_t t0 = static_cast<uint32_t>(micros());
      const int32_t got = f_->read(buf_ + len_, kBuf - len_);
      logReadUs_ += static_cast<uint32_t>(micros()) - t0;
      if (got <= 0) return false;
      len_ += static_cast<uint32_t>(got);
    }
    return true;
  }

  // The next header that is followed by another header of the same stream.
  bool sync(Header& h) {
    for (uint32_t skipped = 0; skipped < 256 * 1024; skipped++) {
      if (!fill(9)) return false;
      Header next;
      if (parse(buf_ + pos_, h) && fill(h.length + 9) && parse(buf_ + pos_ + h.length, next) && next.rate == h.rate &&
          next.channels == h.channels)
        return true;
      pos_++;
    }
    return false;
  }

  bool nextFrame() {
    int errors = 0;
    for (;;) {
      Header h;
      if (!fill(9)) return false;
      if (!parse(buf_ + pos_, h)) {
        if (++errors > 64 || !sync(h)) return false;
      }
      if (!fill(h.length)) return false;
      uint8_t* unit = buf_ + pos_ + h.header;
      const uint32_t size = h.length - h.header;
      pos_ += h.length;
      int frames = 0, chans = 0;
      uint32_t outRate = 0;
      const uint32_t t0 = static_cast<uint32_t>(micros());
      // 7a-13: the decode task's own time per unit, waits included (the station, the engine, other tasks).
      const uint32_t wallUs = lastUnitUs_ != 0 ? t0 - lastUnitUs_ : 0;
      lastUnitUs_ = t0;
      const bool decoded = codec_->decode(unit, size, pcm_, frames, chans, outRate);
      const uint32_t us = static_cast<uint32_t>(micros()) - t0;
      if (!decoded) {
        if (++errors > 64) return false;
        continue;
      }
      if (chans < 1 || chans > 2 || frames <= 0 || frames > kAacMaxFrames) continue;
      if (outRate == 0) outRate = rate_;
      if (plain_) {
        if (!toOpenFormat(frames, chans, outRate)) {
          if (++errors > 64) return false;
          continue;
        }
      } else {
        rate_ = outRate;
        ch_ = static_cast<uint8_t>(chans);
        pcmLen_ = frames;
      }
      pcmPos_ = 0;
      measure(us, wallUs, frames, outRate);  // may switch to plain decode for the units after this one
      return true;
    }
  }

  // The time one access unit took to decode, against the time its frames play at the rate the codec gave them.
  // wallUs: since the unit before began (0 for the first).
  void measure(const uint32_t us, const uint32_t wallUs, const int frames, const uint32_t outRate) {
    const uint64_t audioUs = static_cast<uint64_t>(frames) * 1000000 / outRate;
    const uint32_t dryCount = Output::get().underruns();
    if (logUnits_ == 0) logDryBase_ = dryCount;
    logUs_ += us;
    logAudioUs_ += audioUs;
    logUnits_++;
    if (us > logMaxUs_) logMaxUs_ = us;
    if (wallUs != 0) {
      logWallUs_ += wallUs;
      logWallUnits_++;
      if (wallUs > logWallMaxUs_) logWallMaxUs_ = wallUs;
    }
    if (logAudioUs_ >= kLogEveryUs) {
      log::line("radio aac: decode avg %u us, max %u us per frame of %u us (%u%%), %s",
                static_cast<unsigned>(logUs_ / logUnits_), static_cast<unsigned>(logMaxUs_),
                static_cast<unsigned>(logAudioUs_ / logUnits_), static_cast<unsigned>(logUs_ * 100 / logAudioUs_),
                plain_ ? "plain" : "full");
      // 7a-13: what explains a decoder that does not keep up: the decode task's own time per frame with its waits
      // (the station, the engine, its core's other tasks), the part spent waiting for the station, the decoded sound
      // in hand and the earphones' dry spells, over the same 10 s.
      Output& out = Output::get();
      const uint32_t pcmRate = out.leRate() ? out.leRate() : 48000;
      log::line(
          "radio aac: with waits avg %u us, max %u us per frame; %u ms waiting for the station; PCM ring %u ms; "
          "earphones dry %u times",
          static_cast<unsigned>(logWallUnits_ ? logWallUs_ / logWallUnits_ : 0), static_cast<unsigned>(logWallMaxUs_),
          static_cast<unsigned>(logReadUs_ / 1000),
          static_cast<unsigned>(static_cast<uint64_t>(out.ring().available()) * 1000 / (pcmRate * 4)),
          static_cast<unsigned>(dryCount - logDryBase_));
      logReset();
    }
    // Only full decode with SBR working (twice the header rate out) has a lighter mode to fall back to.
    if (plain_ || plainTried_ || outRate != coreRate_ * 2) return;
    winUs_ += us;
    winAudioUs_ += audioUs;
    if (winAudioUs_ >= kWindowUs) {
      const uint32_t percent = static_cast<uint32_t>(winUs_ * 100 / winAudioUs_);
      winUs_ = winAudioUs_ = 0;
      if (percent > kPlainAbovePercent) {
        if (switchToPlain()) {
          log::line("radio aac: full decode takes %u%% of real time: plain decode from here (less treble, no gaps)",
                    static_cast<unsigned>(percent));
        } else {
          log::line("radio aac: full decode takes %u%% of real time, but plain decode would not open",
                    static_cast<unsigned>(percent));
        }
        return;
      }
    }
    // 7a-13: the symptom (AacDryRule.h): the earphones run dry again and again while the station's sound is there.
    uint32_t codecPercent = 0;
    const uint32_t dry = dryWatch_.unit(static_cast<uint32_t>(audioUs), us, millis() - openedMs_, dryCount,
                                        radioBufferedMs(), codecPercent);
    if (dry == 0) return;
    if (switchToPlain()) {
      log::line(
          "radio aac: the earphones ran dry %u times in full decode (codec %u%% of real time): plain decode from "
          "here",
          static_cast<unsigned>(dry), static_cast<unsigned>(codecPercent));
    } else {
      log::line("radio aac: the earphones ran dry %u times in full decode, but plain decode would not open",
                static_cast<unsigned>(dry));
    }
  }

  void logReset() {
    logUs_ = logAudioUs_ = 0;
    logMaxUs_ = logUnits_ = 0;
    logWallUs_ = 0;
    logWallMaxUs_ = logWallUnits_ = 0;
    logReadUs_ = 0;
  }

  // Full decode does not keep up: a new codec in plain mode (no SBR, no parametric stereo) on the same header rate
  // and channels takes over from the next access unit on. It is opened before the full one is closed, so a failed
  // open leaves the stream playing as it was. Tried once per stream; there is no way back to full decode. The caller
  // logs why.
  bool switchToPlain() {
    plainTried_ = true;
    AacCodec* plain = newAacCodec();
    if (!plain || !plain->open(coreRate_, coreCh_, true)) {
      delete plain;
      return false;
    }
    delete codec_;
    codec_ = plain;
    plain_ = true;
    last_[0] = last_[1] = 0;  // the new codec starts without overlap history, so from silence
    logReset();
    return true;
  }

  // The engine reads sampleRate() and channels() once, when it opens the stream (Pipeline::open sets up its resampler
  // and buffers from them, and the earbud stream is started at that rate), so after the switch to plain decode the
  // decoder keeps the format it opened with rather than make the engine restart. A plain frame (1024 frames at the
  // header rate, mono for HE-AAC v2) becomes, in place in pcm_, 2048 frames at twice that rate in ch_ channels. Each
  // added sample is the mean of its two neighbours (linear interpolation, half a sample late), which keeps the mirror
  // image of the treble lower than repeating samples would. False for a unit that does not fit that shape.
  bool toOpenFormat(const int frames, const int chans, const uint32_t rate) {
    if (rate * 2 != rate_ || chans > ch_ || frames * 2 > kAacMaxFrames) return false;
    int16_t lastIn[2] = {0, 0};
    for (int c = 0; c < chans; c++) lastIn[c] = pcm_[(frames - 1) * chans + c];
    // Backwards, so no input sample is overwritten before it is read: frame i is written at 2i and 2i + 1.
    for (int i = frames - 1; i >= 0; i--) {
      int16_t cur[2] = {0, 0}, mid[2] = {0, 0};
      for (int c = 0; c < chans; c++) {
        cur[c] = pcm_[i * chans + c];
        const int16_t prev = i > 0 ? pcm_[(i - 1) * chans + c] : last_[c];
        mid[c] = static_cast<int16_t>((static_cast<int32_t>(prev) + cur[c]) / 2);
      }
      for (int c = 0; c < ch_; c++) {
        const int from = chans == 1 ? 0 : c;
        pcm_[(2 * i) * ch_ + c] = mid[from];
        pcm_[(2 * i + 1) * ch_ + c] = cur[from];
      }
    }
    last_[0] = lastIn[0];
    last_[1] = lastIn[1];
    pcmLen_ = frames * 2;
    return true;
  }

  AudioFile* f_ = nullptr;
  AacCodec* codec_ = nullptr;
  uint8_t* buf_ = nullptr;
  int16_t* pcm_ = nullptr;
  uint32_t pos_ = 0, len_ = 0;
  int pcmLen_ = 0, pcmPos_ = 0;
  uint64_t played_ = 0;
  uint32_t rate_ = 48000;
  uint8_t ch_ = 2;
  uint32_t coreRate_ = 0;  // the ADTS header's rate and channels, for reopening the codec in plain mode
  int coreCh_ = 0;
  bool plain_ = false;       // plain decode since the switch, to the end of the stream
  bool plainTried_ = false;  // the switch is tried once per stream
  int16_t last_[2] = {0, 0};  // plain decode: the last decoded sample of each channel, for the interpolation
  uint64_t logUs_ = 0, logAudioUs_ = 0;  // decode time and sound time since the last log line
  uint32_t logMaxUs_ = 0, logUnits_ = 0;
  uint64_t logWallUs_ = 0;  // 7a-13, the same: time between two units' starts, waits included
  uint32_t logWallMaxUs_ = 0, logWallUnits_ = 0;
  uint64_t logReadUs_ = 0;               // ... time spent waiting in the station's reads
  uint32_t logDryBase_ = 0;              // ... the earphones' dry count at the line's start
  uint32_t lastUnitUs_ = 0;              // micros() when the last unit's decode began (0: none yet)
  uint64_t winUs_ = 0, winAudioUs_ = 0;  // the same over the fallback window
  uint32_t openedMs_ = 0;                // millis() at the stream's first frame: the dry rule leaves the start out
  aacdry::Watch dryWatch_;
};

}  // namespace

void setRadioSource(AudioFile* source) {
  g_bufferedProbe.store(nullptr);
  g_radioSource.store(source);
}
AudioFile* radioSource() { return g_radioSource.load(); }
void setRadioBufferedProbe(uint32_t (*probe)()) { g_bufferedProbe.store(probe); }
uint32_t radioBufferedMs() {
  uint32_t (*probe)() = g_bufferedProbe.load();
  return probe ? probe() : 0;
}
Decoder* newAdtsStreamDecoder() { return new (std::nothrow) AdtsStreamDecoder(); }

}  // namespace audio

#else

namespace audio {
void setRadioSource(AudioFile*) {}
AudioFile* radioSource() { return nullptr; }
void setRadioBufferedProbe(uint32_t (*)()) {}
uint32_t radioBufferedMs() { return 0; }
Decoder* newAdtsStreamDecoder() { return nullptr; }
}  // namespace audio

#endif
