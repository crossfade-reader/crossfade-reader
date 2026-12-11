#pragma once

#include <cstdint>

// Bluetooth LE Audio earbuds as the audio engine sees them (build c.9, Build C of the Picco radio project).
//
// The engine side (Output's LeAudio route, LeStream: PCM in, 10 ms LC3 frames out) talks to the earbuds only
// through LeLink. What sits behind it decides how the buds are found, connected, paired and secured; the engine
// does not know or care. Two implementations exist so far:
//   * LeNullLink (LeNullLink.h): no radio. It keeps the 10 ms clock and takes frames, so the engine, the encoder
//     and the screens run exactly as with earbuds, silently. The host tests drive it as a slow, absent, lossy or
//     dropped link; on the Picco it is the "encoder test" that measures the CPU budget without the radio.
//   * the radio link (src/leaudio/manager.cpp): the Picco's controller, ASCS / VCS, one CIS per bud in one CIG.
//
// Lanes: lane 0 is the left bud (CSIS Set Member Rank 1, Sink Audio Location Front Left), lane 1 the right bud
// (rank 2, Front Right). With both streaming, lane 0 gets the left channel and lane 1 the right; with one, that bud
// gets the stereo downmix (L+R)/2.
//
// Frames are numbered by CIG event: the CIG runs one event every 10 ms, the same for both buds, and both buds play
// the frame of one CIG event at the same moment (the CIG sync point plus the presentation delay). The link maps a
// CIG event to each CIS's own payload number.
//
// Threads: control calls (connect, disconnect, startStream, stopStream, requestVolume, status) come from the main
// task and never block: the link's own task does the procedures and status() shows how far it got. The frame path
// (clock, lane, putFrame, dropUnsent) is called by the encoder task; framesQueued() by any task.
namespace audio {

namespace le {

constexpr int kLanes = 2;
constexpr int kLaneLeft = 0;
constexpr int kLaneRight = 1;
constexpr uint32_t kRate = 48000;   // the codec configuration both buds accepted (Build B, E4)
constexpr int kFrameSamples = 480;  // 10 ms at 48 kHz, one frame per CIG event
constexpr int kFrameOctets = 100;   // LC3 octets per frame (the default; LEA OCT on the Picco picks 120 or 155)
constexpr int kFrameOctetsMax = 155;  // c.9.4: the largest frame a link may ask for (LeLink::frameOctets)
constexpr int kMicOctets = 4;       // an encrypted CIS adds a 4-octet MIC to every non-empty payload
constexpr int kPayloadMaxOctets = kFrameOctets + kMicOctets;  // what timing and buffers are sized for
constexpr uint32_t kFrameMs = 10;

// Volume. The buds' own control (VCS Volume State) runs 0..255; the player works in percent.
// No frame may reach a bud before its volume has been set low on that connection (the buds often come up at
// 255/255 or 208/255): the link writes at most kFirstVolumeMax first, then the player's volume (c.9.7: the Settings
// starting volume at a start, as on USB; no cap of its own). 40/255 with a -20 dBFS tone was quiet but audible in
// the ear (Build B).
constexpr uint8_t kFirstVolumeMax = 40;

inline uint8_t vcsFromPercent(const int percent) {
  const int p = percent < 0 ? 0 : percent > 100 ? 100 : percent;
  return static_cast<uint8_t>((p * 255 + 50) / 100);
}
inline int percentFromVcs(const uint8_t vcs) { return (vcs * 100 + 127) / 255; }

}  // namespace le

// How a bud's link is protected. A CIS on an encrypted ACL must itself be encrypted (AES-CCM with the ACL's session
// key and IV, a 4-octet MIC on every non-empty payload); the link reports which one runs.
enum class LeSecurity : uint8_t {
  None,       // unencrypted ACL and CIS
  Encrypted,  // encrypted ACL (paired); the CIS is encrypted with keys taken from it
};

enum class LeBudState : uint8_t {
  Absent,       // not connected and not being looked for
  Searching,    // scanning for it
  Connecting,   // connection being made
  Securing,     // pairing / starting encryption
  Configuring,  // volume first, then the codec and QoS configuration
  Connected,    // configured, no stream
  Starting,     // stream being started (Enable, CIS)
  Streaming,    // its ASE is Streaming and its volume was set on this connection: frames sent to it are heard
  Stopping,
  Failed,  // the last attempt failed (detail says why); the link stays where it was before
};

struct LeBudStatus {
  LeBudState state = LeBudState::Absent;
  LeSecurity security = LeSecurity::None;
  bool volumeSet = false;      // VCS volume written on this connection
  int volume = -1;             // 0..255 as the bud last reported it, -1 unknown
  uint32_t volumeChanges = 0;  // bumps on every Volume State report, the bud's own gestures included
  bool volumeByBud = false;    // the last report was the bud's own change (a gesture), not the echo of a write
  int8_t rssi = 0;             // dBm, 0 unknown
  int8_t rank = 0;             // which bud this lane reached: CSIS Set Member Rank, 0 unknown
  // Build 6: which side it is, from its own Sink Audio Locations (1 left, 2 right, 0 none or not known). The rank
  // says left / right only for sets that happen to number them so.
  int8_t side = 0;
  char detail[48] = {};        // the current step or the reason of a failure, for the screen and the log
  // 6q (round 13): Failed because the search for it ended without ever seeing it (in its case, switched off, out of
  // range), not because something went wrong after it was seen. Set by the link next to its "not found" step.
  bool notSeen = false;
};

// 4c: looking for earbuds that dropped off on their own (the link does it by itself, for a limited time).
enum class LeReconnect : uint8_t {
  None,
  Looking,  // looking for them, or waiting for the next try
  GaveUp,   // stopped at its limit: Connect (or a play) asks again
};

// Build 6: why the chosen device cannot be used, for a few words on the screen (the full reason is in the log).
enum class LeRefusal : uint8_t {
  None,
  NoLc3,        // it offers no LC3 sink
  No48k,        // it does not take 48 kHz
  No10ms,       // it does not take 10 ms frames
  FrameSize,    // it does not take a frame size the reader sends
  Passkey,      // it wants a passkey (the reader pairs with Just Works only)
  NotPairable,  // it does not accept pairing now
};

struct LeLinkStatus {
  bool available = false;  // this build has a link and it passed its self-checks
  bool radio = false;      // false: a stand-in without a radio (the encoder test); nothing is heard
  char name[32] = {};      // the remembered device ("Zen Air Plus", "Encoder test (no radio)"); "" when none is
  bool saved = false;      // a device is remembered: it has connected before and has not been forgotten
  char why[48] = {};       // why it is not available
  char startRefused[48] = {};  // 4b: why the last play was not started although the earbuds are connected ("": it was)
  LeBudStatus bud[le::kLanes];
  bool single = false;       // c.9.6: a chosen single device (speaker, one earbud on its own): no side to name
  bool discovering = false;  // c.9.6: looking for LE Audio devices for the list
  LeRefusal refusal = LeRefusal::None;  // Build 6: the last attempt found the device unusable
  bool softVolume = false;   // Build 6: the device has no volume control of its own: the link scales the sound
  // 4c, for the screens (the words are theirs; `why` and the buds' `detail` stay for the log):
  bool wifi = false;         // off because Wi-Fi is on: not available until Wi-Fi has stopped
  bool wifiStopped = false;  // Wi-Fi shut the link down, and the earbuds have not been asked for since
  bool lowMemory = false;    // `why` or `startRefused` is about too little memory
  bool stuck = false;        // the link's task has stopped answering
  LeReconnect reconnect = LeReconnect::None;
  // Streams the link brought up on its own time: after a play that found no earbuds connected, and after a
  // reconnect. A player that was left waiting goes on when this moves (AudioPlayer.cpp).
  uint32_t autoStreams = 0;
  // 4c.2: the link is still bringing the earbuds up for a play (the second one takes about 10 s after the first):
  // sound waits for it, so both start together. It ends by itself (autoStreams moves) when the second earbud
  // streams, could not be had, or took too long.
  bool joining = false;
  uint32_t version = 0;      // bumps on any change of the above
};

// c.9.6 (L6): an LE Audio device nearby, for the list in Settings > Audio.
struct LeDevice {
  char name[32] = {};
  bool pair = false;    // two members of a coordinated set (earbuds)
  bool chosen = false;  // the chosen device (the one Connect connects)
  bool saved = false;   // Build 6: remembered (paired before); several can be
  bool nearby = false;  // Build 6: heard by the last search
};

inline bool leStreaming(const LeBudStatus& b) { return b.state == LeBudState::Streaming && b.volumeSet; }

// One lane, as the encoder needs it.
struct LeLaneView {
  bool streaming = false;   // frames for this lane are sent, and heard (leStreaming)
  uint32_t firstEvent = 0;  // the earliest CIG event whose frame can still go on air for this lane
  int8_t channel = -1;      // which channel this lane's bud plays with two buds: 0 left, 1 right (-1: the lane's own)
  // Build 6: a gain on this lane's sound before it is encoded (Q15, 32768 = none): the volume of a device that has
  // no volume control of its own.
  int32_t gainQ15 = 32768;
};

class LeLink {
 public:
  virtual ~LeLink() = default;

  // --- Control (main task, never blocks) ---
  virtual void connect() = 0;      // find the buds, connect, secure and configure them (Connected)
  virtual void disconnect() = 0;   // stop the stream and drop the connections
  virtual void startStream() = 0;  // every Connected bud to Streaming; nothing if already
  virtual void stopStream() = 0;   // back to Connected (ASE disabled, CIS terminated); the connections stay
  virtual void requestVolume(uint8_t vcs) = 0;  // VCS Set Absolute Volume on every bud, applied by the link's task
  virtual void status(LeLinkStatus& out) const = 0;
  // Forget the earbuds: disconnect and delete what the link keeps about them (pairing keys, addresses).
  virtual void forget() { disconnect(); }
  // c.9.6 (L6): look for LE Audio devices nearby (the list fills over a few seconds), read the list, and choose one
  // (remembered; it is connected at once and later without the list). Links without a radio list nothing.
  // Build 6: the list is the remembered devices (several; the chosen one first) and then those heard nearby;
  // forget() forgets the chosen one only.
  virtual void discover() {}
  virtual int devices(LeDevice* out, int max) const {
    (void)out;
    (void)max;
    return 0;
  }
  virtual void choose(int index) { (void)index; }

  // --- Frame path (encoder task) ---
  // The CIG event the link is scheduling now. False while no CIG runs.
  virtual bool clock(uint32_t& eventNow) const = 0;
  virtual LeLaneView lane(int lane) const = 0;
  // The LC3 frame (le::kFrameOctets) for one CIG event of one lane. A frame for an event that has already gone
  // on air is ignored. A frame missing when its event goes on air is sent as a zero-length SDU (the bud conceals).
  virtual void putFrame(int lane, uint32_t event, const uint8_t* lc3) = 0;
  // c.9.4: LC3 octets per frame the link carries now (kFrameOctets unless the radio was set to another size). Only
  // changes while no lane streams.
  virtual int frameOctets() const { return le::kFrameOctets; }
  // 4b: a point in the earbuds' life the engine knows about ("Stream running"): a link with a radio writes its
  // [MEM] line for it (internal RAM free, the lowest since its previous [MEM] line, largest block).
  virtual void memMark(const char* phase) { (void)phase; }
  // 4c: false once the link has switched its radio off (Disconnect, the wired output, sleep, Wi-Fi): nothing can
  // stream until it is asked for again, and the output gives the LC3 encoders and their task back meanwhile.
  virtual bool radioUp() const { return true; }
  // Withdraws every frame not yet on air (a seek or a flush: what was queued must not be heard).
  virtual void dropUnsent() = 0;

  // Frames handed over and not yet on air, on the lane holding most (any task). Part of what has "played"
  // but is not heard yet: a pause waits for it.
  virtual uint32_t framesQueued() const = 0;
};

// The LC3 encoder per lane (liblc3 on the device and in the simulator, a recorder in tests).
// The link the output uses when none was set (AudioOutputLe.cpp: the null link; the Picco's radio overrides it).
LeLink* defaultLeLink();

class LeFrameEncoder {
 public:
  virtual ~LeFrameEncoder() = default;
  // pcm: le::kFrameSamples mono samples; out: le::kFrameOctets. False: no frame.
  virtual bool encode(int lane, const int16_t* pcm, uint8_t* out) = 0;
  // c.9.4: the same for a frame of `octets` (up to le::kFrameOctetsMax). Encoders that only make 100 keep this default.
  virtual bool encodeOctets(int lane, const int16_t* pcm, uint8_t* out, int octets) {
    return octets == le::kFrameOctets && encode(lane, pcm, out);
  }
  // c.9.4: both lanes of one stereo block, frames of `octets`. An encoder with a second core runs lane 1 there while
  // lane 0 runs here (LEA ENC SPLIT); this default runs them in turn. The stream calls it only when pairsInParallel()
  // says so.
  virtual bool pairsInParallel() const { return false; }
  virtual void encodePair(const int16_t* pcm0, uint8_t* out0, bool& ok0, const int16_t* pcm1, uint8_t* out1,
                          bool& ok1, int octets) {
    ok0 = encodeOctets(0, pcm0, out0, octets);
    ok1 = encodeOctets(1, pcm1, out1, octets);
  }
};

}  // namespace audio
