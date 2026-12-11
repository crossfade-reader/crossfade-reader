#include "Dsp.h"

#include <cstring>

extern "C" {
#include "vendor/sonic/sonic.h"
}

namespace audio {

// ---- TimeStretch ----------------------------------------------------------------------------------------------

TimeStretch::~TimeStretch() {
  if (stream_) sonicDestroyStream(static_cast<sonicStream>(stream_));
}

bool TimeStretch::init(uint32_t rate, uint8_t channels) {
  if (stream_) sonicDestroyStream(static_cast<sonicStream>(stream_));
  stream_ = sonicCreateStream(static_cast<int>(rate), channels);
  rate_ = rate;
  channels_ = channels;
  if (!stream_) return false;
  sonicSetSpeed(static_cast<sonicStream>(stream_), speed_);
  sonicSetPitch(static_cast<sonicStream>(stream_), 1.0f);
  return true;
}

void TimeStretch::setSpeed(float s) {
  if (s < 0.5f) s = 0.5f;
  if (s > 3.0f) s = 3.0f;
  speed_ = s;
  if (stream_) sonicSetSpeed(static_cast<sonicStream>(stream_), s);
}

void TimeStretch::write(const int16_t* in, int frames) {
  if (stream_ && frames > 0) sonicWriteShortToStream(static_cast<sonicStream>(stream_), const_cast<short*>(in), frames);
}

int TimeStretch::read(int16_t* out, int maxFrames) {
  return stream_ ? sonicReadShortFromStream(static_cast<sonicStream>(stream_), out, maxFrames) : 0;
}

int TimeStretch::available() const { return stream_ ? sonicSamplesAvailable(static_cast<sonicStream>(stream_)) : 0; }

void TimeStretch::flush() {
  if (stream_) sonicFlushStream(static_cast<sonicStream>(stream_));
}

void TimeStretch::reset() {
  if (rate_) init(rate_, channels_);
}

// ---- Resampler ------------------------------------------------------------------------------------------------

void Resampler::init(uint32_t inRate, uint32_t outRate, uint8_t channels) {
  inRate_ = inRate;
  outRate_ = outRate;
  ch_ = channels < 1 ? 1 : (channels > kMaxCh ? kMaxCh : channels);
  step_ = (inRate && outRate && inRate != outRate)
              ? static_cast<uint32_t>((static_cast<uint64_t>(inRate) << 16) / outRate)
              : 65536u;
  reset();
}

void Resampler::reset() {
  frac_ = 0;
  idx_ = -1;
  std::memset(hist_, 0, sizeof(hist_));
}

int Resampler::maxOutputFor(int inFrames) const {
  if (!active()) return inFrames;
  return static_cast<int>((static_cast<uint64_t>(inFrames) * 65536u) / step_) + 4;
}

int Resampler::process(const int16_t* in, int inFrames, int16_t* out, int maxOut, int* consumed) {
  const int ch = ch_;
  if (!active()) {
    int n = inFrames < maxOut ? inFrames : maxOut;
    std::memcpy(out, in, sizeof(int16_t) * static_cast<size_t>(n) * ch);
    if (consumed) *consumed = n;
    return n;
  }
  auto S = [&](int k, int c) -> float {
    return k < 0 ? static_cast<float>(hist_[(3 + k) * ch + c]) : static_cast<float>(in[k * ch + c]);
  };
  int produced = 0;
  int idx = idx_;
  uint32_t frac = frac_;
  bool full = false;
  while (idx + 2 <= inFrames - 1) {
    if (produced >= maxOut) {
      full = true;
      break;
    }
    const float t = static_cast<float>(frac) * (1.0f / 65536.0f);
    for (int c = 0; c < ch; c++) {
      const float x0 = S(idx - 1, c), x1 = S(idx, c), x2 = S(idx + 1, c), x3 = S(idx + 2, c);
      const float a = -0.5f * x0 + 1.5f * x1 - 1.5f * x2 + 0.5f * x3;
      const float b = x0 - 2.5f * x1 + 2.0f * x2 - 0.5f * x3;
      const float cc = -0.5f * x0 + 0.5f * x2;
      float v = ((a * t + b) * t + cc) * t + x1;
      v += v >= 0 ? 0.5f : -0.5f;
      int32_t iv = static_cast<int32_t>(v);
      if (iv > 32767) iv = 32767;
      if (iv < -32768) iv = -32768;
      out[produced * ch + c] = static_cast<int16_t>(iv);
    }
    produced++;
    frac += step_;
    idx += static_cast<int>(frac >> 16);
    frac &= 0xFFFF;
  }
  int used;
  if (full) {
    used = idx < 0 ? 0 : (idx > inFrames ? inFrames : idx);
  } else {
    used = inFrames;
  }
  // new history = the last 3 consumed samples
  int16_t nh[3 * kMaxCh];
  for (int k = 0; k < 3; k++)
    for (int c = 0; c < ch; c++) {
      const int src = used - 3 + k;
      nh[k * ch + c] = src < 0 ? hist_[(3 + src) * ch + c] : in[src * ch + c];
    }
  std::memcpy(hist_, nh, sizeof(int16_t) * 3u * static_cast<size_t>(ch));
  idx_ = idx - used;
  frac_ = frac;
  if (consumed) *consumed = used;
  return produced;
}

// ---- RingBuffer -----------------------------------------------------------------------------------------------

void RingBuffer::init(uint8_t* mem, uint32_t capacity) {
  mem_ = mem;
  cap_ = capacity;
  head_.store(0, std::memory_order_relaxed);
  tail_.store(0, std::memory_order_relaxed);
}

void RingBuffer::clear() {
  head_.store(0, std::memory_order_relaxed);
  tail_.store(0, std::memory_order_relaxed);
}

uint32_t RingBuffer::available() const {
  const uint32_t h = head_.load(std::memory_order_acquire), t = tail_.load(std::memory_order_acquire);
  return h >= t ? h - t : h + 2 * cap_ - t;
}

uint32_t RingBuffer::space() const { return cap_ - available(); }

uint32_t RingBuffer::write(const void* data, uint32_t n) {
  if (!cap_) return 0;
  const uint32_t h = head_.load(std::memory_order_relaxed), t = tail_.load(std::memory_order_acquire);
  const uint32_t used = h >= t ? h - t : h + 2 * cap_ - t;
  uint32_t room = cap_ - used;
  if (n > room) n = room;
  if (!n) return 0;
  const uint32_t pos = h >= cap_ ? h - cap_ : h;
  const uint32_t first = cap_ - pos < n ? cap_ - pos : n;
  std::memcpy(mem_ + pos, data, first);
  if (n > first) std::memcpy(mem_, static_cast<const uint8_t*>(data) + first, n - first);
  uint32_t nh = h + n;
  if (nh >= 2 * cap_) nh -= 2 * cap_;
  head_.store(nh, std::memory_order_release);
  return n;
}

uint32_t RingBuffer::read(void* dst, uint32_t n) {
  if (!cap_) return 0;
  const uint32_t t = tail_.load(std::memory_order_relaxed), h = head_.load(std::memory_order_acquire);
  const uint32_t used = h >= t ? h - t : h + 2 * cap_ - t;
  if (n > used) n = used;
  if (!n) return 0;
  const uint32_t pos = t >= cap_ ? t - cap_ : t;
  const uint32_t first = cap_ - pos < n ? cap_ - pos : n;
  std::memcpy(dst, mem_ + pos, first);
  if (n > first) std::memcpy(static_cast<uint8_t*>(dst) + first, mem_, n - first);
  uint32_t nt = t + n;
  if (nt >= 2 * cap_) nt -= 2 * cap_;
  tail_.store(nt, std::memory_order_release);
  return n;
}

uint32_t RingBuffer::skip(uint32_t n) {
  if (!cap_) return 0;
  const uint32_t t = tail_.load(std::memory_order_relaxed), h = head_.load(std::memory_order_acquire);
  const uint32_t used = h >= t ? h - t : h + 2 * cap_ - t;
  if (n > used) n = used;
  if (!n) return 0;
  uint32_t nt = t + n;
  if (nt >= 2 * cap_) nt -= 2 * cap_;
  tail_.store(nt, std::memory_order_release);
  return n;
}

// ---- Pipeline -------------------------------------------------------------------------------------------------

Pipeline::~Pipeline() {
  release(decBuf_);
  release(stBuf_);
  release(outBlock_);
}

bool Pipeline::open(Decoder* d, uint32_t outRate) {
  release(decBuf_);
  release(stBuf_);
  release(outBlock_);
  decBuf_ = stBuf_ = outBlock_ = nullptr;
  dec_ = d;
  if (!d || !outRate) return false;
  inRate_ = d->sampleRate();
  outRate_ = outRate;
  ch_ = d->channels() == 1 ? 1 : 2;
  decChunk_ = outRate_ > inRate_ * 2 ? 128 : 512;
  stCap_ = 512;
  rs_.init(inRate_, outRate_, ch_);
  outCap_ = rs_.maxOutputFor(stCap_) + 8;
  decBuf_ = static_cast<int16_t*>(allocate(sizeof(int16_t) * static_cast<size_t>(decChunk_) * ch_));
  stBuf_ = static_cast<int16_t*>(allocate(sizeof(int16_t) * static_cast<size_t>(stCap_) * ch_));
  outBlock_ = static_cast<int16_t*>(allocate(sizeof(int16_t) * static_cast<size_t>(outCap_) * ch_));
  if (!decBuf_ || !stBuf_ || !outBlock_) return false;
  if (!ts_.init(inRate_, ch_)) return false;
  ts_.setSpeed(speed_);
  stretchEngaged_ = speed_ != 1.0f;
  outLen_ = outPos_ = 0;
  ended_ = flushed_ = false;
  errorRun_ = 0;
  gain_ = target_ = 32768 << 8;
  step_ = 0;
  return true;
}

void Pipeline::setSpeed(float s) {
  if (s < 0.5f) s = 0.5f;
  if (s > 3.0f) s = 3.0f;
  speed_ = s;
  ts_.setSpeed(s);
  if (s != 1.0f) stretchEngaged_ = true;
}

// Produces the next block into outBlock_. False when the source has ended and everything is drained.
bool Pipeline::refill() {
  outLen_ = outPos_ = 0;
  for (;;) {
    // 1) drain whatever the stretcher already holds
    if (stretchEngaged_) {
      int m = ts_.read(stBuf_, stCap_);
      if (m > 0) {
        int used = 0;
        outLen_ = rs_.process(stBuf_, m, outBlock_, outCap_, &used);
        if (outLen_ > 0) return true;
        continue;
      }
    }
    if (ended_) {
      if (stretchEngaged_ && !flushed_) {
        ts_.flush();
        flushed_ = true;
        continue;
      }
      return false;
    }
    // 2) decode more
    const int n = dec_->decode(decBuf_, decChunk_);
    if (n < 0) {
      if (++errorRun_ > 8) ended_ = true;
      continue;
    }
    errorRun_ = 0;
    if (n == 0) {
      ended_ = true;
      continue;
    }
    if (stretchEngaged_) {
      ts_.write(decBuf_, n);
    } else {
      // pass straight to the resampler in stCap_-sized pieces
      int off = 0;
      while (off < n) {
        int piece = n - off;
        if (piece > stCap_) piece = stCap_;
        int used = 0;
        const int produced =
            rs_.process(decBuf_ + off * ch_, piece, outBlock_ + outLen_ * ch_, outCap_ - outLen_, &used);
        outLen_ += produced;
        off += used;
        if (used == 0) break;
      }
      if (outLen_ > 0) return true;
    }
  }
}

void Pipeline::startRamp(int32_t target, uint32_t ms) {
  target_ = target;
  const int64_t frames = static_cast<int64_t>(outRate_) * ms / 1000;
  if (frames <= 0) {
    gain_ = target;
    step_ = 0;
    return;
  }
  int64_t s = (static_cast<int64_t>(target) - gain_) / frames;
  if (s == 0) s = target > gain_ ? 1 : -1;
  step_ = static_cast<int32_t>(s);
}

void Pipeline::fadeIn(uint32_t ms) { startRamp(32768 << 8, ms); }
void Pipeline::fadeOut(uint32_t ms) { startRamp(0, ms); }
void Pipeline::setSilent(bool s) {
  gain_ = target_ = s ? 0 : (32768 << 8);
  step_ = 0;
}

int Pipeline::pull(int16_t* out, int maxFrames) {
  if (!dec_ || !outBlock_) return 0;
  int n = 0;
  while (n < maxFrames) {
    if (outPos_ >= outLen_ && !refill()) break;
    const int avail = outLen_ - outPos_;
    int take = maxFrames - n;
    if (take > avail) take = avail;
    const int16_t* src = outBlock_ + outPos_ * ch_;
    int16_t* dst = out + n * 2;
    const bool ramping = gain_ != target_;
    const bool unity = !ramping && gain_ == (32768 << 8);
    for (int i = 0; i < take; i++) {
      int32_t l, r;
      if (ch_ == 1) {
        l = r = src[i];
      } else {
        l = src[2 * i];
        r = src[2 * i + 1];
      }
      if (!unity) {
        if (gain_ != target_) {
          gain_ += step_;
          if ((step_ > 0 && gain_ >= target_) || (step_ < 0 && gain_ <= target_)) gain_ = target_;
        }
        const int32_t g = gain_ >> 8;
        l = (l * g) >> 15;
        r = (r * g) >> 15;
      }
      dst[2 * i] = static_cast<int16_t>(l);
      dst[2 * i + 1] = static_cast<int16_t>(r);
    }
    outPos_ += take;
    n += take;
  }
  return n;
}

uint32_t Pipeline::sourcePositionMs() const {
  if (!dec_) return 0;
  const int64_t pos = dec_->positionMs();
  // Frames waiting in the output block, scaled back to source time.
  const int64_t pending = static_cast<int64_t>(outLen_ - outPos_) * 1000 / (outRate_ ? outRate_ : 1);
  const int64_t src = pos - static_cast<int64_t>(static_cast<float>(pending) * speed_);
  return src > 0 ? static_cast<uint32_t>(src) : 0;
}

bool Pipeline::seekMs(uint32_t ms) {
  if (!dec_ || !dec_->seekMs(ms)) return false;
  ts_.reset();
  ts_.setSpeed(speed_);
  stretchEngaged_ = speed_ != 1.0f;
  rs_.reset();
  outLen_ = outPos_ = 0;
  ended_ = flushed_ = false;
  errorRun_ = 0;
  return true;
}

uint32_t chooseOutputRate(uint32_t fileRate, const uint32_t* rates, int count) {
  if (!rates || count <= 0) return fileRate;
  for (int i = 0; i < count; i++)
    if (rates[i] == fileRate) return fileRate;
  for (int i = 0; i < count; i++)
    if (rates[i] == 48000) return 48000;
  return rates[0];
}

}  // namespace audio
