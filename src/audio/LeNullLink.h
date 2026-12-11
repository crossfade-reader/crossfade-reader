#pragma once

#include <cstdint>

#include "AudioLock.h"
#include "LeAudioLink.h"

// A link with no radio behind it (build c.9). It goes through the same states as the earbuds (connect, volume
// first, stream) and keeps the CIG's 10 ms clock, taking one frame per lane per event and counting what it was
// given, so everything in front of it (the engine, the LC3 encoder tasks, the screens, positions and pauses) runs
// as with earbuds, silently.
//
// On the Picco it is the "encoder test": it measures what the two encoder lanes cost next to the decoder and the
// screen, without the radio. In the host tests its knobs make it a slow, absent, lossy or dropped link.
//
// Clock: millis(). Thread-safe (one short lock around its state).
namespace audio {

class LeNullLink final : public LeLink {
 public:
  struct Counters {
    uint32_t heard[le::kLanes] = {};  // events that went on air with a frame
    uint32_t empty[le::kLanes] = {};  // events that went on air without one (zero-length SDU)
    uint32_t lost[le::kLanes] = {};   // frames "lost on air" (loss knob): sent, not heard
    uint32_t late = 0;                // frames handed over after their event had gone
    uint32_t overflow = 0;            // frames too far ahead for the 16-frame queue
    uint32_t dropped = 0;             // frames withdrawn by dropUnsent()
  };

  LeNullLink() = default;

  // --- Knobs (tests; the device sets lanes and name once) ---
  void setAvailable(bool available, const char* why = "");
  void setName(const char* name);
  void setLanes(int lanes);                 // 1: the left bud only, 2: both
  void setConnectDelayMs(uint32_t ms);      // connect() -> Connected
  void setStartDelayMs(uint32_t ms);        // startStream() -> Streaming (Enable + CIS + Receiver Start Ready)
  void setClockPpm(int32_t ppm);            // the radio clock runs this much fast (+) or slow (-)
  void setLossPermille(uint32_t permille);  // frames lost on air
  void setSecurity(LeSecurity security);    // what the links report once connected
  void drop();                              // the buds vanish (out of range, switched off): link lost
  // 4c: the link gets the buds back by itself after a drop (a reconnect): connected and streaming, and
  // LeLinkStatus::autoStreams moves.
  void comeBack();
  // 4c: a startStream() with nothing connected looks for the buds, connects them and streams (autoStreams moves),
  // as the radio link does for a play that found no earbuds.
  void setPlayConnects(bool on) { playConnects_ = on; }
  void budVolume(int lane, uint8_t vcs);    // the bud changes its own volume (a touch gesture)
  // One bud joins (its stream reaches Streaming, volume first) or goes (out of range, back in the case) while the
  // stream runs; the other carries on. Only while streaming.
  void setLaneStreaming(int lane, bool on);
  void setLaneChannel(int lane, int channel);  // which channel the bud on that lane plays (-1: the lane's own)
  void setFrameOctets(int octets) { frameOctets_ = octets; }  // c.9.4: what frameOctets() reports (LEA OCT)
  // Build 6: a lane whose device has no volume control of its own (LeLaneView::gainQ15; 32768 = none)
  void setLaneGain(int lane, int32_t q15);
  // Build 6: the device list. setDevices: what the next discover() finds (after setDiscoverDelayMs); the remembered
  // ones (saved) are listed at once. choose() remembers and connects one; forget() forgets the chosen one only.
  void setDevices(const LeDevice* devices, int n);
  void setDiscoverDelayMs(uint32_t ms) { discoverDelayMs_ = ms; }
  void setRefusal(LeRefusal r);              // the chosen device turns out unusable (the screens' wording)
  void setSaved(bool saved);                 // false: nothing is chosen (no name)
  void setSingle(bool single);               // the chosen device is a single one (a speaker), not a pair
  // Screens only (the simulator's SIM_LE_STATE): each lane's state as given (the left bud on lane 0), the reconnect
  // state and the link's note, held until the next connect or disconnect. Nothing streams. failDetail: a Failed bud's
  // reason, as the radio link words it ("not found": the scan never saw it; anything else: it failed after it was).
  void showStates(LeBudState left, LeBudState right, LeReconnect reconnect, const char* why,
                  const char* failDetail = "connection failed");
  uint8_t firstVolumeWritten(int lane) const;  // the first VCS value written on the current connection
  Counters counters() const;
  void resetCounters();                       // also the volume write counts
  uint8_t lastVolumeWritten(int lane) const;  // the last VCS value "written" to that bud
  uint32_t volumeWrites(int lane) const;

  // --- LeLink ---
  void connect() override;
  void disconnect() override;
  void startStream() override;
  void stopStream() override;
  void requestVolume(uint8_t vcs) override;
  void status(LeLinkStatus& out) const override;
  void forget() override;
  void discover() override;
  int devices(LeDevice* out, int max) const override;
  void choose(int index) override;
  bool clock(uint32_t& eventNow) const override;
  LeLaneView lane(int lane) const override;
  void putFrame(int lane, uint32_t event, const uint8_t* lc3) override;
  void dropUnsent() override;
  uint32_t framesQueued() const override;
  int frameOctets() const override { return frameOctets_; }

 private:
  int frameOctets_ = le::kFrameOctets;
  bool playConnects_ = false;
  mutable bool autoStart_ = false;  // the connection under way goes on to stream by itself
  static constexpr int kSlots = 16;
  struct Slot {
    uint32_t event = 0;
    bool full = false;
  };
  enum class Step : uint8_t { Idle, Connecting, Connected, Starting, Streaming };

  // All with lock_ held.
  void update() const;         // moves timed steps on and plays out events up to now
  uint32_t nowLocked() const;  // current CIG event
  void bump() const { status_.version++; }
  void setBuds(LeBudState state, const char* detail) const;
  void writeVolume(int lane, uint8_t vcs) const;

  mutable SpinLock lock_;
  mutable LeLinkStatus status_ = initialStatus();
  mutable Step step_ = Step::Idle;
  mutable unsigned long stepAt_ = 0;   // when the current timed step began (millis)
  mutable unsigned long clockT0_ = 0;  // stream start (millis)
  mutable uint32_t consumed_ = 0;      // last event played out
  mutable Slot slots_[le::kLanes][kSlots];
  mutable Counters counters_;
  mutable uint8_t written_[le::kLanes] = {};
  mutable uint8_t first_[le::kLanes] = {};
  mutable bool firstDone_[le::kLanes] = {};
  int8_t channel_[le::kLanes] = {-1, -1};
  int32_t gain_[le::kLanes] = {32768, 32768};
  static constexpr int kMaxDevices = 8;
  mutable LeDevice devices_[kMaxDevices];
  mutable int ndevices_ = 0;
  mutable bool heard_ = false;          // the last discover() has finished: the nearby ones are listed too
  mutable unsigned long discoverAt_ = 0;
  uint32_t discoverDelayMs_ = 1500;
  mutable uint32_t writes_[le::kLanes] = {};
  int lanes_ = 2;
  uint32_t connectDelayMs_ = 300;
  uint32_t startDelayMs_ = 200;
  int32_t ppm_ = 0;
  uint32_t lossPermille_ = 0;
  mutable uint32_t lossAcc_ = 0;
  LeSecurity security_ = LeSecurity::None;
  mutable uint8_t wantVolume_ = le::kFirstVolumeMax;
  mutable bool volumePending_ = false;

  static LeLinkStatus initialStatus();
};

}  // namespace audio
