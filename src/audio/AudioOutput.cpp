#include "AudioConfig.h"

#if CROSSFADE_AUDIO

#include <Arduino.h>
#include <esp_heap_caps.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>

#include "AudioEngine.h"
#include "AudioLock.h"
#include "AudioLog.h"
#include "AudioOutput.h"
#include "AudioOutputShared.h"

#if CROSSFADE_AUDIO_USB
#include <UsbHostRebuild.h>  // lib/EspIdfUsbHost: the USB host library with a 2048-byte control limit
#include <freertos/FreeRTOS.h>
#include <freertos/idf_additions.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <usb/uac_host.h>
#include <usb/usb_host.h>
#include <esp_log.h>
#include <cstdarg>
#include <cstdio>

#include <memory>
#endif

namespace audio {

namespace {

#if CROSSFADE_AUDIO_USB
// c.9.7 (Picco): 8 s of 48 kHz 16-bit stereo (1.5 MB of PSRAM). c6.log: a book's SD activity kept the decoder off the
// card for 2.45 and 2.56 s and the 2 s ring ran dry (dry 49 / 39); 8 s rides out three times that. Pause keeps it, seek
// and speed changes flush it, volume is the device's, so the size adds no latency.
constexpr uint32_t kRingBytes = 8 * 48000 * 4;
#else
constexpr uint32_t kRingBytes = 2 * 48000 * 4;  // 2 s of 48 kHz 16-bit stereo (host tests, simulator)
#endif
constexpr int32_t kUnity = 32768;
constexpr uint32_t kFadeOutMs = 40;

SpinLock& g_statusLock = outdetail::statusLock;
OutputStatus& g_status = outdetail::usbStatus;  // the USB route's status

void bumpStatus() { outdetail::bump(); }

}  // namespace

namespace outdetail {
SpinLock statusLock;
OutputStatus usbStatus;
OutputStatus leStatus;
void bump() {
  usbStatus.version++;
  leStatus.version = usbStatus.version;
}
}  // namespace outdetail

Output& Output::get() {
  static Output output;
  return output;
}

bool Output::allocRing() {
  if (ringMem_) return true;
  ringMem_ = static_cast<uint8_t*>(heap_caps_malloc(kRingBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (!ringMem_) ringMem_ = static_cast<uint8_t*>(malloc(kRingBytes));
  if (!ringMem_) return false;
  ringCapacity_ = kRingBytes;
  ring_.init(ringMem_, kRingBytes);
  return true;
}

void Output::status(OutputStatus& out) const {
  const OutputRoute route = route_.load();
  SpinLock::Guard guard(g_statusLock);
  out = route == OutputRoute::LeAudio ? outdetail::leStatus : g_status;
  out.version = g_status.version;
  out.route = route;
}

void Output::clearUnplugged() {
  SpinLock::Guard guard(g_statusLock);
  if (!g_status.unplugged && !outdetail::leStatus.unplugged) return;
  g_status.unplugged = false;
  outdetail::leStatus.unplugged = false;
  bumpStatus();
}

bool Output::hasOutput() const {
  const OutputRoute route = route_.load();
  SpinLock::Guard guard(g_statusLock);
  return (route == OutputRoute::LeAudio ? outdetail::leStatus.state : g_status.state) == OutputState::Ready;
}

uint32_t Output::rateFor(const uint32_t fileRate) const {
  if (route_.load() == OutputRoute::LeAudio) return leRate();  // the earbuds' codec rate: the engine resamples to it
  uint32_t rates[6];
  int count;
  {
    SpinLock::Guard guard(g_statusLock);
    count = g_status.rateCount;
    memcpy(rates, g_status.rates, sizeof(rates));
  }
  if (count == 0) return 48000;
  return chooseOutputRate(fileRate, rates, count);
}

void Output::setVolume(const int percent) { volume_ = std::max(0, std::min(100, percent)); }

void Output::requestFade(const bool up, const uint32_t ms) {
  fadedOut_ = false;
  fadeRequestMs_ = ms;
  fadeRequestUp_ = up;
  fadeRequestSerial_.fetch_add(1);
}

uint32_t Output::pullFaded(int16_t* stereo, uint32_t frames) {
  const uint32_t serial = fadeRequestSerial_.load();
  if (serial != fadeSerialSeen_) {
    fadeSerialSeen_ = serial;
    uint32_t rate;
    {
      SpinLock::Guard guard(g_statusLock);
      rate = g_status.streamRate ? g_status.streamRate : 48000;
    }
    const uint32_t ms = std::max<uint32_t>(1, fadeRequestMs_.load());
    const int32_t steps = static_cast<int32_t>(std::max<uint64_t>(1, static_cast<uint64_t>(rate) * ms / 1000));
    if (fadeRequestUp_.load()) {
      gain_ = 0;
      gainTarget_ = kUnity;
    } else {
      gainTarget_ = 0;
    }
    gainStep_ = std::max<int32_t>(1, kUnity / steps);
  }
  if (gainTarget_ == 0) {
    // Fading out: take only what the fade still needs, then hold. What stays
    // in the ring is heard after the pause, not swallowed as silence.
    if (gain_ == 0) {
      fadedOut_ = true;
      return 0;
    }
    frames = std::min<uint32_t>(frames, static_cast<uint32_t>((gain_ + gainStep_ - 1) / gainStep_));
  }
  const uint32_t got = ring_.read(stereo, frames * 4) / 4;
  if (gain_ == kUnity && gainTarget_ == kUnity) return got;
  for (uint32_t i = 0; i < got; i++) {
    if (gain_ < gainTarget_) gain_ = std::min(gainTarget_, gain_ + gainStep_);
    if (gain_ > gainTarget_) gain_ = std::max(gainTarget_, gain_ - gainStep_);
    stereo[2 * i] = static_cast<int16_t>((static_cast<int32_t>(stereo[2 * i]) * gain_) >> 15);
    stereo[2 * i + 1] = static_cast<int16_t>((static_cast<int32_t>(stereo[2 * i + 1]) * gain_) >> 15);
  }
  // Silence reached, or nothing left to fade.
  if (gainTarget_ == 0 && (gain_ == 0 || got == 0)) fadedOut_ = true;
  return got;
}

FeedStep Output::feedStep(OutputSink& sink) {
  const uint32_t flush = flushSerial_.load();
  if (flush != flushSeen_) {
    flushSeen_ = flush;
    pendingFrames_ = 0;  // belonged to what was flushed
  }
  if (!running_.load()) return FeedStep::Idle;
  if (pendingFrames_ == 0) {
    pendingFrames_ = pullFaded(pending_, kFeedFrames);
    if (pendingFrames_ == 0) return fadedOut_.load() ? FeedStep::Idle : FeedStep::Dry;
  }
  switch (sink.write(pending_, pendingFrames_)) {
    case SinkWrite::Ok:
      // Only now has it played. (Until c.8.3 sound counted as played when it
      // left the ring, so earphones that took nothing still moved the
      // position, and the ring emptied as fast as it could be filled.)
      bytesPlayed_.fetch_add(pendingFrames_ * 4);
      pendingFrames_ = 0;
      return FeedStep::Sent;
    case SinkWrite::Full:
      return FeedStep::Full;
    case SinkWrite::Inactive:
      break;
  }
  return FeedStep::Inactive;
}

namespace {
// How long a pause may take: the fade, then the earphones' 150 ms buffer.
constexpr unsigned long kFadeWaitMs = kFadeOutMs + 120;
constexpr unsigned long kDrainMaxMs = 400;
// The driver sends whole transfers and keeps a shorter tail back for ever:
// a buffer that has stopped shrinking for this long has played what it can.
constexpr unsigned long kDrainStuckMs = 30;

// Per platform (below): sleep, and how much sound the earphones still hold.
void platformWait(uint32_t ms);
uint32_t platformQueuedMs();
}  // namespace

void Output::fadeOutAndDrain() {
  const unsigned long t0 = millis();
  requestFade(false, kFadeOutMs);
  // The feeder sends the faded tail and then holds.
  while (!fadedOut_.load() && millis() - t0 < kFadeWaitMs) platformWait(2);
  // The earphones play what they were given: suspending drops the rest, which
  // until c.8.3 cut every pause hard and skipped up to 150 ms on resume.
  uint32_t last = platformQueuedMs();
  unsigned long lastChange = millis();
  while (last > 0 && millis() - t0 < kDrainMaxMs) {
    platformWait(2);
    const uint32_t now = platformQueuedMs();
    if (now != last) {
      last = now;
      lastChange = millis();
    } else if (millis() - lastChange >= kDrainStuckMs) {
      break;  // the driver's last part-transfer, or not draining at all (unplugged)
    }
  }
}

#if !CROSSFADE_AUDIO_USB

// --- Simulator and host tests: pretend earphones that play in real time. ---

namespace {

Output::Sim g_sim;
unsigned long g_simDrainedAt = 0;
uint32_t g_simDrainRemainder = 0;  // frames x 1000 not yet played out
bool g_simPresent = true;
bool g_simBorrowed = false;
bool g_simDry = false;

uint32_t simRate() {
  SpinLock::Guard guard(g_statusLock);
  return g_status.streamRate ? g_status.streamRate : 48000;
}

// The pretend earphones play their buffer at the stream's rate.
void simDrain() {
  const unsigned long now = millis();
  const unsigned long elapsed = now - g_simDrainedAt;
  g_simDrainedAt = now;
  if (g_sim.suspended || g_sim.stalled || !g_sim.streamOpen) {
    g_simDrainRemainder = 0;
    return;
  }
  const uint64_t due = static_cast<uint64_t>(elapsed) * simRate() + g_simDrainRemainder;
  const uint32_t frames = static_cast<uint32_t>(std::min<uint64_t>(due / 1000, g_sim.queuedFrames));
  g_simDrainRemainder = frames < due / 1000 ? 0 : static_cast<uint32_t>(due % 1000);
  g_sim.queuedFrames -= frames;
  g_sim.playedFrames += frames;
}

void simSuspend(uint32_t& cutCounter) {
  simDrain();
  cutCounter += g_sim.queuedFrames;
  g_sim.queuedFrames = 0;
  g_sim.suspended = true;
}

class SimSink final : public OutputSink {
 public:
  SinkWrite write(const int16_t* stereo, const uint32_t frames) override {
    if (!g_simPresent || g_simBorrowed || !g_sim.streamOpen || g_sim.suspended) return SinkWrite::Inactive;
    simDrain();
    if (g_sim.queuedFrames + frames > g_sim.bufferFrames) return SinkWrite::Full;
    g_sim.queuedFrames += frames;
    int peak = 0;
    for (uint32_t i = 0; i < frames * 2; i++) peak = std::max(peak, std::abs(static_cast<int>(stereo[i])));
    g_sim.lastPeak = static_cast<int16_t>(std::min(peak, 32767));
    return SinkWrite::Ok;
  }
};
SimSink g_simSink;

void platformWait(const uint32_t ms) {
  delay(ms);
  Output::get().simPump();
}

uint32_t platformQueuedMs() {
  if (Output::get().route() == OutputRoute::LeAudio) return Output::get().leQueuedMs();
  simDrain();
  if (g_sim.suspended || !g_sim.streamOpen) return 0;
  return static_cast<uint32_t>(static_cast<uint64_t>(g_sim.queuedFrames) * 1000 / simRate());
}

}  // namespace

Output::Sim& Output::sim() { return g_sim; }

bool Output::start() {
  if (route_.load() == OutputRoute::LeAudio) return leStart();
  return startUsb();
}

bool Output::startUsb() {
  if (started_.exchange(true)) return true;
  allocRing();
  {
    SpinLock::Guard guard(g_statusLock);
    g_status.state = OutputState::Ready;
    strncpy(g_status.product, "EarPods", sizeof(g_status.product) - 1);
    g_status.rates[0] = 44100;
    g_status.rates[1] = 48000;
    g_status.rateCount = 2;
    g_status.volumeControl = true;
    bumpStatus();
  }
  log::line("simulator output: pretend earphones, 44100/48000 Hz");
  return true;
}

bool Output::openStream(const uint32_t rate) {
  if (route_.load() == OutputRoute::LeAudio) return leOpenStream(rate);
  if (!started_ || !g_simPresent || g_simBorrowed) return false;
  if (!g_sim.streamOpen || simRate() != rate) {
    simSuspend(g_sim.cutByFlush);
    g_sim.streamOpen = true;
  }
  SpinLock::Guard guard(g_statusLock);
  if (g_status.streamRate != rate) {
    g_status.streamRate = rate;
    bumpStatus();
  }
  return true;
}

void Output::closeStream() {
  if (route_.load() == OutputRoute::LeAudio) {
    leSetRunning(false, 0);
    return;
  }
  running_ = false;
  simSuspend(g_sim.cutByFlush);
  g_sim.streamOpen = false;
  SpinLock::Guard guard(g_statusLock);
  g_status.streamRate = 0;
  bumpStatus();
}

bool Output::setRunning(const bool running, const uint32_t fadeMs) {
  if (route_.load() == OutputRoute::LeAudio) return leSetRunning(running, fadeMs);
  if (!started_) return false;
  if (running) {
    if (!g_simPresent || g_simBorrowed || !g_sim.streamOpen || g_sim.resumeFails) return false;
    simDrain();
    g_sim.suspended = false;
    requestFade(true, fadeMs);
    running_ = true;
    return true;
  }
  if (running_ && fadeMs > 0) fadeOutAndDrain();
  running_ = false;
  simSuspend(g_sim.cutBySuspend);
  return true;
}

void Output::simPump() {
  if (route_.load() == OutputRoute::LeAudio) {
    leSimPump();
    return;
  }
  simDrain();
  for (int i = 0; i < 64; i++) {
    const FeedStep step = feedStep(g_simSink);
    if (step == FeedStep::Dry) {
      if (!g_simDry) countUnderrun();
      g_simDry = true;
    } else if (step != FeedStep::Idle) {
      g_simDry = false;
    }
    if (step != FeedStep::Sent) break;
  }
}

void Output::flushRing() {
  if (route_.load() == OutputRoute::LeAudio) {
    leFlush();
    return;
  }
  running_ = false;
  ring_.clear();
  noteFlush();
  simSuspend(g_sim.cutByFlush);
}

void Output::simUnplug() {
  if (!g_simPresent) return;
  g_simPresent = false;
  running_ = false;
  simSuspend(g_sim.cutByFlush);
  g_sim.streamOpen = false;
  SpinLock::Guard guard(g_statusLock);
  g_status.state = OutputState::NoDevice;
  g_status.streamRate = 0;
  g_status.unplugged = true;
  bumpStatus();
}

void Output::simPlug() {
  if (g_simPresent) return;
  g_simPresent = true;
  SpinLock::Guard guard(g_statusLock);
  g_status.state = OutputState::Ready;
  bumpStatus();
}

void Output::simBorrow(const bool borrowed) {
  if (borrowed) {
    // As borrowOutput() on the Picco: the player's stream is stopped.
    running_ = false;
    simSuspend(g_sim.cutByFlush);
    g_sim.streamOpen = false;
  }
  g_simBorrowed = borrowed;
}

void Output::setHooks(const UsbHooks*) {}
void* Output::usbClient() const { return nullptr; }
void* Output::outputHandle() const { return nullptr; }
void* Output::borrowOutput() { return nullptr; }
void Output::giveBack() {}

#else  // CROSSFADE_AUDIO_USB

// --- Picco: the ESP32-S3 OTG host and the UAC driver. ---------------------

namespace {

constexpr uint32_t kUacBufferBytes = 28800;  // 150 ms at 48 kHz stereo 16-bit (the driver's ring buffer)

struct UsbState {
  SemaphoreHandle_t devMutex = nullptr;
  usb_host_client_handle_t client = nullptr;
  std::atomic<int> txAddr{-1};
  std::atomic<int> txIface{-1};
  std::atomic<bool> gone{false};
  uac_host_device_handle_t uac = nullptr;  // devMutex
  bool streamStarted = false;              // devMutex
  bool suspended = true;                   // devMutex
  uint32_t streamRate = 0;                 // devMutex
  uint8_t channels = 2;                    // the chosen alt setting
  uint8_t subframe = 2;
  uint8_t bits = 16;
  bool hasMute = false;
  int volumeApplied = -1;  // devMutex
  std::atomic<bool> borrowed{false};
  std::atomic<bool> starved{false};
  std::atomic<bool> feederBusy{false};
  const UsbHooks* hooks = nullptr;
  // Full CPU speed while a stream runs is the main loop's doing here: the player reports itself as keeping the
  // device awake (apps/AudioApps.cpp), and the loop holds off its idle slow-down for as long. HalPowerManager::Lock
  // is not used: this firmware allows one holder at a time, and a lock held for a whole song would shut out every
  // other user of it.
};

UsbState u;

// Who takes devMutex, for the wait statistics in the log.
enum class Who : uint8_t { Feeder, Control, Other, Count };
std::atomic<uint32_t> g_lockWaitMaxMs[static_cast<int>(Who::Count)];
// Tasks other than the feeder that want the device now: the feeder stands
// back while this is non-zero (it only ever holds the lock for one
// non-blocking write, so they wait a fraction of a millisecond).
std::atomic<int> g_lockWaiters{0};

// The device lock. A holder may be inside USB control transfers; each of those
// is bounded to 1 s by the driver (lib/UsbHostUac), so no wait here is for ever.
// c.9.6: the USB output's lock exists from its first use, whatever route the session started on. c.9.5 made it in
// startUsb(), so a flush on the USB-C route in a session that had only used the earbuds (the route switch's
// Engine::stop -> flushRing) took a null handle: "assert failed: xQueueSemaphoreTake ... (( pxQueue ))" on the decode
// task (c5.log). C++ makes the function-local static once, thread-safely.
SemaphoreHandle_t devMutex() {
  static SemaphoreHandle_t m = xSemaphoreCreateMutex();
  return m;
}

class DevLock {
 public:
  explicit DevLock(const Who who = Who::Other) {
    const bool feeder = who == Who::Feeder;
    if (!feeder) g_lockWaiters.fetch_add(1);
    const unsigned long t0 = millis();
    xSemaphoreTake(devMutex(), portMAX_DELAY);
    if (!feeder) g_lockWaiters.fetch_sub(1);
    const uint32_t waited = static_cast<uint32_t>(millis() - t0);
    auto& worst = g_lockWaitMaxMs[static_cast<int>(who)];
    if (waited > worst.load()) worst = waited;
  }
  ~DevLock() { xSemaphoreGive(devMutex()); }
  DevLock(const DevLock&) = delete;
  DevLock& operator=(const DevLock&) = delete;
};

// Feeder-side counters for the log (reported by logStats() on the control task).
std::atomic<uint32_t> g_dryMs{0};         // time the ring was empty while playing
std::atomic<uint32_t> g_writeRetries{0};  // driver buffer full: waited outside the lock
std::atomic<uint32_t> g_writeDrops{0};    // feeder steps with no stream to send to (the chunk is kept)
std::atomic<uint32_t> g_volumeWantedAt{0};
int g_volumeWanted = -1;    // control task
uint32_t g_ctrlMaxMs = 0;   // control task: slowest volume transfer
bool g_clockLogged = true;  // devMutex: the stream's clock result was logged

// The USB host stack's warnings and errors go to /audio-log.txt (there is no serial in host mode).
vprintf_like_t g_prevLogVprintf = nullptr;
int usbLogCapture(const char* fmt, va_list args) {
  va_list copy;
  va_copy(copy, args);
  char buf[160];
  vsnprintf(buf, sizeof(buf), fmt, copy);
  va_end(copy);
  static const char* const kTags[] = {"ENUM", "HUB", "USBH", "HCD DWC", "USB HOST", "usb_phy", "EXT_HUB", "EXT_PORT", "uac"};
  for (const char* tag : kTags) {
    if (strstr(buf, tag)) {
      size_t n = strlen(buf);
      while (n && (buf[n - 1] == '\n' || buf[n - 1] == '\r')) buf[--n] = 0;
      log::line("usb: %s", buf);
      break;
    }
  }
  return g_prevLogVprintf ? g_prevLogVprintf(fmt, args) : 0;
}

#if CONFIG_USB_HOST_ENABLE_ENUM_FILTER_CALLBACK
// The SDK of platform 55.03.311 is built with the enumeration filter on, and the host library then drops every
// device unless a filter says to go on (seen on the Picco: "Abort request of enumeration process"). Accept all
// devices with the default configuration, which is what the library does when the filter is compiled out.
bool acceptEveryDevice(const usb_device_desc_t*, uint8_t*) { return true; }
#endif

void clientEvent(const usb_host_client_event_msg_t* msg, void*) {
  const UsbHooks* hooks = u.hooks;
  if (!hooks) return;
  if (msg->event == USB_HOST_CLIENT_EVENT_NEW_DEV) {
    if (hooks->onNewDevice) hooks->onNewDevice(msg->new_dev.address);
  } else if (msg->event == USB_HOST_CLIENT_EVENT_DEV_GONE) {
    if (hooks->onDeviceGone) hooks->onDeviceGone(msg->dev_gone.dev_hdl);
  }
}

void uacDriverEvent(const uint8_t addr, const uint8_t iface, const uac_host_driver_event_t event, void*) {
  if (event == UAC_HOST_DRIVER_EVENT_TX_CONNECTED) {
    u.txIface = iface;
    u.txAddr = addr;
  }
}

void uacDeviceEvent(uac_host_device_handle_t, const uac_host_device_event_t event, void*) {
  if (event == UAC_HOST_DEVICE_EVENT_TRANSFER_ERROR) {
    Output::get().countTransferError();
  } else if (event == UAC_HOST_DRIVER_EVENT_DISCONNECTED) {
    u.gone = true;
  }
}

void libTask(void*) {
  for (;;) {
    uint32_t flags = 0;
    usb_host_lib_handle_events(portMAX_DELAY, &flags);
    if (flags & USB_HOST_LIB_EVENT_FLAGS_NO_CLIENTS) usb_host_device_free_all();
  }
}

// Picks the alt setting: 16-bit first, stereo before mono; the rates it lists.
bool chooseAlt(uac_host_device_handle_t handle, OutputStatus& st) {
  uac_host_dev_info_t info = {};
  if (uac_host_get_device_info(handle, &info) != ESP_OK) return false;
  int best = -1;
  int bestScore = -1;
  uac_host_dev_alt_param_t chosen = {};
  for (int alt = 1; alt <= info.iface_alt_num; alt++) {
    uac_host_dev_alt_param_t p = {};
    if (uac_host_get_device_alt_param(handle, static_cast<uint8_t>(alt), &p) != ESP_OK) continue;
    if (p.channels < 1 || p.channels > 2 || p.subframe_size < 2 || p.subframe_size > 4) continue;
    const int score = (p.bit_resolution == 16 ? 100 : 0) + (p.channels == 2 ? 10 : 0);
    if (score > bestScore) {
      bestScore = score;
      best = alt;
      chosen = p;
    }
  }
  if (best < 0) return false;
  u.channels = chosen.channels;
  u.subframe = chosen.subframe_size;
  u.bits = chosen.bit_resolution;
  st.rateCount = 0;
  if (chosen.sample_freq_type == 0) {
    const uint32_t wanted[] = {44100, 48000, 32000, 22050, 16000};
    for (const uint32_t r : wanted) {
      if (chosen.sample_freq_lower <= r && r <= chosen.sample_freq_upper && st.rateCount < 6)
        st.rates[st.rateCount++] = r;
    }
  } else {
    const int n = std::min<int>(chosen.sample_freq_type, UAC_FREQ_NUM_MAX);
    for (int i = 0; i < n && st.rateCount < 6; i++) {
      if (chosen.sample_freq[i] >= 8000 && chosen.sample_freq[i] <= 96000)
        st.rates[st.rateCount++] = chosen.sample_freq[i];
    }
  }
  // USB product name (UTF-16 in the driver), ASCII is enough here.
  int j = 0;
  for (int i = 0; i < UAC_STR_DESC_MAX_LENGTH && info.iProduct[i] && j < static_cast<int>(sizeof(st.product)) - 1;
       i++) {
    const wchar_t c = info.iProduct[i];
    st.product[j++] = (c >= 32 && c < 127) ? static_cast<char>(c) : '?';
  }
  st.product[j] = '\0';
  if (j == 0) strncpy(st.product, "USB audio", sizeof(st.product) - 1);
  return st.rateCount > 0;
}

void openOutput() {
  const int addr = u.txAddr.exchange(-1);
  if (addr < 0) return;
  const int iface = u.txIface.load();
  const UsbHooks* hooks = u.hooks;
  if (hooks && hooks->beforeOpen) hooks->beforeOpen(iface);
  uac_host_device_config_t config = {};
  config.addr = static_cast<uint8_t>(addr);
  config.iface_num = static_cast<uint8_t>(iface);
  config.buffer_size = kUacBufferBytes;
  config.buffer_threshold = 0;
  config.callback = uacDeviceEvent;
  config.callback_arg = nullptr;
  uac_host_device_handle_t handle = nullptr;
  const esp_err_t err = uac_host_device_open(&config, &handle);
  OutputStatus fresh;
  const bool ok = err == ESP_OK && handle && chooseAlt(handle, fresh);
  if (ok) {
    uac_host_crossink_info_t ci = {};
    uac_host_crossink_get_info(handle, &ci);
    u.hasMute = ci.mute_ch_map != 0;
    {
      DevLock lock;
      u.uac = handle;
      u.streamStarted = false;
      u.suspended = true;
      u.volumeApplied = -1;
    }
    {
      SpinLock::Guard guard(g_statusLock);
      g_status.state = OutputState::Ready;
      memcpy(g_status.product, fresh.product, sizeof(g_status.product));
      memcpy(g_status.rates, fresh.rates, sizeof(g_status.rates));
      g_status.rateCount = fresh.rateCount;
      g_status.volumeControl = ci.feature_unit != 0 && (ci.vol_ch_map != 0);
      g_status.streamRate = 0;
      bumpStatus();
    }
    log::trace("output open: %s, iface %d, %d ch %d bit, rates %lu/%lu, volume unit %u", fresh.product, iface,
               u.channels, u.bits, static_cast<unsigned long>(fresh.rates[0]),
               static_cast<unsigned long>(fresh.rateCount > 1 ? fresh.rates[1] : 0), ci.feature_unit);
    // The percentage is linear in dB between these (1/256 dB units): equal steps sound equal.
    log::line("volume range %s: %d.%02d to %d.%02d dB, step %d.%02d dB (5%% = %d.%02d dB)",
              ci.vol_range_ok ? "ok" : "unknown", ci.vol_min / 256, std::abs(ci.vol_min % 256) * 100 / 256,
              ci.vol_max / 256, std::abs(ci.vol_max % 256) * 100 / 256, ci.vol_res / 256,
              (ci.vol_res % 256) * 100 / 256, (ci.vol_max - ci.vol_min) / 20 / 256,
              std::abs((ci.vol_max - ci.vol_min) / 20 % 256) * 100 / 256);
  } else {
    if (handle) uac_host_device_close(handle);
    log::trace("output open failed: %s (iface %d)", esp_err_to_name(err != ESP_OK ? err : ESP_FAIL), iface);
  }
  if (hooks && hooks->onOpened)
    hooks->onOpened(ok ? handle : nullptr, ok ? ESP_OK : (err != ESP_OK ? err : ESP_FAIL), iface);
}

void closeGoneOutput() {
  if (!u.gone.exchange(false)) return;
  const bool wasRunning = Output::get().running();
  bool wasStarted = false;
  Output::get().setRunning(false, 0);
  {
    DevLock lock(Who::Control);
    wasStarted = u.streamStarted;
    if (u.uac) {
      if (u.streamStarted) uac_host_device_stop(u.uac);
      uac_host_device_close(u.uac);
    }
    u.uac = nullptr;
    u.streamStarted = false;
    u.suspended = true;
    u.streamRate = 0;
  }
  {
    SpinLock::Guard guard(g_statusLock);
    g_status.state = OutputState::NoDevice;
    g_status.streamRate = 0;
    g_status.unplugged = true;
    bumpStatus();
  }
  log::trace("output closed: USB disconnect event (earphones unplugged or dropped off the bus); stream was %s",
             wasRunning   ? "playing"
             : wasStarted ? "paused"
                          : "not started");
  const UsbHooks* hooks = u.hooks;
  if (hooks && hooks->onClosed) hooks->onClosed();
}

// Sends the wanted volume to the earphones when it differs from what they
// have. Logs how long the change took to land: from the key press
// (Output::setVolume) to the end of the control transfer.
void applyVolume() {
  const int want = Output::get().volume();
  if (want != g_volumeWanted) {
    g_volumeWanted = want;
    if (g_volumeWantedAt.load() == 0) g_volumeWantedAt = millis() ? millis() : 1;
  }
  const unsigned long t0 = millis();
  DevLock lock(Who::Control);
  if (!u.uac || !u.streamStarted || u.volumeApplied == want) return;
  const unsigned long t1 = millis();
  const esp_err_t err = uac_host_device_set_volume(u.uac, static_cast<uint8_t>(want));
  const unsigned long t2 = millis();
  const int from = u.volumeApplied;
  u.volumeApplied = want;
  const uint32_t transfer = static_cast<uint32_t>(t2 - t1);
  if (transfer > g_ctrlMaxMs) g_ctrlMaxMs = transfer;
  const uint32_t since = g_volumeWantedAt.exchange(0);
  log::line("volume %d%% -> %d%% %s: %lu ms after the key (lock wait %lu ms, transfer %lu ms)%s", from, want,
            err == ESP_OK ? "applied" : esp_err_to_name(err), since ? static_cast<unsigned long>(t2 - since) : 0UL,
            t1 - t0, static_cast<unsigned long>(transfer), u.suspended ? ", stream paused" : "");
}

// Every 10 s while something happened: lock waits, dry time, driver starvation.
void logStats() {
  static unsigned long last = 0;
  static uint32_t lastStarved = 0, lastUnder = 0, lastErr = 0;
  const unsigned long now = millis();
  if (now - last < 10000) return;
  last = now;
  const uint32_t feed = g_lockWaitMaxMs[0].exchange(0);
  const uint32_t ctrl = g_lockWaitMaxMs[1].exchange(0);
  const uint32_t other = g_lockWaitMaxMs[2].exchange(0);
  const uint32_t dry = g_dryMs.exchange(0);
  const uint32_t drops = g_writeDrops.exchange(0);
  g_writeRetries = 0;
  const uint32_t starved = uac_host_crossink_tx_starved_count();
  const uint32_t under = Output::get().underruns();
  const uint32_t errs = Output::get().transferErrors();
  const bool quiet = feed < 20 && ctrl < 50 && other < 50 && dry == 0 && drops == 0 && under == lastUnder &&
                     errs == lastErr && (starved == lastStarved || !Output::get().running());
  if (!quiet) {
    log::line(
        "usb 10 s: lock wait max feed %lu / control %lu / other %lu ms, slowest volume transfer %lu ms, "
        "ring dry %lu ms, underruns +%lu, driver starved +%lu, dropped chunks %lu, transfer errors +%lu",
        static_cast<unsigned long>(feed), static_cast<unsigned long>(ctrl), static_cast<unsigned long>(other),
        static_cast<unsigned long>(g_ctrlMaxMs), static_cast<unsigned long>(dry),
        static_cast<unsigned long>(under - lastUnder), static_cast<unsigned long>(starved - lastStarved),
        static_cast<unsigned long>(drops), static_cast<unsigned long>(errs - lastErr));
  }
  g_ctrlMaxMs = 0;
  lastStarved = starved;
  lastUnder = under;
  lastErr = errs;
}

void controlTask(void*) {
  for (;;) {
    usb_host_client_handle_events(u.client, pdMS_TO_TICKS(20));
    closeGoneOutput();
    if (!u.borrowed) {
      openOutput();
      applyVolume();
      logStats();
    }
    const UsbHooks* hooks = u.hooks;
    if (hooks && hooks->onTurn) hooks->onTurn();
  }
}

// Converts 16-bit stereo to the alt setting's layout (mono, 24 or 32 bit).
uint32_t toDevice(const int16_t* in, const uint32_t frames, uint8_t* out) {
  if (u.channels == 2 && u.subframe == 2) {
    memcpy(out, in, frames * 4);
    return frames * 4;
  }
  uint8_t* p = out;
  for (uint32_t i = 0; i < frames; i++) {
    for (int c = 0; c < u.channels; c++) {
      const int32_t s = u.channels == 1 ? (static_cast<int32_t>(in[2 * i]) + in[2 * i + 1]) / 2 : in[2 * i + c];
      const int32_t s32 = s << 16;
      for (int b = 0; b < u.subframe; b++) *p++ = static_cast<uint8_t>(s32 >> (8 * (4 - u.subframe + b)));
    }
  }
  return static_cast<uint32_t>(p - out);
}

// The driver's buffer, as the feeder's sink. The lock is held for one
// non-blocking write only.
class UacSink final : public OutputSink {
 public:
  SinkWrite write(const int16_t* stereo, const uint32_t frames) override {
    static uint8_t dev[kFeedFrames * 2 * 4];
    const uint32_t len = toDevice(stereo, frames, dev);
    DevLock lock(Who::Feeder);
    if (!(u.uac && u.streamStarted && !u.suspended)) return SinkWrite::Inactive;
    const esp_err_t err = uac_host_device_write(u.uac, dev, len, 0);
    if (err == ESP_OK) return SinkWrite::Ok;
    if (err == ESP_ERR_INVALID_STATE || err == ESP_ERR_INVALID_ARG) return SinkWrite::Inactive;
    return SinkWrite::Full;
  }
};

// Moves sound from the ring to the driver's buffer, 5 ms at a time
// (Output::feedStep). It never waits while holding devMutex: a write that
// does not fit (the driver's 150 ms buffer is full, the normal state) is
// offered again after a short sleep with the lock released, so volume
// changes, pause and resume get the device within a millisecond or two.
// (Until c.8.1 it held the lock through a blocking write and retook it at
// once; the lower-priority control task never got in while sound was
// playing.) It sleeps on every step that did not move sound, so it cannot
// spin when there is no stream (until c.8.3 it did, and emptied the ring as
// fast as the decoder filled it).
void feederTask(void*) {
  static UacSink sink;
  Output& out = Output::get();
  unsigned long dryFrom = 0;
  for (;;) {
    // Let the control task and the decode task (volume, pause, resume) go first.
    for (int i = 0; i < 20 && g_lockWaiters.load() > 0; i++) vTaskDelay(1);
    u.feederBusy = true;
    // The earbuds route has its own feeder (one reader of the ring at a time).
    const FeedStep step = (u.borrowed.load() || out.route() != OutputRoute::Usb) ? FeedStep::Idle : out.feedStep(sink);
    u.feederBusy = false;
    if (step != FeedStep::Dry && step != FeedStep::Idle && u.starved.exchange(false)) {
      // Sound again after the ring ran empty while playing: the decoder was behind.
      out.countUnderrun();
      if (dryFrom) g_dryMs.fetch_add(static_cast<uint32_t>(millis() - dryFrom));
      dryFrom = 0;
    }
    switch (step) {
      case FeedStep::Sent:
        break;  // straight on: more may fit
      case FeedStep::Full:
        g_writeRetries.fetch_add(1);
        vTaskDelay(pdMS_TO_TICKS(2));  // the driver's buffer drains 1 ms of sound per millisecond
        break;
      case FeedStep::Dry:
        if (!u.starved.exchange(true)) dryFrom = millis();
        vTaskDelay(pdMS_TO_TICKS(2));
        break;
      case FeedStep::Inactive:
        g_writeDrops.fetch_add(1);
        vTaskDelay(pdMS_TO_TICKS(5));
        break;
      case FeedStep::Idle:
        u.starved = false;
        dryFrom = 0;
        vTaskDelay(pdMS_TO_TICKS(5));
        break;
    }
  }
}

void platformWait(const uint32_t ms) { vTaskDelay(pdMS_TO_TICKS(ms)); }

// c.9.7: the USB host's own tasks on core 0 with their stacks in PSRAM, internal RAM only when PSRAM has none (they
// make no flash or NVS calls: their work is USB transfers and the ring; FlashStackGuard would cover one anyway). The
// earbuds' feeder (le_feed) has run this way since c.9.2. Never deleted, so the caps-allocated stack is never freed.
bool createUsbTask(TaskFunction_t fn, const char* name, const uint32_t stack, const UBaseType_t prio) {
  if (xTaskCreatePinnedToCoreWithCaps(fn, name, stack, nullptr, prio, nullptr, 0,
                                      MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) == pdPASS)
    return true;
  return xTaskCreatePinnedToCore(fn, name, stack, nullptr, prio, nullptr, 0) == pdPASS;
}

// Sound the driver holds and has not sent yet (the earbuds route: its FIFO and queued frames).
uint32_t platformQueuedMs() {
  if (Output::get().route() == OutputRoute::LeAudio) return Output::get().leQueuedMs();
  DevLock lock;
  if (!u.uac || !u.streamStarted || u.suspended || u.streamRate == 0) return 0;
  size_t bytes = 0;
  if (uac_host_crossink_tx_queued(u.uac, &bytes) != ESP_OK) return 0;
  const uint32_t frameBytes = static_cast<uint32_t>(u.channels) * u.subframe;
  return static_cast<uint32_t>(static_cast<uint64_t>(bytes) * 1000 /
                               (std::max<uint32_t>(1, frameBytes) * u.streamRate));
}

}  // namespace

bool Output::start() {
  if (route_.load() == OutputRoute::LeAudio) return leStart();
  return startUsb();
}

bool Output::startUsb() {
  if (started_.exchange(true)) {
    SpinLock::Guard guard(g_statusLock);
    return g_status.state != OutputState::Failed;
  }
  allocRing();
  // c.9.5: what the USB host starts with (the owner saw a crash on the switch to USB-C in c.9.3; no log of it).
  // c.9.7: its own three task stacks are in PSRAM (14 KB of internal RAM back) and the UAC driver's ring buffer too
  // (lib/UsbHostUac: 28.8 KB, more than the largest internal block left next to the earbuds' radio); what stays
  // internal is the DMA memory (transfer buffers, descriptor and frame lists), the UAC driver's 4 KB task and the
  // library's interrupt. Below kUsbMinInternal free (or a largest block under kUsbMinBlock) the host is not started:
  // the card says so, instead of the start running the heap dry next to the radio (serial is gone once it starts, so
  // the route trace on the SD card records it).
  constexpr size_t kUsbMinInternal = 20 * 1024;
  constexpr size_t kUsbMinBlock = 8 * 1024;
  const size_t freeIn = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
  const size_t largestIn = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
  log::trace("USB host starting: internal RAM free %u, largest %u%s", static_cast<unsigned>(freeIn),
             static_cast<unsigned>(largestIn),
             Engine::decoderStackInPsram()
                 ? "; the decoder's stack is in PSRAM since the earbuds route (until a restart)"
                 : "");
  if (freeIn < kUsbMinInternal || largestIn < kUsbMinBlock) {
    log::trace("USB host NOT started: %u bytes of internal RAM free (largest %u), %u (%u) needed",
               static_cast<unsigned>(freeIn), static_cast<unsigned>(largestIn), static_cast<unsigned>(kUsbMinInternal),
               static_cast<unsigned>(kUsbMinBlock));
    started_ = false;  // a later start (after memory came back) tries again
    SpinLock::Guard guard(g_statusLock);
    g_status.state = OutputState::Failed;
    bumpStatus();
    return false;
  }
  u.devMutex = devMutex();
  if (!g_prevLogVprintf) {
    g_prevLogVprintf = esp_log_set_vprintf(usbLogCapture);
    for (const char* tag : {"ENUM", "HUB", "USBH", "HCD DWC", "USB HOST", "usb_phy", "EXT_HUB", "EXT_PORT"}) {
      esp_log_level_set(tag, ESP_LOG_WARN);
    }
  }
  usb_host_config_t hostConfig = {};
  hostConfig.skip_phy_setup = false;  // the library moves the internal PHY from USB-Serial-JTAG to OTG
  hostConfig.root_port_unpowered = false;
  hostConfig.intr_flags = ESP_INTR_FLAG_LEVEL1;
#if CONFIG_USB_HOST_ENABLE_ENUM_FILTER_CALLBACK
  hostConfig.enum_filter_cb = acceptEveryDevice;
#endif
  esp_err_t err = usb_host_install(&hostConfig);
  if (err == ESP_OK && !createUsbTask(libTask, "usb_lib", 4096, 5)) {
    err = ESP_ERR_NO_MEM;  // c.9.5: a task that cannot be made is a failed start, not a half-running host
    usb_host_uninstall();
  }
  if (err == ESP_OK) {
    usb_host_client_config_t clientConfig = {};
    clientConfig.is_synchronous = false;
    clientConfig.max_num_event_msg = 8;
    clientConfig.async.client_event_callback = clientEvent;
    clientConfig.async.callback_arg = nullptr;
    err = usb_host_client_register(&clientConfig, &u.client);
  }
  if (err == ESP_OK) {
    uac_host_driver_config_t uacConfig = {};
    uacConfig.create_background_task = true;
    uacConfig.task_priority = 5;
    uacConfig.stack_size = 4096;
    uacConfig.core_id = 0;
    uacConfig.callback = uacDriverEvent;
    uacConfig.callback_arg = nullptr;
    err = uac_host_install(&uacConfig);
  }
  if (err != ESP_OK) {
    log::trace("USB host failed to start: %s", esp_err_to_name(err));
    SpinLock::Guard guard(g_statusLock);
    g_status.state = OutputState::Failed;
    bumpStatus();
    return false;
  }
  {
    SpinLock::Guard guard(g_statusLock);
    g_status.state = OutputState::NoDevice;
    bumpStatus();
  }
  const bool tasksOk =
      createUsbTask(controlTask, "usb_audio", 6144, 4) && createUsbTask(feederTask, "audio_feed", 4096, 6);
  if (!tasksOk) {
    log::trace("USB host: the audio tasks could not be made (internal RAM free %u)",
               static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)));
    SpinLock::Guard guard(g_statusLock);
    g_status.state = OutputState::Failed;
    bumpStatus();
    return false;
  }
  log::trace("USB host started (control limit %d bytes) | internal RAM free %u, largest %u",
             crossink_usb_host_ctrl_max > 0 ? crossink_usb_host_ctrl_max : CONFIG_USB_HOST_CONTROL_TRANSFER_MAX_SIZE,
             static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
             static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)));
  return true;
}

bool Output::openStream(const uint32_t rate) {
  if (route_.load() == OutputRoute::LeAudio) return leOpenStream(rate);
  if (!started_) return false;
  DevLock lock;
  if (!u.uac || u.borrowed) return false;
  if (u.streamStarted && u.streamRate == rate) return true;
  if (u.streamStarted) {
    uac_host_device_stop(u.uac);
    u.streamStarted = false;
  }
  uac_host_stream_config_t cfg = {};
  cfg.channels = u.channels;
  cfg.bit_resolution = u.bits;
  cfg.sample_freq = rate;
  cfg.flags = FLAG_STREAM_SUSPEND_AFTER_START;  // set the level before any sound
  const unsigned long t0 = millis();
  const esp_err_t err = uac_host_device_start(u.uac, &cfg);
  if (err != ESP_OK) {
    log::line("stream start %lu Hz failed: %s", static_cast<unsigned long>(rate), esp_err_to_name(err));
    return false;
  }
  if (u.hasMute) uac_host_device_set_mute(u.uac, false);  // some earphones power up muted
  const int vol = volume_.load();
  const esp_err_t volErr = uac_host_device_set_volume(u.uac, static_cast<uint8_t>(vol));
  u.volumeApplied = vol;
  u.streamStarted = true;
  u.suspended = true;
  u.streamRate = rate;
  // The driver sets the earphones' clock when the stream first runs
  // (resume), not here: setRunning() logs that result.
  g_clockLogged = false;
  log::line("stream %lu Hz ready in %lu ms, volume %d%% %s", static_cast<unsigned long>(rate), millis() - t0, vol,
            volErr == ESP_OK ? "ok" : esp_err_to_name(volErr));
  SpinLock::Guard guard(g_statusLock);
  g_status.streamRate = rate;
  bumpStatus();
  return true;
}

void Output::closeStream() {
  if (route_.load() == OutputRoute::LeAudio) {
    leSetRunning(false, 0);
    return;
  }
  setRunning(false, 0);
  {
    DevLock lock;
    if (u.uac && u.streamStarted) uac_host_device_stop(u.uac);
    u.streamStarted = false;
    u.suspended = true;
    u.streamRate = 0;
  }
  SpinLock::Guard guard(g_statusLock);
  g_status.streamRate = 0;
  bumpStatus();
}

bool Output::setRunning(const bool running, const uint32_t fadeMs) {
  if (route_.load() == OutputRoute::LeAudio) return leSetRunning(running, fadeMs);
  if (!started_) return false;
  if (running) {
    {
      DevLock lock;
      // No stream to run: say so. (Until c.8.3 this set "running" regardless,
      // and the feeder then emptied the ring into nothing: Audio Check's test
      // sound during a book, or earphones pulled out while the screen was
      // busy, ran the book forward in silence.)
      if (!u.uac || !u.streamStarted || u.borrowed.load()) return false;
      if (u.suspended) {
        const unsigned long t0 = millis();
        const esp_err_t err = uac_host_device_resume(u.uac);
        if (err != ESP_OK) {
          log::line("resume: %s", esp_err_to_name(err));
          return false;
        }
        u.suspended = false;
        if (!g_clockLogged) {
          g_clockLogged = true;
          uac_host_crossink_info_t ci = {};
          uac_host_crossink_get_info(u.uac, &ci);
          // "fixed": the clock cannot be set (it follows the alt setting); the read-back says what it runs at.
          log::line("stream running at %lu Hz in %lu ms: clock %s, reads %lu Hz",
                    static_cast<unsigned long>(u.streamRate), millis() - t0,
                    ci.rate_set_err == ESP_OK                  ? "set"
                    : ci.rate_set_err == ESP_ERR_NOT_SUPPORTED ? "fixed"
                                                               : esp_err_to_name(ci.rate_set_err),
                    static_cast<unsigned long>(ci.rate_read));
        }
      }
    }
    u.starved = false;
    requestFade(true, fadeMs);
    running_ = true;
    return true;
  }
  if (running_.load() && fadeMs > 0) fadeOutAndDrain();
  running_ = false;
  {
    DevLock lock;
    if (u.uac && u.streamStarted && !u.suspended) {
      uac_host_device_suspend(u.uac);
      u.suspended = true;
    }
  }
  return true;
}

void Output::simPump() {}

void Output::flushRing() {
  if (route_.load() == OutputRoute::LeAudio) {
    leFlush();
    return;
  }
  running_ = false;
  for (int i = 0; i < 100 && u.feederBusy.load(); i++) vTaskDelay(pdMS_TO_TICKS(2));
  ring_.clear();
  noteFlush();  // the feeder drops the chunk it was holding
  {
    DevLock lock;
    if (u.uac && u.streamStarted && !u.suspended) {
      uac_host_device_suspend(u.uac);  // also drops what the driver still holds
      u.suspended = true;
    }
  }
}

void Output::setHooks(const UsbHooks* hooks) { u.hooks = hooks; }

void* Output::usbClient() const { return u.client; }

void* Output::outputHandle() const {
  DevLock lock;
  return u.uac;
}

void* Output::borrowOutput() {
  setRunning(false, 0);
  DevLock lock;
  if (u.uac && u.streamStarted) uac_host_device_stop(u.uac);
  u.streamStarted = false;
  u.suspended = true;
  u.streamRate = 0;
  u.borrowed = true;
  return u.uac;
}

void Output::giveBack() {
  DevLock lock;
  u.borrowed = false;
  u.volumeApplied = -1;
}

#endif  // CROSSFADE_AUDIO_USB

}  // namespace audio

#endif  // CROSSFADE_AUDIO
