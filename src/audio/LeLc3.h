#pragma once

#include <atomic>
#include <cstdint>

#include "AudioLock.h"
#include "LeAudioLink.h"

// The LC3 encoder lanes (Google liblc3 v1.1.3, lib/liblc3, Apache-2.0): 48 kHz, 10 ms, 100 octets, one mono encoder
// per bud. Build B measured 2.78 ms average and 3.0 ms worst per frame and lane on the Picco's second core
// (240 MHz, nothing else running): two lanes take about 56 % of that core.
//
// The encoder states (5.4 KB each) live in internal RAM on the Picco when there is room (c.9.2: the output decides,
// else PSRAM); the PCM in and the frame out are the caller's.
namespace audio {

class Lc3Encoder final : public LeFrameEncoder {
 public:
  struct Timing {
    uint32_t frames = 0;
    uint32_t minUs = 0;
    uint32_t maxUs = 0;
    uint64_t sumUs = 0;
    uint64_t sumCycles = 0;  // c.9.4: CPU cycles over the same frames (device; sumCycles / sumUs = the core's MHz)
  };
  // c.9.4: the 10 s line's view: per lane, and the encode time each core spent.
  struct Window {
    Timing lane[le::kLanes];
    uint64_t coreUs[2] = {};  // [0] core 0, [1] core 1 (host: everything counts as core 1)
  };

  Lc3Encoder() = default;
  Lc3Encoder(const Lc3Encoder&) = delete;
  Lc3Encoder& operator=(const Lc3Encoder&) = delete;
  ~Lc3Encoder();

  // Both lanes' encoder states, in internal RAM first (internal) or PSRAM only. False: no memory (nothing allocated
  // stays).
  bool init(bool internal = true);
  bool ready() const { return enc_[0] != nullptr; }
  // 4c: gives the states back (the radio is off). Only while nothing encodes; init() makes them again.
  void release();
  static uint32_t stateBytes();

  bool encode(int lane, const int16_t* pcm, uint8_t* out) override;
  bool encodeOctets(int lane, const int16_t* pcm, uint8_t* out, int octets) override;  // c.9.4: 20..155 octets
  // c.9.4: ENC SPLIT runs lane 1 on core 0 (a helper task) while lane 0 runs on the caller's core 1, then waits for
  // it; ENC ONE (and the host) runs them in turn, exactly as before.
  void encodePair(const int16_t* pcm0, uint8_t* out0, bool& ok0, const int16_t* pcm1, uint8_t* out1, bool& ok1,
                  int octets) override;
  bool pairsInParallel() const override;

  // c.9.4: LEA ENC SPLIT|ONE. Takes effect at the next stereo block; the first SPLIT starts the helper task (core 0,
  // priority 5, stays). False: the helper could not be started (the mode stays ONE).
  bool setSplit(bool split);
  bool split() const { return split_.load(); }
  // 5j: SPLIT is the default. What the session asked for with LEA ENC SPLIT|ONE (Auto: nothing asked) ...
  enum class Choice : uint8_t { Auto, One, Split };
  // ... and what a stream start makes of it: both cores unless ONE was asked for.
  static constexpr bool wantsSplit(const Choice c) { return c != Choice::One; }
  // LEA ENC SPLIT|ONE: the mode from the next stereo block and at every later stream start of this session. False:
  // SPLIT was asked for and the helper could not be started (the mode is ONE now; the choice is kept and tried again
  // at the next start).
  bool choose(bool split);
  Choice choice() const { return choice_.load(); }
  // A stream starts (the encoder task is being made): the session's choice, else SPLIT. False: the helper task
  // could not be started, the mode is ONE.
  bool applyDefault();
  // The radio is off and the encoder task is gone: the helper task and its 8 KB stack are given back (device). The
  // mode stays as it is; the next start makes the helper again. Only while nothing encodes.
  static void stopHelper();
  static bool helperRunning();
  // Where the helper's stack went (device), for the log line.
  static bool helperStackInternal();

  // Per-frame encode times since the last call, over both lanes.
  void takeTiming(Timing& out);
  // The same for one lane, kept apart (the radio link's per-second [SUM-L] / [SUM-R] lines).
  void takeLaneTiming(int lane, Timing& out);
  // c.9.4: per lane and per core since the last call (the le 10 s line).
  void takeWindow(Window& out);

  // c.9.4: LEA ENC BENCH (device): one encoder state on core 1, priority 5, Build B's 440 Hz -20 dBFS tone against
  // a speech-like signal, 300 frames each; one log line with both times and the core's MHz. Run while paused.
  static void bench();
  // The bench signals, 480 samples of frame `frame` (0: the tone; 1: speech-like). Frame 0 starts the sequence again.
  static void benchSignal(int kind, uint32_t frame, int16_t* pcm);

 private:
  void* mem_[le::kLanes] = {};
  void* enc_[le::kLanes] = {};
  SpinLock lock_;
  Timing timing_;
  Timing lane_[le::kLanes];
  Window window_;
  std::atomic<bool> split_{false};
  std::atomic<Choice> choice_{Choice::Auto};
};

// The encoder the output uses on the earbuds route (AudioOutputLe.cpp).
Lc3Encoder& leDefaultLc3();
// 6t-7 (AudioOutputLe.cpp): while Wi-Fi joins beside the earbud stream, both lanes encode on core 1 and the encoder
// task feeds the FIFO too, so nothing in the sound path waits for core 0.
void leWifiJoinMode(bool on);

}  // namespace audio
