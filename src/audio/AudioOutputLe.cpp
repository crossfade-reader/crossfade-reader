// The output's earbuds route (build c.9): Bluetooth LE Audio through LeLink (see AudioOutput.h and LeAudioStream.h).
#include "AudioConfig.h"

#if CROSSFADE_AUDIO && CROSSFADE_AUDIO_LE

#include "AudioOutput.h"

#include <Arduino.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "AudioLog.h"
#include "AudioOutputShared.h"
#include "LeAudioStream.h"
#include "LeLc3.h"
#include "LeNullLink.h"

#if CROSSFADE_AUDIO_USB
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/idf_additions.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include <memory>
#endif

namespace audio {

namespace {

LeStream g_leStream;
Lc3Encoder g_lc3;
// This build's link: no radio yet. It runs the whole earbuds route silently (the encoder test).
LeNullLink g_nullLink;

#ifdef SIMULATOR
// Build 6, simulator only: SIM_LE_DEVICES=list|none|refused gives the stand-in link a device list so Settings >
// Audio's states can be looked at (scripts/sim_shot.sh). Unset: as before ("Encoder test (no radio)").
// 6p: SIM_LE_DEVICES=single: a chosen single device, not connected, named SIM_LE_NAME (default "Sample Speaker"), for
// the players' "<name> not connected" note.
struct SimLeDevices {
  SimLeDevices() {
    const char* v = getenv("SIM_LE_DEVICES");
    if (!v || !v[0]) return;
    const bool none = strcmp(v, "none") == 0;
    LeDevice d[4];
    snprintf(d[0].name, sizeof(d[0].name), "Sample Buds");
    d[0].pair = true;
    d[0].saved = d[0].chosen = !none;
    d[0].nearby = true;
    snprintf(d[1].name, sizeof(d[1].name), "Sample Headphones");
    d[1].saved = !none;
    d[1].nearby = none;
    snprintf(d[2].name, sizeof(d[2].name), "Other Buds");
    d[2].pair = true;
    d[2].nearby = true;
    snprintf(d[3].name, sizeof(d[3].name), "Sample Speaker");
    d[3].nearby = true;
    if (strcmp(v, "refused") == 0) {
      d[0].chosen = false;
      d[1].chosen = true;
    }
    g_nullLink.setDevices(d, 4);
    g_nullLink.setName(none ? "" : "Sample Buds");
    g_nullLink.setSaved(!none);
    if (strcmp(v, "refused") == 0) {
      g_nullLink.setName("Sample Headphones");
      g_nullLink.setRefusal(LeRefusal::No48k);
    }
    if (strcmp(v, "empty") == 0) g_nullLink.setDevices(d, 1);
    if (strcmp(v, "single") == 0) {
      const char* name = getenv("SIM_LE_NAME");
      g_nullLink.setName(name && name[0] ? name : "Sample Speaker");
      g_nullLink.setSingle(true);
    }
    // 6q: SIM_LE_STATE=looking|connecting|left|leftconnecting|leftnotfound|leftfailed|both|failed|notfound|
    // unavailable: the card in that state (the left bud on lane 0), for Settings > Audio's screens. left: the right
    // bud still searched for; leftnotfound: the scan never saw it ("not found"); leftfailed: seen, then the
    // connection failed.
    const char* s = getenv("SIM_LE_STATE");
    if (s && s[0]) {
      using B = LeBudState;
      using R = LeReconnect;
      if (strcmp(s, "looking") == 0) g_nullLink.showStates(B::Searching, B::Searching, R::None, "");
      if (strcmp(s, "connecting") == 0) g_nullLink.showStates(B::Connecting, B::Connecting, R::None, "");
      if (strcmp(s, "left") == 0) g_nullLink.showStates(B::Connected, B::Searching, R::None, "");
      if (strcmp(s, "leftconnecting") == 0) g_nullLink.showStates(B::Connected, B::Connecting, R::None, "");
      if (strcmp(s, "leftnotfound") == 0) g_nullLink.showStates(B::Connected, B::Failed, R::None, "", "not found");
      if (strcmp(s, "leftfailed") == 0) g_nullLink.showStates(B::Connected, B::Failed, R::None, "", "connection failed");
      if (strcmp(s, "both") == 0) g_nullLink.showStates(B::Streaming, B::Streaming, R::None, "");
      if (strcmp(s, "failed") == 0) g_nullLink.showStates(B::Failed, B::Failed, R::None, "", "not found: open the case");
      if (strcmp(s, "notfound") == 0) g_nullLink.showStates(B::Absent, B::Absent, R::GaveUp, "");
      if (strcmp(s, "unavailable") == 0) {
        g_nullLink.setAvailable(false, "Not enough memory: restart the reader");
      }
    }
  }
} g_simLeDevices;
#endif

constexpr uint32_t kStreamStartWaitMs = 3000;  // Enable + CIS + the bud's Receiver Start Ready took about 1 s (Build B)
constexpr uint32_t kFlushWaitMs = 60;
constexpr unsigned long kStatsEveryMs = 10000;

std::atomic<bool> g_leFeederBusy{false};
// 6t-7: while Wi-Fi joins beside the earbud stream it takes core 0 for about half a second (6t-6 runs: the helper
// encoder stalled 268 ms, then with both lanes on core 1 the 60 ms FIFO still ran dry because the feeder waited).
// For that time the encoder task on core 1 feeds the FIFO as well. One step at a time, whichever task has the gate.
std::atomic<bool> g_feedGate{false};
std::atomic<bool> g_feedOnCore1{false};
uint32_t g_loggedStates = 0xFFFFFFFFu;  // bud states and lanes last written to the log (leWatch only)
std::atomic<bool> g_runMarked{false};   // 4b: this stream's "Stream running" [MEM] line is written

void leWait(const uint32_t ms) {
#if CROSSFADE_AUDIO_USB
  vTaskDelay(pdMS_TO_TICKS(ms));
#else
  delay(ms);
  Output::get().simPump();
#endif
}

const char* stateName(const LeBudState s) {
  switch (s) {
    case LeBudState::Absent:
      return "absent";
    case LeBudState::Searching:
      return "searching";
    case LeBudState::Connecting:
      return "connecting";
    case LeBudState::Securing:
      return "securing";
    case LeBudState::Configuring:
      return "configuring";
    case LeBudState::Connected:
      return "connected";
    case LeBudState::Starting:
      return "starting";
    case LeBudState::Streaming:
      return "streaming";
    case LeBudState::Stopping:
      return "stopping";
    case LeBudState::Failed:
      return "failed";
  }
  return "?";
}

bool budPresent(const LeBudStatus& b) {
  return b.volumeSet &&
         (b.state == LeBudState::Connected || b.state == LeBudState::Starting || b.state == LeBudState::Streaming);
}

#if CROSSFADE_AUDIO_USB

// Moves sound from the output ring into the earbuds' FIFO, 5 ms at a time, and follows the link. Core 0 next to the
// decoder, like the USB feeder; it only ever sleeps between steps, never inside one.
void leFeederTask(void*) {
  Output& out = Output::get();
  for (;;) {
    if (out.route() != OutputRoute::LeAudio) {
      out.leWatch();
      vTaskDelay(pdMS_TO_TICKS(20));
      continue;
    }
    if (g_feedGate.exchange(true)) {  // 6t-7: the encoder task is in a step
      vTaskDelay(1);
      continue;
    }
    g_leFeederBusy = true;
    const FeedStep step = out.leFeedOnce();
    g_leFeederBusy = false;
    g_feedGate = false;
    switch (step) {
      case FeedStep::Sent:
        break;  // straight on: more may fit (the 60 ms FIFO fills in a few steps, then it says Full)
      case FeedStep::Full:
        vTaskDelay(pdMS_TO_TICKS(3));  // the encoder takes 10 ms of sound every 10 ms
        break;
      case FeedStep::Dry:
        vTaskDelay(pdMS_TO_TICKS(2));
        break;
      case FeedStep::Inactive:
      case FeedStep::Idle:
        vTaskDelay(pdMS_TO_TICKS(5));
        break;
    }
  }
}

// The LC3 encoder lanes on core 1 (the main loop and the screen share it), above the screen and input tasks so a
// long redraw cannot hold a frame back: each pass encodes what the lanes need up to 60 ms ahead, then sleeps 2 ms.
// 4c: the task is asked to stop when the link's radio goes off (lePlatformEncoderRelease): it parks itself between
// two passes and is deleted from there, which frees its stack whichever RAM it is in.
std::atomic<bool> g_encoderQuit{false};
std::atomic<bool> g_encoderParked{false};
bool g_encoderStackPsram = false;

void leEncoderTask(void*) {
  Output& out = Output::get();
  for (;;) {
    if (g_encoderQuit.load()) {
      g_encoderParked = true;
      vTaskSuspend(nullptr);
    }
    if (out.route() == OutputRoute::LeAudio) {
      if (g_feedOnCore1.load()) {  // 6t-7: Wi-Fi is joining; the FIFO is 60 ms, a step is 5 ms
        for (int i = 0; i < 12; i++) {
          if (g_feedGate.exchange(true)) break;  // the feeder is in a step
          g_leFeederBusy = true;
          const FeedStep step = out.leFeedOnce();
          g_leFeederBusy = false;
          g_feedGate = false;
          if (step != FeedStep::Sent) break;
        }
      }
      out.leEncodeOnce();
      vTaskDelay(pdMS_TO_TICKS(2));
    } else {
      vTaskDelay(pdMS_TO_TICKS(50));  // USB route: nothing to encode
    }
  }
}

TaskHandle_t g_encoderTask = nullptr;
TaskHandle_t g_feederTask = nullptr;
#endif

}  // namespace

LeStream& Output::leStream() { return g_leStream; }

// What AudioOutput.cpp asks of the earbuds route (the same two answers AudioOutputNoLe.cpp gives without it).
uint32_t Output::leRate() const { return le::kRate; }
uint32_t Output::leQueuedMs() { return g_leStream.queuedMs(); }

uint32_t Output::startBytes() const { return route_.load() == OutputRoute::LeAudio ? le::kRate * 4 / 2 : 48000 / 4; }

Lc3Encoder& leDefaultLc3() { return g_lc3; }

// 6t-7: the earbuds' sound path off core 0 while Wi-Fi joins beside the stream (on), and back as the session has it.
void leWifiJoinMode(const bool on) {
  g_feedOnCore1 = on;
  const bool split = !on && Lc3Encoder::wantsSplit(g_lc3.choice());
  const bool ok = g_lc3.setSplit(split);
  log::line("earbuds: Wi-Fi join mode %s: encoder %s, FIFO fed from %s", on ? "on" : "off",
            split && ok ? "SPLIT" : "ONE", on ? "both cores" : "core 0");
}

// The earbuds' link when none was set: the null link (the encoder test, and the simulator). The Picco build's radio
// (src/leaudio) defines its own.
__attribute__((weak)) LeLink* defaultLeLink() { return &g_nullLink; }

void Output::setLeLink(LeLink* link) {
  g_leStream.setLink(link);
  leWatchedOnce_ = false;
}

LeLink* Output::leLink() const { return g_leStream.link(); }

bool Output::leFeederBusy() const { return g_leFeederBusy.load(); }

void Output::setRoute(const OutputRoute route) {
  const OutputRoute old = route_.load();
  if (old == route) return;
  // Nothing may play across the change (the player paused already; this makes sure), and the ring belongs to the
  // new route's feeder from here on.
  if (old == OutputRoute::LeAudio) {
    if (leStarted_.load()) {
      leSetRunning(false, 0);
      leFlush();
    }
    if (LeLink* link = leLink()) link->disconnect();
  } else if (started_.load()) {
    setRunning(false, 0);
    flushRing();
  }
  route_.store(route);
  {
    SpinLock::Guard guard(outdetail::statusLock);
    outdetail::bump();
  }
  if (route == OutputRoute::LeAudio) {
    leVolumeApplied_ = -1;  // the earbuds get the player's volume again (the link holds the first write low)
    leVolumeRequested_ = -1;
    lePresent_ = false;  // judged afresh: earbuds let go when the route left are not "unplugged" now
    leLanesSeen_ = 0;
    leBudsSet_ = 0;
    leWatchedOnce_ = false;
    leWatch();
  }
  log::line("output route: %s", route == OutputRoute::LeAudio ? "Bluetooth earbuds" : "USB-C earphones");
}

bool Output::leStart() {
  if (leStarted_.load()) return true;
  if (!allocRing()) {
    log::line("earbuds: no memory for the output ring");
    return false;
  }
  if (!g_leStream.init()) {
    log::line("earbuds: no memory for the %lu ms FIFO",
              static_cast<unsigned long>(LeStream::kFifoFrames * 1000 / le::kRate));
    return false;
  }
#if !CROSSFADE_AUDIO_USB  // c.9.2: on the Picco made when the buds first stream (lePlatformEncoder)
  if (!leEncoder_) {
    if (!g_lc3.init()) {
      log::line("earbuds: no memory for the LC3 encoders (%lu bytes each)",
                static_cast<unsigned long>(Lc3Encoder::stateBytes()));
      return false;
    }
    leEncoder_ = &g_lc3;
  }
#endif
  if (!g_leStream.link()) g_leStream.setLink(defaultLeLink());
  lePlatformStart();
  leStarted_ = true;
  leWatchedOnce_ = false;
  leWatch();
  LeLinkStatus ls;
  g_leStream.link()->status(ls);
  log::line(
      "earbuds output on: link \"%s\"%s, FIFO %lu ms, %lu frames ahead, LC3 48 kHz 10 ms %d octets, %d lanes, "
      "encoder state %lu bytes each",
      ls.name, ls.radio ? "" : " (no radio: nothing is heard)",
      static_cast<unsigned long>(LeStream::kFifoFrames * 1000 / le::kRate),
      static_cast<unsigned long>(LeStream::kAhead), g_leStream.link()->frameOctets(), le::kLanes,
      static_cast<unsigned long>(Lc3Encoder::stateBytes()));
  return true;
}

bool Output::leOpenStream(const uint32_t rate) {
  if (!leStarted_.load() && !leStart()) return false;
  if (rate != le::kRate) {
    log::line("earbuds: asked for %lu Hz, they run at %lu Hz", static_cast<unsigned long>(rate),
              static_cast<unsigned long>(le::kRate));
    return false;
  }
  LeLink* link = leLink();
  if (!link) return false;
  LeLinkStatus ls;
  link->status(ls);
  const uint8_t up = g_leStream.lanes();
  if (up == 3 || (up != 0 && !ls.joining)) return true;
  if (up != 0) {  // 4c.2: one earbud streams and the link is still setting the other up: both start together
    log::line("earbuds: one streams, the other is being set up; play starts when both are ready");
    return false;
  }
  bool present = false;
  int presentCount = 0;
  for (const auto& b : ls.bud) {
    present = present || budPresent(b);
    presentCount += budPresent(b) ? 1 : 0;
  }
  if (!present) {
    link->startStream();  // not connected: the link looks for the earbuds; this play holds its place meanwhile
    log::line("earbuds not connected: looking for them; play starts when they stream");
    return false;
  }
  link->startStream();
  // 4c.2: both are connected: the link starts them one after the other (about 10 s for the second on the radio), and
  // play waits for both. Not there within the wait: this play holds its place and goes on when the link says so.
  const bool both = presentCount >= 2;
  const unsigned long t0 = millis();
  while ((both ? g_leStream.lanes() != 3 : g_leStream.lanes() == 0) && millis() - t0 < kStreamStartWaitMs) leWait(10);
  leWatch();
  const uint8_t lanes = g_leStream.lanes();
  if (both && lanes != 3) {
    log::line("earbuds connected: starting both; play starts when they stream");
    return false;
  }
  if (lanes && lanes != 3) {  // 4c.3: one earbud came up while the link is still setting the other up: wait for it
    LeLinkStatus now;
    link->status(now);
    if (now.joining) {
      log::line("earbuds: one streams, the other is being set up; play starts when both are ready");
      return false;
    }
  }
  if (lanes) {
    log::line("earbuds stream on in %lu ms (%s)", millis() - t0,
              lanes == 3   ? "left + right, stereo"
              : lanes == 1 ? "left, mono downmix"
                           : "right, mono downmix");
  } else {
    log::line("earbuds stream did not start within %lu ms", static_cast<unsigned long>(kStreamStartWaitMs));
  }
  return lanes != 0;
}

bool Output::leSetRunning(const bool running, const uint32_t fadeMs) {
  if (running) {
    if (!leStarted_.load() || g_leStream.lanes() == 0) return false;
    if (g_leStream.lanes() != 3) {  // 4c.3: a resume while the second earbud is still being set up waits too
      LeLinkStatus ls;
      if (LeLink* link = leLink()) {
        link->status(ls);
        if (ls.joining) return false;
      }
    }
    // A seek's flush is done by the encoder; until then the FIFO takes nothing (it would be thrown away).
    for (uint32_t waited = 0; g_leStream.flushPending() && waited < kFlushWaitMs; waited += 2) leWait(2);
    leCpuLock(true);
    leDry_ = false;
    requestFade(true, fadeMs);
    running_ = true;
    return true;
  }
  // Fade out, then wait until the FIFO and the frames queued in the link have gone on air (platformQueuedMs).
  if (running_.load() && fadeMs > 0) fadeOutAndDrain();
  running_ = false;
  leCpuLock(false);
  return true;
}

void Output::leFlush() {
  running_ = false;
  for (int i = 0; i < 100 && leFeederBusy(); i++) leWait(2);
  ring_.clear();
  noteFlush();                // the feeder drops the chunk it was holding
  g_leStream.requestFlush();  // the encoder drops the FIFO and the link's frames not yet on air
  leCpuLock(false);
}

void Output::leApplyVolume() {
  LeLink* link = leLink();
  if (!link) return;
  const int adopt = leAdoptVcs_.exchange(-1);
  if (adopt >= 0) {
    leVolumeRequested_ = adopt;
    link->requestVolume(static_cast<uint8_t>(adopt));
    return;
  }
  const int want = volume_.load();
  if (want == leVolumeApplied_.load()) return;
  leVolumeApplied_ = want;
  const uint8_t vcs = le::vcsFromPercent(want);
  leVolumeRequested_ = vcs;
  link->requestVolume(vcs);
  log::line("earbuds volume %d%% asked (%u/255)", want, vcs);
}

void Output::leWatch() {
  const bool onRoute = route_.load() == OutputRoute::LeAudio;
  if (!onRoute && !leEncoder_) return;      // nothing to follow, and nothing to give back
  if (leWatchBusy_.exchange(true)) return;  // another task is at it
  LeLink* link = leLink();
  // 4c: the radio is off (Disconnect, the wired output, sleep, Wi-Fi): the encoders and their task go back too. They
  // are made again when earbuds next stream.
  if (leEncoder_ && link && !link->radioUp()) lePlatformEncoderRelease();
  if (!onRoute) {
    leWatchBusy_ = false;
    return;
  }
  LeLinkStatus ls;
  if (link) link->status(ls);
  if (leWatchedOnce_ && ls.version == leVersionSeen_ && link) {
    leWatchBusy_ = false;
    return;
  }
  const bool first = !leWatchedOnce_;
  leVersionSeen_ = ls.version;
  leWatchedOnce_ = true;

  uint8_t lanes = 0;
  bool present = false;
  for (int i = 0; i < le::kLanes; i++) {
    if (leStreaming(ls.bud[i])) lanes |= static_cast<uint8_t>(1u << i);
    present = present || budPresent(ls.bud[i]);
  }
#if CROSSFADE_AUDIO_USB
  // 4c: a give-back that did not finish (the task had not parked in time) is finished first, so the encoders are
  // never left parked under a stream.
  if (lanes && g_encoderQuit.load()) lePlatformEncoderRelease();
  if (lanes && !leEncoder_) lePlatformEncoder();  // c.9.2: the buds stream: the radio is up and has its RAM
#endif
  // The buds' own volume: a change the bud made itself (a touch gesture) becomes the player's volume. The echoes of
  // our writes, the link's low first write on a new connection included, do not.
  int adopted = -1;
  uint8_t budsSet = 0;
  for (int i = 0; i < le::kLanes; i++) {
    const LeBudStatus& b = ls.bud[i];
    if (budPresent(b)) budsSet |= static_cast<uint8_t>(1u << i);
    if (b.volumeChanges == leVolumeSeen_[i]) continue;
    leVolumeSeen_[i] = b.volumeChanges;
    if (!budPresent(b) || b.volume < 0 || !b.volumeByBud) continue;
    if (adopted < 0) {
      adopted = le::percentFromVcs(static_cast<uint8_t>(b.volume));
      volume_ = adopted;
      leVolumeApplied_ = adopted;
      leAdoptVcs_ = b.volume;  // the other bud follows it, at the same value (no percent rounding)
    }
  }
  // A bud newly connected (its volume set low first by the link) gets the player's volume, so both buds match.
  if (budsSet & ~leBudsSet_) leVolumeApplied_ = -1;
  leBudsSet_ = budsSet;
  if (!lanes) g_runMarked = false;  // 4b: the next stream gets its own "Stream running" [MEM] line
  const bool gone = lePresent_ && !present;
  // A bud still connected but no stream left (until 4d: the left bud's link carried the group and went; since 4d the
  // other bud's lane goes on alone, `lanes` stays non-zero and play goes on, so only both lanes gone or the group
  // being started again land here): stop and hold too.
  const bool streamLost = !gone && leLanesSeen_ && !lanes && running_.load();
  leLanesSeen_ = lanes;
  const bool wasRunning = running_.load();
  if (gone || streamLost) {
    running_ = false;  // nothing to play into: the engine stalls and the player pauses
    // c.9.4: what is left in the FIFO and the link belongs to the stream that went; sent at the next stream start it
    // played old sound (c.9.3: 5 stale frames when the left bud came back).
    if (LeStream::gapFixes()) g_leStream.requestFlush();
  }
  {
    SpinLock::Guard guard(outdetail::statusLock);
    OutputStatus& st = outdetail::leStatus;
    st.route = OutputRoute::LeAudio;
    st.state = !link || !ls.available ? OutputState::Unavailable : present ? OutputState::Ready : OutputState::NoDevice;
    strncpy(st.product, link ? ls.name : "Bluetooth earbuds", sizeof(st.product) - 1);
    st.product[sizeof(st.product) - 1] = '\0';
    st.rates[0] = le::kRate;
    st.rateCount = 1;
    st.streamRate = lanes ? le::kRate : 0;
    st.volumeControl = true;
    st.leLanes = lanes;
    st.leRadio = link && ls.radio;
    st.leAutoStreams = ls.autoStreams;
    if (gone || streamLost) st.unplugged = true;
    if (adopted >= 0) {
      st.deviceVolume = adopted;
      st.deviceVolumeSerial++;
    }
    outdetail::bump();
  }
  lePresent_ = present;
  leWatchBusy_ = false;
  if (streamLost) {
    leCpuLock(false);
    log::line("earbuds stream stopped (%s / %s): playback stops, the place is kept",
              ls.bud[0].detail[0] ? ls.bud[0].detail : stateName(ls.bud[0].state),
              ls.bud[1].detail[0] ? ls.bud[1].detail : stateName(ls.bud[1].state));
  }
  if (gone) {
    leCpuLock(false);
    log::line("earbuds gone (%s / %s)%s", ls.bud[0].detail[0] ? ls.bud[0].detail : stateName(ls.bud[0].state),
              ls.bud[1].detail[0] ? ls.bud[1].detail : stateName(ls.bud[1].state),
              wasRunning ? ": playback stops, the place is kept" : "");
  }
  if (adopted >= 0)
    log::line("earbuds volume now %d%% (%d/255), set by the earbuds", adopted, le::vcsFromPercent(adopted));
  const uint32_t states = static_cast<uint32_t>(ls.bud[0].state) | static_cast<uint32_t>(ls.bud[1].state) << 8 |
                          static_cast<uint32_t>(ls.bud[0].security) << 16 |
                          static_cast<uint32_t>(ls.bud[1].security) << 18 | static_cast<uint32_t>(lanes) << 20;
  if (link && (first || states != g_loggedStates)) {
    g_loggedStates = states;
    log::line("earbuds: left %s%s, right %s%s, %s", stateName(ls.bud[0].state),
              ls.bud[0].security == LeSecurity::Encrypted ? " (encrypted)" : "", stateName(ls.bud[1].state),
              ls.bud[1].security == LeSecurity::Encrypted ? " (encrypted)" : "",
              lanes == 3 ? "stereo"
              : lanes    ? "mono downmix"
                         : "no stream");
  }
}

FeedStep Output::leFeedOnce() {
  leWatch();
  leApplyVolume();
  const FeedStep step = feedStep(g_leStream);
  if (step == FeedStep::Dry) {
    if (!leDry_) countUnderrun();  // the ring ran empty while playing: the decoder was behind
    leDry_ = true;
  } else if (step != FeedStep::Idle) {
    leDry_ = false;
  }
  return step;
}

int Output::leEncodeOnce() {
  // c.9.4: "playing" ends when the fade-out of a pause has taken its last sound: while the FIFO and the link play out
  // that tail, an empty FIFO is the end of it, not a dry spell (c.9.3 counted dry 2-4 and FIFO min 0 at each pause).
  const bool playing = running_.load() && !(fadedOut_.load() && LeStream::gapFixes());
  const int done = leEncoder_ ? g_leStream.encodePass(*leEncoder_, playing) : 0;
  leLogStats();
  return done;
}

void Output::leLogStats() {
  const unsigned long now = millis();
  if (now - leStatsAt_ < kStatsEveryMs) return;
  leStatsAt_ = now;
  LeStream::Stats st;
  g_leStream.takeStats(st);
  Lc3Encoder::Timing t;
  Lc3Encoder::Window w;
  if (leEncoder_ == &g_lc3) {
    g_lc3.takeTiming(t);
    g_lc3.takeWindow(w);
  }
  const uint32_t frames = st.frames[0] + st.frames[1];
  if (frames == 0 && st.dry == 0 && st.lateSkips == 0 && st.flushes == 0) return;  // nothing happened
  // 4b: the first 10-second report of a stream that carried sound: the link's [MEM] line for the running stream.
  if (frames != 0 && !g_runMarked.exchange(true) && leLink()) leLink()->memMark("Stream running");
  const uint32_t avg = t.frames ? static_cast<uint32_t>(t.sumUs / t.frames) : 0;
  // c.9.4: per lane (avg / max), each core's share (encode time per 10 s) and the cores' clock during the encodes
  // (cycles per microsecond: 240 at full speed, 80 if the reader's power saving had taken the CPU down).
  uint32_t laneAvg[le::kLanes], laneMax[le::kLanes];
  uint64_t allUs = 0, allCycles = 0;
  for (int i = 0; i < le::kLanes; i++) {
    laneAvg[i] = w.lane[i].frames ? static_cast<uint32_t>(w.lane[i].sumUs / w.lane[i].frames) : 0;
    laneMax[i] = w.lane[i].maxUs;
    allUs += w.lane[i].sumUs;
    allCycles += w.lane[i].sumCycles;
  }
  const uint32_t mhz = allUs ? static_cast<uint32_t>(allCycles / allUs) : 0;
  const uint32_t core0Pct = static_cast<uint32_t>(w.coreUs[0] / (kStatsEveryMs * 10));
  const uint32_t core1Pct = static_cast<uint32_t>(w.coreUs[1] / (kStatsEveryMs * 10));
  const uint32_t fifoMinMs = st.fifoMinFrames == 0xFFFFFFFFu ? 0 : st.fifoMinFrames * 1000 / le::kRate;
#if CROSSFADE_AUDIO_USB
  const unsigned long stackLeft = g_encoderTask ? uxTaskGetStackHighWaterMark(g_encoderTask) : 0;
#else
  const unsigned long stackLeft = 0;
#endif
  const auto ms2 = [](const uint32_t us, unsigned long& whole, unsigned long& frac) {
    whole = us / 1000;
    frac = us % 1000 / 10;
  };
  unsigned long a0, a1, m0, m1, l0a, l0b, l0c, l0d, l1a, l1b, l1c, l1d;
  ms2(avg, a0, a1);
  ms2(t.maxUs, m0, m1);
  ms2(laneAvg[0], l0a, l0b);
  ms2(laneMax[0], l0c, l0d);
  ms2(laneAvg[1], l1a, l1b);
  ms2(laneMax[1], l1c, l1d);
  // Two lines: log::line keeps 200 characters (c.9.3's one line lost its tail).
  log::line(
      "le 10 s: %d octets, frames L %lu R %lu (stereo %lu, mono %lu blocks), FIFO min %lu ms, dry %lu, padded %lu, "
      "late %lu, flushes %lu, fails %lu",
      leLink() ? leLink()->frameOctets() : le::kFrameOctets, static_cast<unsigned long>(st.frames[0]), static_cast<unsigned long>(st.frames[1]),
      static_cast<unsigned long>(st.stereoBlocks), static_cast<unsigned long>(st.monoBlocks),
      static_cast<unsigned long>(fifoMinMs), static_cast<unsigned long>(st.dry), static_cast<unsigned long>(st.padded),
      static_cast<unsigned long>(st.lateSkips), static_cast<unsigned long>(st.flushes),
      static_cast<unsigned long>(st.encodeFails));
  log::line(
      "le 10 s: encode avg %lu.%02lu max %lu.%02lu ms (L %lu.%02lu/%lu.%02lu, R %lu.%02lu/%lu.%02lu, %lu MHz), "
      "core 1 %lu%% core 0 %lu%%, ENC %s, stack left %lu",
      a0, a1, m0, m1, l0a, l0b, l0c, l0d, l1a, l1b, l1c, l1d, static_cast<unsigned long>(mhz),
      static_cast<unsigned long>(core1Pct), static_cast<unsigned long>(core0Pct), g_lc3.split() ? "SPLIT" : "ONE",
      stackLeft);
  if (leLink() == static_cast<LeLink*>(&g_nullLink)) {
    const LeNullLink::Counters c = g_nullLink.counters();
    g_nullLink.resetCounters();
    log::line(
        "le 10 s: encoder test link (no radio): on air with a frame L %lu R %lu, without L %lu R %lu, "
        "handed over late %lu, too early %lu, withdrawn %lu",
        static_cast<unsigned long>(c.heard[0]), static_cast<unsigned long>(c.heard[1]),
        static_cast<unsigned long>(c.empty[0]), static_cast<unsigned long>(c.empty[1]),
        static_cast<unsigned long>(c.late), static_cast<unsigned long>(c.overflow),
        static_cast<unsigned long>(c.dropped));
  }
}

#if CROSSFADE_AUDIO_USB

void Output::lePlatformStart() {
  if (g_feederTask) return;
  // Feeder: core 0 next to the decoder (priority 4), like the USB feeder (6). c.9.2: its stack in PSRAM (it makes no
  // flash or NVS calls), so the radio finds the internal RAM; the encoder comes when the buds stream.
  if (xTaskCreatePinnedToCoreWithCaps(leFeederTask, "le_feed", 4096, nullptr, 6, &g_feederTask, 0,
                                      MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS)
    xTaskCreatePinnedToCore(leFeederTask, "le_feed", 4096, nullptr, 6, &g_feederTask, 0);
}

// c.9.2: the LC3 encoder states and the encoder task, made when the buds first stream, after the radio has taken its
// internal RAM. The states go to internal RAM (touched every frame) only if 24 KB of it stay free after them (4b; 16 KB
// until then, which left 24 KB while streaming and 17 KB at the lowest in the 4a hardware run), else to
// PSRAM; the log says which, and the "le 10 s" line's encode times show what PSRAM costs. 6f: the task's stack goes
// to PSRAM (below). Encoder task: core 1,
// above the main loop and the screen (1) and button capture (2); 2.8 ms per frame and lane (Build B, internal RAM),
// so two lanes leave 44 % of core 1. The deepest liblc3 call chain needs about 4.5 KB of stack (-fstack-usage).
// c.9.3: priority 5, above the decoder (4). At 3 a task holding the SD card's lock (the render task, priority 1)
// inherited the waiting decoder's 4 and took core 1 from the encoder: frames of 133 and 143 ms in c.9.2.
void Output::lePlatformEncoder() {
  constexpr size_t kKeepInternal = 24 * 1024;
  constexpr uint32_t kStack = 10240;  // 6t-7: 8192 until now (2.7 KB left); the task also feeds while Wi-Fi joins
  const auto fits = [](const size_t total, const size_t block) {
    return heap_caps_get_free_size(MALLOC_CAP_INTERNAL) >= total + kKeepInternal &&
           heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) >= block;
  };
  const size_t state = Lc3Encoder::stateBytes();
  // 6t-2: the states in PSRAM always (2 x 5.6 KB), leaving internal RAM for Wi-Fi beside the earbuds. The "le 10 s"
  // line's encode times show what it costs.
  const bool statesIn = false;
  if (!g_lc3.init(statesIn)) {
    log::line("earbuds: no memory for the LC3 encoders (%lu bytes each)", static_cast<unsigned long>(state));
    return;
  }
  leEncoder_ = &g_lc3;
  g_encoderQuit = false;
  g_encoderParked = false;
  // 6f: the stack in PSRAM. Until 6e it went to internal RAM when 24 KB stayed free after it, so where it went
  // depended on what had been allocated before the first earbud streamed. 6e hardware run: Connect first, it went to
  // PSRAM (41.7 KB free at the stream start) and 20.5 KB stayed free while both earbuds streamed; a play with nothing
  // connected put it in internal RAM (45.8 KB free at the stream start; by the log's figures the check passed by
  // less than 1 KB), 14.6 KB stayed free, the largest block fell from 11.7 to 7.2 KB, and opening a podcast took the
  // lowest to 8 KB. The encode time was the same (PSRAM 3.73-3.86 ms per frame and lane, internal 3.66-3.80, no late
  // frame either way). The task makes no flash or NVS call (log::line only queues). Internal RAM only if PSRAM has no
  // room and 24 KB stay free after it.
  BaseType_t ok = xTaskCreatePinnedToCoreWithCaps(leEncoderTask, "le_lc3", kStack, nullptr, 5, &g_encoderTask, 1,
                                                  MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  const bool stackIn = ok != pdPASS && fits(kStack, kStack) &&
                       xTaskCreatePinnedToCore(leEncoderTask, "le_lc3", kStack, nullptr, 5, &g_encoderTask, 1) == pdPASS;
  if (stackIn) ok = pdPASS;
  g_encoderStackPsram = !stackIn;
  if (ok != pdPASS) g_encoderTask = nullptr;
  // 5j: both cores by default (LEA ENC ONE asks for one core for the session). With both buds on, the two lanes on
  // core 1 took about 75 % of the core the screen and the main loop run on; lane 1 on core 0 left each core at
  // about 37 % (5i hardware run). The helper task (core 0, priority 5, 8 KB stack: internal RAM when 16 KB stay
  // free after it, else PSRAM) is made here, after the encoder's own memory, and given back with it. Without it the
  // mode is ONE and the line below says so. One bud alone encodes on core 1 either way (LeStream::pump).
  const bool split = ok == pdPASS && g_lc3.applyDefault() && g_lc3.split();
  if (ok == pdPASS && !split && Lc3Encoder::wantsSplit(g_lc3.choice()))
    log::line("earbuds encoder: ENC SPLIT: the core-0 helper task could not be started (no memory); still ONE");
  log::line("earbuds encoder: LC3 states in %s, task %s%s, ENC %s%s | internal RAM free %u, largest %u, lowest ever %u",
            statesIn ? "internal RAM" : "PSRAM", ok == pdPASS ? "stack in " : "NOT started (no memory)",
            ok == pdPASS ? (stackIn ? "internal RAM" : "PSRAM") : "", split ? "SPLIT" : "ONE",
            !split ? "" : Lc3Encoder::helperStackInternal() ? " (helper stack in internal RAM)"
                                                            : " (helper stack in PSRAM)",
            static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
            static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)),
            static_cast<unsigned>(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL)));
}

// 4c: the encoder task and the LC3 states given back while the link's radio is off (about 19 KB, internal RAM when
// there was room for them). Called under leWatch's guard, so nothing makes them again meanwhile; no stream runs
// (the radio is off), and the task is parked between two passes before anything is freed.
void Output::lePlatformEncoderRelease() {
  if (g_encoderTask) {
    g_encoderQuit = true;
    for (int i = 0; i < 100 && !g_encoderParked.load(); i++) vTaskDelay(pdMS_TO_TICKS(5));
    // It suspends itself in the very next step after saying so; 20 ms is far more than that takes. (No
    // eTaskGetState here: it would add that routine to internal RAM for this one use.)
    if (g_encoderParked.load()) vTaskDelay(pdMS_TO_TICKS(20));
    if (!g_encoderParked.load()) {
      static bool said = false;
      if (!said) log::line("earbuds encoder: its task did not stop within 500 ms; it and the LC3 states are kept");
      said = true;
      return;  // asked again at the next look
    }
    if (g_encoderStackPsram)
      vTaskDeleteWithCaps(g_encoderTask);
    else
      vTaskDelete(g_encoderTask);
    g_encoderTask = nullptr;
  }
  g_encoderQuit = false;
  g_encoderParked = false;
  leEncoder_ = nullptr;
  Lc3Encoder::stopHelper();  // 5j: the core-0 helper and its stack go with the encoder task; the next start makes it
  g_lc3.release();
  log::line("earbuds encoder: LC3 states and task given back (the radio is off) | internal RAM free %u, largest %u",
            static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
            static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)));
}

// Full CPU speed while the earbuds play (the encoder's 2.8 ms per frame is at 240 MHz) is the main loop's doing in
// this firmware, as for the USB route: the player reports itself as keeping the device awake (apps/AudioApps.cpp) and
// the loop holds off its idle slow-down for as long. HalPowerManager::Lock is not held here: this firmware allows one
// holder at a time, and a lock held for a whole song would shut out every other user of it.
void Output::leCpuLock(bool) {}

void Output::leSimPump() {}

#else  // simulator and host tests

void Output::lePlatformStart() {}
void Output::lePlatformEncoder() {}
void Output::lePlatformEncoderRelease() {}
void Output::leCpuLock(bool) {}

void Output::leSimPump() {
  for (int i = 0; i < 64; i++) {
    if (leFeedOnce() != FeedStep::Sent) break;
  }
  leEncodeOnce();
}

#endif

}  // namespace audio

#endif  // CROSSFADE_AUDIO && CROSSFADE_AUDIO_LE
