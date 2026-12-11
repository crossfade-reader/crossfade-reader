#pragma once

#include <AudioCore.h>

#include <atomic>
#include <cstdint>

#include "AudioLock.h"
#include "AudioOutput.h"
#include "LeAudioLink.h"

// The earbuds' half of the output (build c.9): between the feeder, which moves the engine's 48 kHz 16-bit stereo
// out of the output ring 5 ms at a time, and the LC3 encoder, which makes one 10 ms frame per CIG event for each bud.
//
//   output ring (2 s) --feeder--> LeStream FIFO (60 ms) --encoder--> link (frames for up to kAhead events ahead)
//
// Back-pressure: the link takes exactly one frame per bud every 10 ms (its radio clock is the master). The FIFO
// refuses chunks it has no room for (SinkWrite::Full), so the feeder holds them, the output ring fills and the
// decoder waits. Sound counts as played only when the FIFO takes it, so positions follow what the earbuds take,
// not what the decoder made. What has played but is not heard yet (FIFO + frames queued in the link, about 0.12 s)
// is reported by queuedMs(): a pause and the end of a file wait for it, as they wait for the USB driver's 150 ms.
//
// Channels: both buds streaming, lane 0 (left) gets L and lane 1 (right) gets R from the same 10 ms block; one bud
// streaming, it gets (L+R)/2. A bud that starts later joins at its first event; each block is split by the lanes
// streaming for that event.
//
// Pure C++ (no FreeRTOS): the device runs encodePass() on its encoder task, the simulator and the host tests from
// the output's pump.
namespace audio {

class LeStream final : public OutputSink {
 public:
  static constexpr uint32_t kFifoFrames = 2880;  // 60 ms of 48 kHz stereo
  // Frames encoded ahead of the event the link is scheduling: 60 ms. The radio sends whatever is ready, so this is
  // how long the encoder's core may stall (a flash write stops it) before an event goes out without a frame.
  static constexpr uint32_t kAhead = 6;
  // c.9.4 (L1 item 7): the pause / resume / stream-loss fixes, on with LEA CONN FAST (the default) and off with SEQ, so
  // SEQ is c.9.3's behaviour throughout. Any task.
  static void setGapFixes(bool on);
  static bool gapFixes();
  // A start (or a restart after a stall) begins this many events ahead, so its first frame is ready in time.
  static constexpr uint32_t kLead = 2;
  // At most this many blocks per pass (the device task comes back every 2 ms; at a start it catches up in two passes).
  static constexpr int kMaxPerPass = 4;

  struct Stats {
    uint32_t frames[le::kLanes] = {};  // LC3 frames handed to each lane
    uint32_t stereoBlocks = 0;         // blocks split L / R
    uint32_t monoBlocks = 0;           // blocks downmixed for one bud
    uint32_t padded = 0;               // blocks completed with silence (end of a pause or a file, a short underrun)
    uint32_t dry = 0;                  // events that went out without a frame while playing
    uint32_t lateSkips = 0;            // events the encoder reached too late (its core was stalled)
    uint32_t encodeFails = 0;
    uint32_t flushes = 0;
    uint32_t fifoMinFrames = 0;  // lowest FIFO level seen while playing, 0xFFFFFFFF: not playing
  };

  LeStream() = default;
  LeStream(const LeStream&) = delete;
  LeStream& operator=(const LeStream&) = delete;
  ~LeStream();

  // FIFO memory from the audio allocator (PSRAM on the Picco). False: no memory (logged by the caller).
  bool init();
  bool ready() const { return mem_ != nullptr; }
  void setLink(LeLink* link) { link_.store(link); }
  LeLink* link() const { return link_.load(); }

  // --- Feeder side (OutputSink): 16-bit stereo at 48 kHz, never waits. Inactive when no bud streams (nothing is
  // taken); Full when the FIFO has no room for the whole chunk or a flush is still pending.
  SinkWrite write(const int16_t* stereo, uint32_t frames) override;

  // --- Encoder side: frames for what the lanes still need, up to kAhead events ahead. playing: the output runs and
  // its sound is still coming (an event left without a frame then counts as dry); false while paused, stopped, or
  // playing out the faded tail of a pause (c.9.4). A false -> true change starts a new schedule. Returns the blocks
  // encoded. Never waits (ENC SPLIT: waits for the other core's half of a block, about one frame's encode).
  int encodePass(LeFrameEncoder& enc, bool playing);

  // --- Any task ---
  // Drop what is buffered (a seek, a new file, a stop): the FIFO and the link's frames not yet on air. The encoder
  // side does it on its next pass (it reads the FIFO); until then the FIFO takes nothing.
  void requestFlush();
  bool flushPending() const { return flushReq_.load() != flushDone_.load(); }
  // Sound handed over but not heard yet: the FIFO plus the frames queued in the link.
  uint32_t queuedMs() const;
  uint32_t fifoFrames() const { return fifo_.available() / 4; }
  // Lanes streaming now, one bit per lane.
  uint8_t lanes() const;
  // Counters since the last call.
  void takeStats(Stats& out);
  // Balance for two buds, -100 (left only) .. 0 (centre) .. +100 (right only): the other side is turned down. The
  // mono downmix for one bud is not affected. Any task.
  void setBalance(int balance);
  int balance() const { return balance_.load(); }

 private:
  static constexpr uint32_t kNone = 0xFFFFFFFFu;
  enum class Take : uint8_t { None, Whole, Padded };
  Take takeBlock(bool due);
  void encodeBlock(LeFrameEncoder& enc, uint32_t event, uint8_t active);

  std::atomic<LeLink*> link_{nullptr};
  uint8_t* mem_ = nullptr;
  RingBuffer fifo_;
  std::atomic<int> balance_{0};
  std::atomic<uint32_t> flushReq_{0};
  std::atomic<uint32_t> flushDone_{0};

  // Encoder side only. c.9.2: the work buffers sit after the FIFO in init()'s allocation (PSRAM on the Picco).
  uint32_t next_ = kNone;           // next CIG event to encode
  bool filled_ = false;             // c.9.3: the FIFO has filled since playing started (its low point counts from then)
  bool wasPlaying_ = false;         // c.9.4: the last pass's playing
  int16_t* block_ = nullptr;        // le::kFrameSamples * 2
  int16_t* mono_[le::kLanes] = {};  // le::kFrameSamples each (c.9.4: one per lane)
  int8_t channel_[le::kLanes] = {0, 1};  // per lane, from the link (the left slot may hold the right bud)
  int32_t softGain_[le::kLanes] = {32768, 32768};  // Build 6: per lane, from the link (Q15; 32768 = untouched)
  uint8_t* lc3_[le::kLanes] = {};        // le::kFrameOctetsMax each (c.9.4: one per lane; the link's frameOctets())

  SpinLock statsLock_;
  Stats stats_;
};

}  // namespace audio
