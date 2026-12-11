#include "AudioConfig.h"

#if CROSSFADE_AUDIO && CROSSFADE_AUDIO_LE

#include "LeNullLink.h"

#include <Arduino.h>

#include <cstring>

namespace audio {

namespace {
inline int32_t evDiff(const uint32_t a, const uint32_t b) { return static_cast<int32_t>(a - b); }

void copyText(char* dst, const size_t cap, const char* src) {
  strncpy(dst, src ? src : "", cap - 1);
  dst[cap - 1] = '\0';
}
}  // namespace

LeLinkStatus LeNullLink::initialStatus() {
  LeLinkStatus s;
  s.available = true;
  s.radio = false;
  copyText(s.name, sizeof(s.name), "Encoder test (no radio)");
  s.saved = true;
  return s;
}

void LeNullLink::setAvailable(const bool available, const char* why) {
  SpinLock::Guard guard(lock_);
  status_.available = available;
  copyText(status_.why, sizeof(status_.why), why);
  bump();
}

void LeNullLink::setName(const char* name) {
  SpinLock::Guard guard(lock_);
  copyText(status_.name, sizeof(status_.name), name);
  bump();
}

void LeNullLink::setLanes(const int lanes) { lanes_ = lanes < 1 ? 1 : lanes > le::kLanes ? le::kLanes : lanes; }
void LeNullLink::setConnectDelayMs(const uint32_t ms) { connectDelayMs_ = ms; }
void LeNullLink::setStartDelayMs(const uint32_t ms) { startDelayMs_ = ms; }
void LeNullLink::setClockPpm(const int32_t ppm) { ppm_ = ppm; }
void LeNullLink::setLossPermille(const uint32_t permille) { lossPermille_ = permille > 1000 ? 1000 : permille; }
void LeNullLink::setSecurity(const LeSecurity security) { security_ = security; }

void LeNullLink::setBuds(const LeBudState state, const char* detail) const {
  for (int i = 0; i < le::kLanes; i++) {
    LeBudStatus& b = status_.bud[i];
    b.state = i < lanes_ ? state : LeBudState::Absent;
    b.notSeen = false;
    copyText(b.detail, sizeof(b.detail), i < lanes_ ? detail : "");
    if (state == LeBudState::Absent || state == LeBudState::Searching || state == LeBudState::Failed) {
      b.volumeSet = false;
      b.security = LeSecurity::None;
      firstDone_[i] = false;  // a new connection's first write is checked again
    }
  }
  bump();
}

void LeNullLink::writeVolume(const int lane, const uint8_t vcs) const {
  if (!firstDone_[lane]) {
    first_[lane] = vcs;
    firstDone_[lane] = true;
  }
  written_[lane] = vcs;
  writes_[lane]++;
  status_.bud[lane].volume = vcs;
  status_.bud[lane].volumeChanges++;
  status_.bud[lane].volumeByBud = false;
  bump();
}

uint32_t LeNullLink::nowLocked() const {
  const uint64_t elapsed = static_cast<uint64_t>(millis() - clockT0_);
  const uint64_t scaled = elapsed * static_cast<uint64_t>(1000000 + ppm_) / 1000000ULL;
  return static_cast<uint32_t>(scaled / le::kFrameMs);
}

void LeNullLink::update() const {
  const unsigned long now = millis();
  if (status_.discovering && now - discoverAt_ >= discoverDelayMs_) {
    status_.discovering = false;
    heard_ = true;
    bump();
  }
  if (step_ == Step::Connecting && now - stepAt_ >= connectDelayMs_) {
    step_ = Step::Connected;
    for (int i = 0; i < lanes_; i++) {
      LeBudStatus& b = status_.bud[i];
      b.state = LeBudState::Connected;
      b.security = security_;
      copyText(b.detail, sizeof(b.detail), "connected");
      // Volume first, and low: no frame before it, whatever was asked.
      writeVolume(i, wantVolume_ < le::kFirstVolumeMax ? wantVolume_ : le::kFirstVolumeMax);
      b.volumeSet = true;
    }
    volumePending_ = false;
    bump();
    if (autoStart_) {  // 4c: straight on to the stream
      step_ = Step::Starting;
      stepAt_ = now;
    }
  }
  if (step_ == Step::Starting && now - stepAt_ >= startDelayMs_) {
    step_ = Step::Streaming;
    clockT0_ = now;
    consumed_ = 0;
    for (auto& lane : slots_) {
      for (auto& s : lane) s.full = false;
    }
    for (int i = 0; i < lanes_; i++) {
      status_.bud[i].state = LeBudState::Streaming;
      copyText(status_.bud[i].detail, sizeof(status_.bud[i].detail), "streaming");
    }
    if (autoStart_) {
      autoStart_ = false;
      status_.autoStreams++;
    }
    bump();
  }
  if (step_ != Step::Streaming) return;
  // Play out every event up to now: a frame there is heard (or lost on air), none is an empty event.
  const uint32_t ev = nowLocked();
  const int32_t gap = evDiff(ev, consumed_);
  if (gap <= 0) return;
  if (gap > 64) {  // nobody looked for a while: account in bulk (keeps the time under the lock short)
    for (int i = 0; i < lanes_; i++) counters_.empty[i] += static_cast<uint32_t>(gap);
    for (auto& lane : slots_) {
      for (auto& s : lane) s.full = false;
    }
    consumed_ = ev;
    return;
  }
  for (uint32_t e = consumed_ + 1; evDiff(e, ev) <= 0; e++) {
    for (int i = 0; i < lanes_; i++) {
      if (status_.bud[i].state != LeBudState::Streaming) continue;
      Slot& s = slots_[i][e % kSlots];
      if (s.full && s.event == e) {
        s.full = false;
        lossAcc_ += lossPermille_;
        if (lossAcc_ >= 1000) {
          lossAcc_ -= 1000;
          counters_.lost[i]++;
        } else {
          counters_.heard[i]++;
        }
      } else {
        counters_.empty[i]++;
      }
    }
  }
  consumed_ = ev;
}

void LeNullLink::connect() {
  SpinLock::Guard guard(lock_);
  update();
  if (!status_.available) {
    setBuds(LeBudState::Failed, status_.why[0] ? status_.why : "no earbuds link in this build");
    return;
  }
  if (step_ != Step::Idle) return;
  step_ = Step::Connecting;
  stepAt_ = millis();
  setBuds(LeBudState::Searching, "looking for the earbuds");
}

void LeNullLink::disconnect() {
  SpinLock::Guard guard(lock_);
  step_ = Step::Idle;
  autoStart_ = false;
  for (auto& lane : slots_) {
    for (auto& s : lane) s.full = false;
  }
  setBuds(LeBudState::Absent, "disconnected");
}

void LeNullLink::drop() {
  SpinLock::Guard guard(lock_);
  step_ = Step::Idle;
  autoStart_ = false;
  for (auto& lane : slots_) {
    for (auto& s : lane) s.full = false;
  }
  setBuds(LeBudState::Absent, "link lost");
}

void LeNullLink::comeBack() {
  SpinLock::Guard guard(lock_);
  if (step_ != Step::Idle) return;
  autoStart_ = true;
  step_ = Step::Connecting;
  stepAt_ = millis();
  setBuds(LeBudState::Searching, "looking for them again");
}

void LeNullLink::startStream() {
  SpinLock::Guard guard(lock_);
  update();
  if (step_ == Step::Idle && playConnects_ && status_.available) {
    autoStart_ = true;
    step_ = Step::Connecting;
    stepAt_ = millis();
    setBuds(LeBudState::Searching, "looking for the earbuds");
    return;
  }
  if (step_ != Step::Connected) return;
  step_ = Step::Starting;
  stepAt_ = millis();
  for (int i = 0; i < lanes_; i++) {
    status_.bud[i].state = LeBudState::Starting;
    copyText(status_.bud[i].detail, sizeof(status_.bud[i].detail), "starting the stream");
  }
  bump();
}

void LeNullLink::stopStream() {
  SpinLock::Guard guard(lock_);
  update();
  if (step_ != Step::Streaming && step_ != Step::Starting) return;
  step_ = Step::Connected;
  for (auto& lane : slots_) {
    for (auto& s : lane) s.full = false;
  }
  for (int i = 0; i < lanes_; i++) {
    status_.bud[i].state = LeBudState::Connected;
    copyText(status_.bud[i].detail, sizeof(status_.bud[i].detail), "stream stopped");
  }
  bump();
}

void LeNullLink::requestVolume(const uint8_t vcs) {
  SpinLock::Guard guard(lock_);
  update();
  wantVolume_ = vcs;
  if (step_ == Step::Idle || step_ == Step::Connecting) {
    volumePending_ = true;  // used (and capped) when the connection is made
    return;
  }
  for (int i = 0; i < lanes_; i++) {
    if (written_[i] != vcs || !status_.bud[i].volumeSet) writeVolume(i, vcs);
  }
}

// --- Build 6: the device list ---
void LeNullLink::setLaneGain(const int lane, const int32_t q15) {
  if (lane >= 0 && lane < le::kLanes) gain_[lane] = q15;
}

void LeNullLink::setDevices(const LeDevice* devices, const int n) {
  SpinLock::Guard guard(lock_);
  ndevices_ = n < kMaxDevices ? n : kMaxDevices;
  for (int i = 0; i < ndevices_; i++) devices_[i] = devices[i];
  heard_ = false;
  bump();
}

void LeNullLink::setRefusal(const LeRefusal r) {
  SpinLock::Guard guard(lock_);
  status_.refusal = r;
  if (r != LeRefusal::None) {  // the attempt that found it out has failed
    step_ = Step::Idle;
    setBuds(LeBudState::Failed, "not supported");
  }
  bump();
}

void LeNullLink::showStates(const LeBudState left, const LeBudState right, const LeReconnect reconnect,
                            const char* why, const char* failDetail) {
  SpinLock::Guard guard(lock_);
  step_ = Step::Idle;
  const LeBudState states[2] = {left, right};
  for (int i = 0; i < le::kLanes; i++) {
    LeBudStatus& b = status_.bud[i];
    b.state = i < 2 ? states[i] : LeBudState::Absent;
    b.side = static_cast<int8_t>(i == 0 ? 1 : 2);  // 1 left, 2 right (the buds' own Sink Audio Locations)
    copyText(b.detail, sizeof(b.detail), b.state == LeBudState::Failed && failDetail ? failDetail : "");
    // As the radio link does: its scan that never saw the bud says "not found" and sets notSeen.
    b.notSeen = b.state == LeBudState::Failed && failDetail && strncmp(failDetail, "not found", 9) == 0;
  }
  status_.reconnect = reconnect;
  copyText(status_.why, sizeof(status_.why), why ? why : "");
  bump();
}

void LeNullLink::setSaved(const bool saved) {
  SpinLock::Guard guard(lock_);
  status_.saved = saved;
  if (!saved) status_.name[0] = '\0';
  bump();
}

void LeNullLink::setSingle(const bool single) {
  SpinLock::Guard guard(lock_);
  status_.single = single;
  bump();
}

void LeNullLink::discover() {
  SpinLock::Guard guard(lock_);
  status_.discovering = true;
  heard_ = false;
  discoverAt_ = millis();
  bump();
}

int LeNullLink::devices(LeDevice* out, const int max) const {
  SpinLock::Guard guard(lock_);
  update();
  int n = 0;
  // remembered ones first (the chosen one on top), then the others once the search has heard them
  for (int pass = 0; pass < 3; pass++) {
    for (int i = 0; i < ndevices_ && n < max; i++) {
      const LeDevice& d = devices_[i];
      const int rank = d.chosen ? 0 : d.saved ? 1 : 2;
      if (rank != pass || (pass == 2 && !heard_)) continue;
      out[n] = d;
      out[n].nearby = d.nearby && heard_;
      n++;
    }
  }
  return n;
}

void LeNullLink::choose(const int index) {
  {
    SpinLock::Guard guard(lock_);
    LeDevice list[kMaxDevices];
    int map[kMaxDevices];
    int n = 0;
    for (int pass = 0; pass < 3; pass++) {
      for (int i = 0; i < ndevices_; i++) {
        const int rank = devices_[i].chosen ? 0 : devices_[i].saved ? 1 : 2;
        if (rank != pass || (pass == 2 && !heard_)) continue;
        map[n] = i;
        list[n++] = devices_[i];
      }
    }
    if (index < 0 || index >= n) return;
    for (int i = 0; i < ndevices_; i++) devices_[i].chosen = false;
    LeDevice& d = devices_[map[index]];
    d.chosen = true;
    d.saved = true;
    copyText(status_.name, sizeof(status_.name), d.name);
    status_.saved = true;
    status_.single = !d.pair;
    status_.refusal = LeRefusal::None;
    bump();
  }
  disconnect();
  connect();
}

void LeNullLink::forget() {
  disconnect();
  SpinLock::Guard guard(lock_);
  int k = 0;
  for (int i = 0; i < ndevices_; i++) {
    if (devices_[i].chosen) {
      if (!devices_[i].nearby) continue;  // not heard: gone from the list altogether
      devices_[i].chosen = false;
      devices_[i].saved = false;
    }
    devices_[k++] = devices_[i];
  }
  ndevices_ = k;
  status_.name[0] = '\0';
  status_.saved = false;
  status_.refusal = LeRefusal::None;
  bump();
}

void LeNullLink::budVolume(const int lane, const uint8_t vcs) {
  SpinLock::Guard guard(lock_);
  if (lane < 0 || lane >= lanes_ || step_ == Step::Idle) return;
  status_.bud[lane].volume = vcs;
  status_.bud[lane].volumeChanges++;
  status_.bud[lane].volumeByBud = true;
  bump();
}

void LeNullLink::setLaneStreaming(const int lane, const bool on) {
  SpinLock::Guard guard(lock_);
  update();
  if (lane < 0 || lane >= le::kLanes || step_ != Step::Streaming) return;
  if (lane >= lanes_) lanes_ = lane + 1;
  LeBudStatus& b = status_.bud[lane];
  if (on) {
    if (!b.volumeSet) writeVolume(lane, wantVolume_ < le::kFirstVolumeMax ? wantVolume_ : le::kFirstVolumeMax);
    b.volumeSet = true;
    b.security = security_;
    b.state = LeBudState::Streaming;
    copyText(b.detail, sizeof(b.detail), "streaming");
  } else {
    b.state = LeBudState::Absent;
    b.volumeSet = false;
    firstDone_[lane] = false;
    copyText(b.detail, sizeof(b.detail), "link lost");
    for (auto& s : slots_[lane]) s.full = false;
  }
  bump();
}

void LeNullLink::status(LeLinkStatus& out) const {
  SpinLock::Guard guard(lock_);
  update();
  out = status_;
}

bool LeNullLink::clock(uint32_t& eventNow) const {
  SpinLock::Guard guard(lock_);
  update();
  if (step_ != Step::Streaming) return false;
  eventNow = nowLocked();
  return true;
}

LeLaneView LeNullLink::lane(const int lane) const {
  SpinLock::Guard guard(lock_);
  update();
  LeLaneView v;
  if (lane < 0 || lane >= lanes_ || step_ != Step::Streaming) return v;
  v.streaming = leStreaming(status_.bud[lane]);
  v.firstEvent = nowLocked() + 1;
  v.channel = channel_[lane];
  v.gainQ15 = gain_[lane];
  return v;
}

void LeNullLink::putFrame(const int lane, const uint32_t event, const uint8_t*) {
  SpinLock::Guard guard(lock_);
  update();
  if (lane < 0 || lane >= lanes_ || step_ != Step::Streaming) return;
  const int32_t ahead = evDiff(event, consumed_);
  if (ahead <= 0) {
    counters_.late++;
    return;
  }
  if (ahead > kSlots) {
    counters_.overflow++;
    return;
  }
  Slot& s = slots_[lane][event % kSlots];
  s.event = event;
  s.full = true;
}

void LeNullLink::dropUnsent() {
  SpinLock::Guard guard(lock_);
  update();
  for (auto& lane : slots_) {
    for (auto& s : lane) {
      if (s.full && evDiff(s.event, consumed_) > 0) {
        s.full = false;
        counters_.dropped++;
      }
    }
  }
}

uint32_t LeNullLink::framesQueued() const {
  SpinLock::Guard guard(lock_);
  update();
  uint32_t most = 0;
  for (int i = 0; i < lanes_; i++) {
    uint32_t n = 0;
    for (const auto& s : slots_[i]) {
      if (s.full && evDiff(s.event, consumed_) > 0) n++;
    }
    if (n > most) most = n;
  }
  return most;
}

LeNullLink::Counters LeNullLink::counters() const {
  SpinLock::Guard guard(lock_);
  update();
  return counters_;
}

void LeNullLink::resetCounters() {
  SpinLock::Guard guard(lock_);
  update();
  counters_ = Counters{};
  for (auto& w : writes_) w = 0;
}

void LeNullLink::setLaneChannel(const int lane, const int channel) {
  if (lane >= 0 && lane < le::kLanes) channel_[lane] = static_cast<int8_t>(channel);
}

uint8_t LeNullLink::firstVolumeWritten(const int lane) const {
  SpinLock::Guard guard(lock_);
  return lane >= 0 && lane < le::kLanes ? first_[lane] : 0;
}

uint8_t LeNullLink::lastVolumeWritten(const int lane) const {
  SpinLock::Guard guard(lock_);
  return lane >= 0 && lane < le::kLanes ? written_[lane] : 0;
}

uint32_t LeNullLink::volumeWrites(const int lane) const {
  SpinLock::Guard guard(lock_);
  return lane >= 0 && lane < le::kLanes ? writes_[lane] : 0;
}

}  // namespace audio

#endif  // CROSSFADE_AUDIO && CROSSFADE_AUDIO_LE
