#pragma once

#include <AudioCore.h>

#include <atomic>
#include <cstdint>

#include "AudioConfig.h"
#if CROSSFADE_AUDIO_LE
#include "LeAudioLink.h"
#endif

// The one owner of the USB host and the USB Audio Class driver (Picco): starts
// host mode, opens the earphones' sound output when they appear, runs the
// stream at the rate the player asks for and feeds it from a PSRAM ring buffer
// of 16-bit stereo samples. Volume is the earphones' own control (percent of
// their dB range, 20 % = -48 dB on the USB-C EarPods).
//
// Host mode is a one-way door: the USB-Serial-JTAG port (serial log, USB drive)
// comes back only after a restart.
//
// In the simulator (and the host tests) there is no USB: start() reports a
// pretend pair of earphones with the same 150 ms buffer as the driver, which
// plays in real time. Both go through feedStep(), so what moves sound to the
// earphones and counts it as played is the same code everywhere.
//
// There is a second route: Bluetooth LE Audio earbuds (LeAudioLink.h, with
// CROSSFADE_AUDIO_LE). The ring, the fades, feedStep() and the played count
// are the same; the sink is LeStream (48 kHz stereo into a 60 ms FIFO, LC3
// frames out per bud) and the USB host is never started on that route, so the
// serial log stays.
//
// Without CROSSFADE_AUDIO_LE the route is still part of this class: every
// place that depends on the route asks the le...() hooks below, and
// AudioOutputNoLe.cpp answers them ("not here"). setRoute(LeAudio) is refused.
namespace audio {

#if CROSSFADE_AUDIO_LE
class LeStream;
#endif

constexpr int kFeedFrames = 240;  // one feeder chunk: 5 ms at 48 kHz

// What the earphones did with a chunk.
enum class SinkWrite : uint8_t {
  Ok,        // taken
  Full,      // their buffer is full: try again in a moment
  Inactive,  // no stream runs (unplugged, suspended, not started): nothing was taken
};

// The earphones as the feeder sees them: the UAC driver on the Picco, the
// pretend pair elsewhere.
class OutputSink {
 public:
  virtual ~OutputSink() = default;
  // Hands over `frames` of 16-bit stereo. Never waits.
  virtual SinkWrite write(const int16_t* stereo, uint32_t frames) = 0;
};

// One step of the feeder.
enum class FeedStep : uint8_t {
  Idle,      // not running (or faded out and holding)
  Dry,       // running, but the ring is empty
  Sent,      // one chunk reached the earphones
  Full,      // the chunk is kept for the next step
  Inactive,  // no stream to send to: the chunk is kept and not counted as played
};

enum class OutputState : uint8_t {
  Off,          // start() not called
  Unavailable,  // no USB host in this build
  Failed,       // the host stack did not start
  NoDevice,     // host running, no earphones
  Ready,        // an output is open
};

// Where sound goes: USB-C earphones or Bluetooth LE Audio earbuds.
enum class OutputRoute : uint8_t { Usb = 0, LeAudio = 1 };

struct OutputStatus {
  OutputRoute route = OutputRoute::Usb;
  OutputState state = OutputState::Off;
  char product[40] = {};   // "EarPods"
  uint32_t rates[6] = {};  // sample rates the earphones take
  uint8_t rateCount = 0;
  uint32_t streamRate = 0;  // 0: no stream
  bool volumeControl = false;
  bool unplugged = false;  // an output went away since the last clearUnplugged()
  uint32_t version = 0;    // bumps on every change
  // Earbuds route.
  uint8_t leLanes = 0;              // buds streaming: bit 0 left, bit 1 right
  bool leRadio = false;             // false: the link has no radio (the encoder test): nothing is heard
  int deviceVolume = -1;            // the earbuds' own volume in percent when they changed it (-1 unknown)
  uint32_t deviceVolumeSerial = 0;  // bumps when the earbuds set a volume the player did not ask for
  uint32_t leAutoStreams = 0;       // 4c: LeLinkStatus::autoStreams (streams the link brought up on its own time)
};

// Audio Check's view of the USB host: it describes every device itself and
// borrows the opened output to play its test sounds. All calls arrive on the
// USB control task.
struct UsbHooks {
  void (*onNewDevice)(uint8_t addr) = nullptr;
  void (*onDeviceGone)(void* deviceHandle) = nullptr;
  void (*onTurn)() = nullptr;               // every pass of the control task (~20 ms)
  void (*beforeOpen)(int iface) = nullptr;  // before the output is opened (Audio Check saves its report)
  void (*onOpened)(void* uacHandle, int espErr, int iface) = nullptr;
  void (*onClosed)() = nullptr;
};

class Output {
 public:
  static Output& get();

  // The current route's output on (once): the USB host (USB route; one way,
  // see above) or the earbuds' feeder and encoder (LeAudio route). False when
  // it cannot run here.
  bool start();
  bool started() const { return route_.load() == OutputRoute::LeAudio ? leStarted_.load() : started_.load(); }
  // The USB host whatever the route (Audio Check, which describes USB devices).
  bool startUsb();
  bool usbHostStarted() const { return started_.load(); }
  void status(OutputStatus& out) const;
  void clearUnplugged();
  bool hasOutput() const;

  // --- The engine (decode task) ---
  // The rate the stream should run at for a file of `fileRate` Hz.
  uint32_t rateFor(uint32_t fileRate) const;
  // Starts the stream at `rate` (restarting it when the rate changes), not yet
  // running. Blocks for the USB requests (up to ~1 s). False: no output.
  bool openStream(uint32_t rate);
  void closeStream();
  // Running: samples flow from the ring to the earphones, faded in over
  // `fadeMs`. False when there is no stream to run (no earphones, borrowed by
  // Audio Check, or they refused): nothing runs then, and nothing is consumed.
  // Stopping fades out over ~40 ms, waits until the earphones have played what
  // they were given (suspending throws the rest away) and then suspends;
  // fadeMs 0 stops at once. Blocks for up to ~0.4 s when stopping with a fade.
  bool setRunning(bool running, uint32_t fadeMs = 250);
  // How much sound the ring holds before a (re)start lets it flow. USB-C: 12000 bytes (62.5 ms at 48 kHz; the
  // earphones keep their own buffer). Earbuds (c.9.3): 500 ms, so a stall right after the start (the card busy, the
  // first screen redraw) does not run the earbuds' 60 ms FIFO dry.
  uint32_t startBytes() const;
  bool running() const { return running_.load(); }
  // Stops at once (no fade) and empties the ring: before a seek or a new file.
  void flushRing();
  RingBuffer& ring() { return ring_; }
  uint32_t ringCapacity() const { return ringCapacity_; }
  // Ring bytes the earphones have taken so far (wraps; compare by difference).
  uint32_t bytesPlayed() const { return bytesPlayed_.load(); }
  uint32_t underruns() const { return underruns_.load(); }
  uint32_t transferErrors() const { return transferErrors_.load(); }
  void countUnderrun() { underruns_.fetch_add(1); }
  void countTransferError() { transferErrors_.fetch_add(1); }

  // Earphone volume, 0..100 % of their range. Applied when a stream runs.
  void setVolume(int percent);
  int volume() const { return volume_.load(); }

  // --- Audio Check ---
  void setHooks(const UsbHooks* hooks);
  void* usbClient() const;     // usb_host_client_handle_t
  void* outputHandle() const;  // uac_host_device_handle_t of the open output, or nullptr
  // Stops the player's stream and hands the opened output over (nullptr when
  // there is none); giveBack() returns it. Control task only.
  void* borrowOutput();
  void giveBack();

  // Simulator: consume the ring in real time (called from the engine's pump).
  void simPump();

  // --- Route ---
  // True when this build has the route (Usb needs CROSSFADE_AUDIO_WIRED, LeAudio needs CROSSFADE_AUDIO_LE).
  static constexpr bool routeAvailable(const OutputRoute route) {
    return route == OutputRoute::Usb ? CROSSFADE_AUDIO_WIRED != 0 : CROSSFADE_AUDIO_LE != 0;
  }
  // Whether the earbuds are the output for a saved choice (0 wired, 1 earbuds): the choice where the build has
  // both routes, else the one it has.
  static constexpr bool earbudsFor(const uint8_t savedChoice) {
    return !routeAvailable(OutputRoute::Usb) || (savedChoice && routeAvailable(OutputRoute::LeAudio));
  }
  // Switches where sound goes (main task, with nothing playing: the player
  // pauses first). Leaving the earbuds disconnects them. A route this build
  // does not have is refused (the route stays as it is).
  void setRoute(OutputRoute route);
  OutputRoute route() const { return route_.load(); }
  // The earbuds route's codec rate, and the sound its FIFO still holds.
  uint32_t leRate() const;
  uint32_t leQueuedMs();
#if CROSSFADE_AUDIO_LE
  // The earbuds' link (the encoder test without a radio in this build). Set
  // before the route starts; tests put their own.
  void setLeLink(LeLink* link);
  LeLink* leLink() const;
  // The LC3 encoder the earbuds route uses (liblc3; tests may put a recorder).
  void setLeEncoder(LeFrameEncoder* encoder) { leEncoder_ = encoder; }
  // 5j: the encoder (its states and, on the device, its tasks) is held right now; leWatch() gives it back once the
  // link's radio is off.
  bool leEncoderHeld() const { return leEncoder_ != nullptr; }
  LeStream& leStream();
  // Follows the link (feeder side; also called by setRoute and openStream):
  // earbuds gone while present = unplugged, their own volume changes. Cheap
  // when nothing changed.
  void leWatch();
  // The earbuds' feeder and encoder steps: the device's two tasks, or the
  // simulator's pump. leFeedOnce follows the link, applies the volume and
  // moves one chunk into the FIFO; leEncodeOnce runs one encoder pass and the
  // 10 s statistics line.
  FeedStep leFeedOnce();
  int leEncodeOnce();
#endif  // CROSSFADE_AUDIO_LE

  // The feeder (the device's feeder task, simPump() elsewhere): moves one
  // chunk from the ring to `sink`. Sound counts as played only once the sink
  // took it; a chunk it would not take is kept and offered again.
  FeedStep feedStep(OutputSink& sink);

#if !CROSSFADE_AUDIO_USB
  // --- The pretend earphones (simulator and host tests) ---
  struct Sim {
    bool resumeFails = false;      // they refuse to run the stream
    bool stalled = false;          // they take nothing (their buffer never drains)
    uint32_t bufferFrames = 7200;  // 150 ms at 48 kHz, as the driver
    uint32_t queuedFrames = 0;     // taken, not yet played
    uint32_t playedFrames = 0;     // played out
    uint32_t cutBySuspend = 0;     // frames a suspend threw away (never heard)
    uint32_t cutByFlush = 0;       // frames a flush threw away (meant to be)
    int16_t lastPeak = 0;          // loudest sample of the last chunk taken
    bool streamOpen = false;
    bool suspended = true;
  };
  Sim& sim();
  // Earphones out / in again, as the USB control task reports it.
  void simUnplug();
  void simPlug();
  // Audio Check takes the output / gives it back.
  void simBorrow(bool borrowed);
  // Tests: pretend this much sound has played since boot.
  void simSetBytesPlayed(uint32_t bytes) { bytesPlayed_ = bytes; }
#endif

 private:
  Output() = default;
  bool allocRing();
  // Copies faded samples out of the ring (feeder side).
  uint32_t pullFaded(int16_t* stereo, uint32_t frames);
  void requestFade(bool up, uint32_t ms);
  // Fades out and waits for the earphones to play what they hold.
  void fadeOutAndDrain();
  void noteFlush() { flushSerial_.fetch_add(1); }
  // The earbuds route: what AudioOutput.cpp asks wherever the route matters.
  // AudioOutputLe.cpp with CROSSFADE_AUDIO_LE, else AudioOutputNoLe.cpp.
  bool leStart();
  bool leOpenStream(uint32_t rate);
  bool leSetRunning(bool running, uint32_t fadeMs);
  void leFlush();
  void leSimPump();  // simulator and tests: feeder and encoder in one go
#if CROSSFADE_AUDIO_LE
  void leApplyVolume();
  void leLogStats();
  void lePlatformStart();     // device: the feeder task
  void lePlatformEncoder();   // device: the encoder states and task, once the buds stream (c.9.2)
  void lePlatformEncoderRelease();  // device: both given back once the link's radio is off (4c)
  void leCpuLock(bool held);  // device: full CPU speed while the earbuds play
  bool leFeederBusy() const;
#endif

  std::atomic<OutputRoute> route_{OutputRoute::Usb};
  std::atomic<bool> leStarted_{false};
#if CROSSFADE_AUDIO_LE
  LeFrameEncoder* leEncoder_ = nullptr;
  std::atomic<bool> leWatchBusy_{false};
  uint32_t leVersionSeen_ = 0;
  bool leWatchedOnce_ = false;
  bool lePresent_ = false;                  // a bud was connected at the last watch
  uint8_t leLanesSeen_ = 0;                 // lanes streaming at the last watch
  uint8_t leBudsSet_ = 0;                   // buds whose volume was set at the last watch
  uint32_t leVolumeSeen_[le::kLanes] = {};  // their Volume State reports taken
  std::atomic<int> leVolumeApplied_{-1};    // percent last requested from the link
  std::atomic<int> leVolumeRequested_{-1};  // its VCS value
  std::atomic<int> leAdoptVcs_{-1};         // a bud's own new volume, to give the other bud as it is
  bool leDry_ = false;
  unsigned long leStatsAt_ = 0;
#endif

  std::atomic<bool> started_{false};
  std::atomic<bool> running_{false};
  std::atomic<int> volume_{20};
  std::atomic<uint32_t> bytesPlayed_{0};
  std::atomic<uint32_t> underruns_{0};
  std::atomic<uint32_t> transferErrors_{0};
  RingBuffer ring_;
  uint8_t* ringMem_ = nullptr;
  uint32_t ringCapacity_ = 0;
  // Fade (feeder side), Q15 gain stepping per frame.
  int32_t gain_ = 0;
  int32_t gainTarget_ = 0;
  int32_t gainStep_ = 0;
  std::atomic<uint32_t> fadeRequestMs_{0};
  std::atomic<bool> fadeRequestUp_{false};
  std::atomic<uint32_t> fadeRequestSerial_{0};
  uint32_t fadeSerialSeen_ = 0;
  std::atomic<bool> fadedOut_{false};  // the fade-out reached silence: the feeder holds
  // The chunk the earphones have not taken yet (feeder side).
  int16_t pending_[kFeedFrames * 2] = {};
  uint32_t pendingFrames_ = 0;
  std::atomic<uint32_t> flushSerial_{0};
  uint32_t flushSeen_ = 0;
};

}  // namespace audio
