#include "AudioConfig.h"

#if CROSSFADE_AUDIO && CROSSFADE_AUDIO_LE

#include "LeAudioStream.h"
#include "AudioEngine.h"

#include <cstring>

namespace audio {

namespace {
constexpr uint32_t kFrameBytes = 4;  // 16-bit stereo
constexpr uint32_t kBlockBytes = le::kFrameSamples * kFrameBytes;

// a - b for event numbers (wrap-safe).
inline int32_t evDiff(const uint32_t a, const uint32_t b) { return static_cast<int32_t>(a - b); }
}  // namespace

namespace {
std::atomic<bool> g_gapFixes{true};
}
void LeStream::setGapFixes(const bool on) { g_gapFixes.store(on); }
bool LeStream::gapFixes() { return g_gapFixes.load(); }

LeStream::~LeStream() { release(mem_); }

bool LeStream::init() {
  if (mem_) return true;
  constexpr uint32_t kFifoBytes = kFifoFrames * kFrameBytes;
  constexpr uint32_t kMonoBytes = le::kFrameSamples * 2;
  // c.9.4: one mono input and one frame per lane, so both lanes of a block can be encoded side by side (ENC SPLIT);
  // each frame buffer holds the largest size the link may ask for (LEA OCT).
  constexpr uint32_t kWorkBytes = kBlockBytes + le::kLanes * (kMonoBytes + le::kFrameOctetsMax);
  mem_ = static_cast<uint8_t*>(allocate(kFifoBytes + kWorkBytes));
  if (!mem_) return false;
  fifo_.init(mem_, kFifoBytes);
  memset(mem_ + kFifoBytes, 0, kWorkBytes);
  block_ = reinterpret_cast<int16_t*>(mem_ + kFifoBytes);
  for (int lane = 0; lane < le::kLanes; lane++) {
    mono_[lane] = reinterpret_cast<int16_t*>(mem_ + kFifoBytes + kBlockBytes + lane * kMonoBytes);
    lc3_[lane] = mem_ + kFifoBytes + kBlockBytes + le::kLanes * kMonoBytes + lane * le::kFrameOctetsMax;
  }
  SpinLock::Guard guard(statsLock_);
  stats_ = Stats{};
  stats_.fifoMinFrames = kNone;
  return true;
}

uint8_t LeStream::lanes() const {
  LeLink* link = link_.load();
  if (!link) return 0;
  uint8_t mask = 0;
  for (int i = 0; i < le::kLanes; i++) {
    if (link->lane(i).streaming) mask |= static_cast<uint8_t>(1u << i);
  }
  return mask;
}

SinkWrite LeStream::write(const int16_t* stereo, const uint32_t frames) {
  if (!mem_ || lanes() == 0) return SinkWrite::Inactive;
  if (flushPending()) return SinkWrite::Full;  // the encoder has not dropped the old sound yet
  const uint32_t bytes = frames * kFrameBytes;
  if (fifo_.space() < bytes) return SinkWrite::Full;
  fifo_.write(stereo, bytes);
  return SinkWrite::Ok;
}

void LeStream::requestFlush() { flushReq_.fetch_add(1); }

void LeStream::setBalance(const int balance) { balance_.store(balance < -100 ? -100 : balance > 100 ? 100 : balance); }

uint32_t LeStream::queuedMs() const {
  LeLink* link = link_.load();
  const uint32_t fifoMs = fifoFrames() * 1000 / le::kRate;
  return fifoMs + (link ? link->framesQueued() * le::kFrameMs : 0);
}

void LeStream::takeStats(Stats& out) {
  SpinLock::Guard guard(statsLock_);
  out = stats_;
  stats_ = Stats{};
  stats_.fifoMinFrames = kNone;
}

LeStream::Take LeStream::takeBlock(const bool due) {
  const uint32_t avail = fifo_.available();
  if (avail >= kBlockBytes) {
    fifo_.read(block_, kBlockBytes);
    return Take::Whole;
  }
  if (avail == 0 || !due) return Take::None;
  // Due now and only part of a block: the rest is silence (the faded tail of a pause or the last words of a file,
  // which would otherwise wait in the FIFO until the next play).
  fifo_.read(block_, avail);
  memset(reinterpret_cast<uint8_t*>(block_) + avail, 0, kBlockBytes - avail);
  return Take::Padded;
}

void LeStream::encodeBlock(LeFrameEncoder& enc, const uint32_t event, const uint8_t active) {
  LeLink* link = link_.load();
  const bool stereo = (active & 0x3) == 0x3;
  const int bal = balance_.load();
  // c.9.4: the frame size the link carries (LEA OCT on the Picco), at most what lc3_ holds
  int octets = link ? link->frameOctets() : le::kFrameOctets;
  if (octets <= 0 || octets > le::kFrameOctetsMax) octets = le::kFrameOctets;
  uint32_t made[le::kLanes] = {};
  uint32_t fails = 0;
  for (int lane = 0; lane < le::kLanes; lane++) {
    if (!(active & (1u << lane))) continue;
    int16_t* const mono = mono_[lane];
    if (stereo) {
      // The channel of the bud on this lane (the left slot may hold the right bud when it connected first).
      const int ch = channel_[lane];
      // Balance: the side away from it is turned down linearly (Q15); centre copies.
      const int32_t gain =
          ch == 0 ? (bal > 0 ? (100 - bal) * 32768 / 100 : 32768) : (bal < 0 ? (100 + bal) * 32768 / 100 : 32768);
      if (gain == 32768) {
        for (int i = 0; i < le::kFrameSamples; i++) mono[i] = block_[2 * i + ch];
      } else {
        for (int i = 0; i < le::kFrameSamples; i++) {
          mono[i] = static_cast<int16_t>((static_cast<int32_t>(block_[2 * i + ch]) * gain) >> 15);
        }
      }
    } else {
      for (int i = 0; i < le::kFrameSamples; i++) {
        mono[i] = static_cast<int16_t>((static_cast<int32_t>(block_[2 * i]) + block_[2 * i + 1]) / 2);
      }
    }
  }
  // Build 6: a lane whose device has no volume control of its own is turned down here (Q15). No device with a Volume
  // Control Service comes through this (its gain is 32768 and the samples above are untouched).
  for (int lane = 0; lane < le::kLanes; lane++) {
    if (!(active & (1u << lane)) || softGain_[lane] == 32768) continue;
    int16_t* const mono = mono_[lane];
    const int32_t g = softGain_[lane];
    for (int i = 0; i < le::kFrameSamples; i++) mono[i] = static_cast<int16_t>((static_cast<int32_t>(mono[i]) * g) >> 15);
  }
  // c.9.4: an encoder with a second core takes both lanes of a stereo block in one call and runs them side by side
  // (ENC SPLIT). Otherwise each lane is encoded and handed over in turn, as in c.9.3 (ENC ONE).
  if (stereo && enc.pairsInParallel()) {
    bool ok[le::kLanes] = {};
    enc.encodePair(mono_[0], lc3_[0], ok[0], mono_[1], lc3_[1], ok[1], octets);
    for (int lane = 0; lane < le::kLanes; lane++) {
      if (ok[lane]) {
        if (link) link->putFrame(lane, event, lc3_[lane]);
        made[lane]++;
      } else {
        fails++;
      }
    }
  } else {
    for (int lane = 0; lane < le::kLanes; lane++) {
      if (!(active & (1u << lane))) continue;
      if (enc.encodeOctets(lane, mono_[lane], lc3_[lane], octets)) {
        if (link) link->putFrame(lane, event, lc3_[lane]);
        made[lane]++;
      } else {
        fails++;
      }
    }
  }
  SpinLock::Guard guard(statsLock_);
  for (int lane = 0; lane < le::kLanes; lane++) stats_.frames[lane] += made[lane];
  stats_.encodeFails += fails;
  if (stereo) {
    stats_.stereoBlocks++;
  } else {
    stats_.monoBlocks++;
  }
}

int LeStream::encodePass(LeFrameEncoder& enc, const bool playing) {
  LeLink* link = link_.load();
  // A flush first, whatever else: this side reads the FIFO, so only this side may empty it.
  const uint32_t req = flushReq_.load();
  if (req != flushDone_.load()) {
    if (mem_) fifo_.skip(fifo_.available());
    if (link) link->dropUnsent();
    next_ = kNone;
    {
      SpinLock::Guard guard(statsLock_);
      stats_.flushes++;
    }
    flushDone_.store(req);
  }
  if (!mem_ || !link) return 0;
  uint32_t now = 0;
  if (!link->clock(now)) {
    next_ = kNone;
    return 0;
  }
  LeLaneView view[le::kLanes];
  uint8_t mask = 0;
  for (int i = 0; i < le::kLanes; i++) {
    view[i] = link->lane(i);
    if (view[i].streaming) mask |= static_cast<uint8_t>(1u << i);
    channel_[i] = static_cast<int8_t>(view[i].channel == 0 || view[i].channel == 1 ? view[i].channel : i);
    // Build 6: the lane's software volume (a device without a volume control of its own); 32768 for every other
    softGain_[i] = view[i].gainQ15 < 0 ? 0 : view[i].gainQ15 > 32768 ? 32768 : view[i].gainQ15;
  }
  // Two lanes on the same channel (ranks not read): fall back to the lanes' own.
  if (channel_[0] == channel_[1]) {
    channel_[0] = 0;
    channel_[1] = 1;
  }
  if (!mask) {
    next_ = kNone;
    return 0;
  }
  // c.9.4: a start or resume begins a new schedule kLead events ahead. Carrying on from where the paused pass was
  // (the event due now) took the first block before the feeder had refilled the FIFO: dry / padded on every resume.
  if (playing && !wasPlaying_ && gapFixes()) next_ = kNone;
  wasPlaying_ = playing;
  // c.9.3: the FIFO's low point counts from when it first filled after a start or resume (it starts empty).
  if (playing) {
    const uint32_t level = fifoFrames();
    if (!filled_ && level >= kFifoFrames / 2) filled_ = true;
    if (filled_) {
      SpinLock::Guard guard(statsLock_);
      if (level < stats_.fifoMinFrames) stats_.fifoMinFrames = level;
    }
  } else {
    filled_ = false;
  }
  // Where to go on: a start begins kLead events ahead (or at the first event every streaming lane can take);
  // having fallen behind (a stalled core), skip to the events that can still go on air.
  const uint32_t earliest = now + kLead;
  if (next_ == kNone) {
    uint32_t first = kNone;
    for (int i = 0; i < le::kLanes; i++) {
      if ((mask & (1u << i)) && (first == kNone || evDiff(view[i].firstEvent, first) < 0)) first = view[i].firstEvent;
    }
    next_ = evDiff(first, earliest) > 0 ? first : earliest;
  } else if (evDiff(next_, now + 1) < 0) {
    const uint32_t skipped = static_cast<uint32_t>(evDiff(now + 1, next_));
    next_ = now + 1;
    {
      SpinLock::Guard guard(statsLock_);
      stats_.lateSkips += skipped;
    }
    if (skipped) noteStrain();  // 7a-20: the covers hold back (AudioEngine.h)
  }
  int done = 0;
  for (int n = 0; n < kMaxPerPass && evDiff(next_, now + kAhead) <= 0; n++) {
    uint8_t active = 0;
    for (int i = 0; i < le::kLanes; i++) {
      if ((mask & (1u << i)) && evDiff(next_, view[i].firstEvent) >= 0) active |= static_cast<uint8_t>(1u << i);
    }
    if (!active) {  // no lane takes this event yet: leave the sound for the next one
      next_++;
      continue;
    }
    const bool due = evDiff(next_, now + 1) <= 0;
    const Take got = takeBlock(due);
    if (got == Take::None) {
      if (!due) break;  // wait for sound; there is time
      // Nothing at all and the event is about to go on air: it goes without a frame (the bud conceals).
      if (playing) {
        SpinLock::Guard guard(statsLock_);
        stats_.dry++;
      }
      next_++;
      continue;
    }
    if (got == Take::Padded && (playing || !gapFixes())) {  // c.9.4: the faded tail of a pause or a file's end
      SpinLock::Guard guard(statsLock_);
      stats_.padded++;
    }
    encodeBlock(enc, next_, active);
    next_++;
    done++;
  }
  return done;
}

}  // namespace audio

#endif  // CROSSFADE_AUDIO && CROSSFADE_AUDIO_LE
