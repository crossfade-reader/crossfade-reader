#pragma once
#include <atomic>
#include <cstdint>

#include "Alloc.h"
#include "Decoder.h"

namespace audio {

// Pitch-preserving speed (Sonic, int16). speed 0.5..3.0.
class TimeStretch {
 public:
  TimeStretch() = default;
  TimeStretch(const TimeStretch&) = delete;
  TimeStretch& operator=(const TimeStretch&) = delete;
  ~TimeStretch();
  bool init(uint32_t rate, uint8_t channels);
  void setSpeed(float s);
  float speed() const { return speed_; }
  void write(const int16_t* in, int frames);
  int read(int16_t* out, int maxFrames);
  int available() const;  // frames ready to read
  void flush();           // pad out the tail so everything buffered becomes readable
  void reset();           // drop buffered audio, keep the speed

 private:
  void* stream_ = nullptr;
  uint32_t rate_ = 0;
  uint8_t channels_ = 0;
  float speed_ = 1.0f;
};

// Streaming sample-rate converter (4-point Catmull-Rom).
class Resampler {
 public:
  void init(uint32_t inRate, uint32_t outRate, uint8_t channels);
  bool active() const { return step_ != 65536u; }
  // Consumes input until it is used up or the output is full. When inFrames is exhausted *consumed == inFrames.
  int process(const int16_t* in, int inFrames, int16_t* out, int maxOutFrames, int* consumed);
  void reset();
  // Upper bound of output frames for inFrames input frames.
  int maxOutputFor(int inFrames) const;

 private:
  static constexpr int kMaxCh = 2;
  uint32_t step_ = 65536u;
  uint32_t frac_ = 0;
  int idx_ = -1;
  uint8_t ch_ = 2;
  int16_t hist_[3 * kMaxCh] = {};
  uint32_t inRate_ = 0, outRate_ = 0;
};

// Single-producer single-consumer byte ring over caller-owned memory. Full capacity is usable.
class RingBuffer {
 public:
  RingBuffer() = default;
  void init(uint8_t* mem, uint32_t capacity);
  uint32_t write(const void* data, uint32_t n);  // producer only
  uint32_t read(void* dst, uint32_t n);          // consumer only
  uint32_t skip(uint32_t n);                     // consumer only: drops up to n bytes unread
  uint32_t available() const;
  uint32_t space() const;
  uint32_t capacity() const { return cap_; }
  void clear();  // only when both sides are stopped

 private:
  uint8_t* mem_ = nullptr;
  uint32_t cap_ = 0;
  std::atomic<uint32_t> head_{0};  // writer position in [0, 2*cap)
  std::atomic<uint32_t> tail_{0};  // reader position in [0, 2*cap)
};

// Decoder -> TimeStretch -> Resampler -> mono->stereo -> gain ramp, int16 stereo at outRate.
class Pipeline {
 public:
  Pipeline() = default;
  Pipeline(const Pipeline&) = delete;
  Pipeline& operator=(const Pipeline&) = delete;
  ~Pipeline();
  bool open(Decoder* d, uint32_t outRate);  // d is not owned
  void setSpeed(float s);                   // 0.5..3.0
  float speed() const { return speed_; }
  int pull(int16_t* outStereo, int maxFrames);  // 0 = source ended and everything drained
  void fadeIn(uint32_t ms);
  void fadeOut(uint32_t ms);
  void setSilent(bool silent);  // jump to gain 0 / unity
  bool silent() const { return gain_ == 0 && target_ == 0; }
  uint32_t sourcePositionMs() const;
  bool seekMs(uint32_t ms);

 private:
  bool refill();
  void startRamp(int32_t target, uint32_t ms);

  Decoder* dec_ = nullptr;
  uint32_t inRate_ = 0, outRate_ = 0;
  uint8_t ch_ = 2;
  float speed_ = 1.0f;
  bool ended_ = false;
  bool stretchEngaged_ = false;
  bool flushed_ = false;
  int decChunk_ = 512;
  int16_t* decBuf_ = nullptr;
  int16_t* stBuf_ = nullptr;
  int stCap_ = 512;
  int16_t* outBlock_ = nullptr;
  int outCap_ = 0, outLen_ = 0, outPos_ = 0;
  TimeStretch ts_;
  Resampler rs_;
  // gain in Q23 (unity = 32768 << 8)
  int32_t gain_ = 32768 << 8, target_ = 32768 << 8, step_ = 0;
  int errorRun_ = 0;
};

uint32_t chooseOutputRate(uint32_t fileRate, const uint32_t* deviceRates, int count);

}  // namespace audio
