#include "AudioConfig.h"

#if CROSSFADE_AUDIO && CROSSFADE_AUDIO_LE

#include "LeLc3.h"

#include <Arduino.h>
#include <lc3.h>

#include <atomic>
#include <cmath>
#include <cstdlib>

#include "AudioLog.h"

#if CROSSFADE_AUDIO_USB
#include <HalPowerManager.h>
#include <esp_cpu.h>
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/idf_additions.h>
#include <freertos/task.h>
#endif

namespace audio {

namespace {
constexpr int kDtUs = 10000;

void* stateAlloc(const size_t n, const bool internal) {
#if CROSSFADE_AUDIO_USB
  // Internal RAM first: the encoder reads and writes its state every frame (PSRAM would cost time).
  void* p = internal ? heap_caps_malloc(n, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) : nullptr;
  return p ? p : heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
  (void)internal;
  return std::malloc(n);
#endif
}
}  // namespace

uint32_t Lc3Encoder::stateBytes() { return lc3_encoder_size(kDtUs, le::kRate); }

Lc3Encoder::~Lc3Encoder() {
  for (auto* m : mem_) std::free(m);  // heap_caps_malloc memory is released by free() on the ESP32
}

void Lc3Encoder::release() {
  for (int i = 0; i < le::kLanes; i++) {
    enc_[i] = nullptr;
    std::free(mem_[i]);
    mem_[i] = nullptr;
  }
}

bool Lc3Encoder::init(const bool internal) {
  if (ready()) return true;
  const unsigned size = lc3_encoder_size(kDtUs, le::kRate);
  for (int i = 0; i < le::kLanes; i++) {
    mem_[i] = size ? stateAlloc(size, internal) : nullptr;
    enc_[i] = mem_[i] ? static_cast<void*>(lc3_setup_encoder(kDtUs, le::kRate, 0, mem_[i])) : nullptr;
    if (!enc_[i]) {
      for (int j = 0; j <= i; j++) {
        std::free(mem_[j]);
        mem_[j] = nullptr;
        enc_[j] = nullptr;
      }
      return false;
    }
  }
  return true;
}

bool Lc3Encoder::encode(const int lane, const int16_t* pcm, uint8_t* out) {
  return encodeOctets(lane, pcm, out, le::kFrameOctets);
}

// c.9.4: any LC3 frame size the radio carries (LEA OCT 100 / 120 / 155); the encoder state does not depend on it.
bool Lc3Encoder::encodeOctets(const int lane, const int16_t* pcm, uint8_t* out, const int octets) {
  if (lane < 0 || lane >= le::kLanes || !enc_[lane] || octets < 20 || octets > le::kFrameOctetsMax) return false;
#if CROSSFADE_AUDIO_USB
  const uint32_t c0 = esp_cpu_get_cycle_count();
#endif
  const unsigned long t0 = micros();
  const int rc = lc3_encode(static_cast<lc3_encoder_t>(enc_[lane]), LC3_PCM_FORMAT_S16, pcm, 1, octets, out);
  const uint32_t us = static_cast<uint32_t>(micros() - t0);
#if CROSSFADE_AUDIO_USB
  const uint32_t cycles = esp_cpu_get_cycle_count() - c0;  // this core's own counter
  const int core = esp_cpu_get_core_id();
#else
  const uint32_t cycles = 0;
  const int core = 1;
#endif
  // c.9.3: a frame that took over 20 ms (2.8 ms is normal): the encoder lost its core for that long.
  if (us > 20000)
    log::line("encoder stall: lane %d frame took %lu.%02lu ms", lane, static_cast<unsigned long>(us / 1000),
              static_cast<unsigned long>(us % 1000 / 10));
  SpinLock::Guard guard(lock_);
  for (Timing* t : {&timing_, &lane_[lane], &window_.lane[lane]}) {
    if (t->frames == 0 || us < t->minUs) t->minUs = us;
    if (us > t->maxUs) t->maxUs = us;
    t->sumUs += us;
    t->sumCycles += cycles;
    t->frames++;
  }
  window_.coreUs[core & 1] += us;
  return rc == 0;
}

#if CROSSFADE_AUDIO_USB
namespace {
// ENC SPLIT: the helper task on core 0 encodes lane 1 of the block the encoder task (core 1) hands it.
struct PairJob {
  Lc3Encoder* enc = nullptr;
  const int16_t* pcm = nullptr;
  uint8_t* out = nullptr;
  int octets = 0;
  bool ok = false;
  TaskHandle_t waiter = nullptr;
  std::atomic<uint32_t> asked{0}, done{0};  // c.9.4 review: a job is finished only when done == asked
};
PairJob s_job;
std::atomic<TaskHandle_t> s_helper{nullptr};
bool s_helperInternal = false;
// 5j: one maker or stopper of the helper at a time (a stream start or stop against a LEA ENC command).
std::atomic<bool> s_helperBusy{false};

void helperTask(void*) {
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    const uint32_t n = s_job.asked.load(std::memory_order_acquire);
    if (n == s_job.done.load(std::memory_order_relaxed)) continue;  // a stray notification: no job
    s_job.ok = s_job.enc->encodeOctets(1, s_job.pcm, s_job.out, s_job.octets);
    s_job.done.store(n, std::memory_order_release);
    xTaskNotifyGive(s_job.waiter);
  }
}
}  // namespace
#endif

void Lc3Encoder::encodePair(const int16_t* pcm0, uint8_t* out0, bool& ok0, const int16_t* pcm1, uint8_t* out1,
                            bool& ok1, const int octets) {
#if CROSSFADE_AUDIO_USB
  const TaskHandle_t helper = s_helper.load();
  if (split_.load() && helper) {
    s_job.enc = this;
    s_job.pcm = pcm1;
    s_job.out = out1;
    s_job.octets = octets;
    s_job.ok = false;
    s_job.waiter = xTaskGetCurrentTaskHandle();
    const uint32_t n = s_job.asked.load(std::memory_order_relaxed) + 1;
    s_job.asked.store(n, std::memory_order_release);
    xTaskNotifyGive(helper);                    // lane 1 on core 0 ...
    ok0 = encodeOctets(0, pcm0, out0, octets);  // ... while lane 0 runs here
    // c.9.4 review: wait for this job's own "done" (a stray notification does not end the wait); the helper's buffers
    // and lane 1's state are its own until then. The helper is deleted only after the encoder task is (5j,
    // stopHelper), so the wait ends; a stuck one is said once.
    uint32_t waitedMs = 0;
    static bool saidStuck = false;
    while (s_job.done.load(std::memory_order_acquire) != n) {
      if (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(100)) == 0) waitedMs += 100;
      if (waitedMs >= 1000 && !saidStuck) {
        saidStuck = true;
        log::line("encoder: the core-0 helper has not finished lane 1 for %lu ms", static_cast<unsigned long>(waitedMs));
      }
    }
    ok1 = s_job.ok;
    return;
  }
#endif
  ok0 = encodeOctets(0, pcm0, out0, octets);
  ok1 = encodeOctets(1, pcm1, out1, octets);
}

bool Lc3Encoder::pairsInParallel() const {
#if CROSSFADE_AUDIO_USB
  return split_.load() && s_helper.load() != nullptr;
#else
  return split_.load();  // host: the pair runs in turn, but through the same path (tests)
#endif
}

bool Lc3Encoder::setSplit(const bool split) {
#if CROSSFADE_AUDIO_USB
  if (split && !s_helper.load()) {
    if (s_helperBusy.exchange(true)) return false;  // being made or stopped elsewhere right now
    struct Done {
      ~Done() { s_helperBusy = false; }
    } done;
    if (s_helper.load()) {
      split_.store(true);
      return true;
    }
    // Core 0, priority 5: above the decoder (4, 2 s of ring to spare) and the CIS task (2, its timing is in the
    // controller's interrupts), below the feeder (6), NimBLE, esp_timer, the BT controller and IPC. Stack: internal
    // RAM when 16 KB stays free after it (as for the encoder task), else PSRAM.
    // 6t-2: PSRAM always, as the encoder task's own stack (6e: the same encode time either way), leaving internal
    // RAM for Wi-Fi beside the earbuds.
    constexpr uint32_t kStack = 8192;
    const bool internal = false;
    TaskHandle_t h = nullptr;
    BaseType_t ok = internal ? xTaskCreatePinnedToCore(helperTask, "le_lc3b", kStack, nullptr, 5, &h, 0) : pdFAIL;
    s_helperInternal = ok == pdPASS;
    if (ok != pdPASS)
      ok = xTaskCreatePinnedToCoreWithCaps(helperTask, "le_lc3b", kStack, nullptr, 5, &h, 0,
                                           MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (ok != pdPASS) return false;
    s_helper = h;
  }
#endif
  split_.store(split);
  return true;
}

bool Lc3Encoder::choose(const bool split) {
  choice_.store(split ? Choice::Split : Choice::One);
  if (setSplit(split)) return true;
  split_.store(false);
  return false;
}

bool Lc3Encoder::applyDefault() {
  const bool want = wantsSplit(choice_.load());
  if (setSplit(want)) return true;
  split_.store(false);
  return false;
}

void Lc3Encoder::stopHelper() {
#if CROSSFADE_AUDIO_USB
  while (s_helperBusy.exchange(true)) vTaskDelay(1);
  const TaskHandle_t h = s_helper.exchange(nullptr);
  if (h) {
    // It waits in ulTaskNotifyTake (no job is under way: the encoder task, the only one that gives it jobs, is gone)
    // and holds no lock there.
    if (s_helperInternal)
      vTaskDelete(h);
    else
      vTaskDeleteWithCaps(h);
    s_helperInternal = false;
  }
  s_helperBusy = false;
#endif
}

bool Lc3Encoder::helperRunning() {
#if CROSSFADE_AUDIO_USB
  return s_helper.load() != nullptr;
#else
  return false;
#endif
}

bool Lc3Encoder::helperStackInternal() {
#if CROSSFADE_AUDIO_USB
  return s_helperInternal;
#else
  return false;
#endif
}

void Lc3Encoder::takeWindow(Window& out) {
  SpinLock::Guard guard(lock_);
  out = window_;
  window_ = Window{};
}

void Lc3Encoder::benchSignal(const int kind, const uint32_t frame, int16_t* pcm) {
  // Deterministic: a 32-bit LCG for the noise, restarted with frame 0.
  static uint32_t lcg = 1;
  static float b0 = 0, b1 = 0, b2 = 0;
  if (frame == 0) {
    lcg = 1;
    b0 = b1 = b2 = 0;
  }
  constexpr float kTwoPi = 6.28318530718f;
  for (int i = 0; i < le::kFrameSamples; i++) {
    const float t = static_cast<float>((frame * le::kFrameSamples + i) % (le::kRate * 10)) / le::kRate;
    float v;
    if (kind == 0) {
      v = 0.1f * sinf(kTwoPi * 440.0f * t);  // Build B: 440 Hz at -20 dBFS
    } else {
      lcg = lcg * 1664525u + 1013904223u;
      const float w = (static_cast<float>(lcg >> 8) / 8388608.0f - 1.0f) * 1.7f;  // about unit variance
      b0 = 0.99765f * b0 + w * 0.0990460f;
      b1 = 0.96300f * b1 + w * 0.2965164f;
      b2 = 0.57000f * b2 + w * 1.0526913f;
      const float pink = (b0 + b1 + b2 + w * 0.1848f) * 0.05f;
      const float env = 0.5f + 0.5f * sinf(kTwoPi * 4.0f * t);  // syllables
      const float voiced = sinf(kTwoPi * 140.0f * t) + 0.5f * sinf(kTwoPi * 280.0f * t) +
                           0.3f * sinf(kTwoPi * 700.0f * t) + 0.2f * sinf(kTwoPi * 1200.0f * t) +
                           0.1f * sinf(kTwoPi * 2500.0f * t);
      v = env * (0.075f * voiced + 0.3f * pink);
    }
    const float s = v * 32767.0f;
    pcm[i] = static_cast<int16_t>(s > 32767.0f ? 32767 : s < -32767.0f ? -32767 : s);
  }
}

#if CROSSFADE_AUDIO_USB
namespace {
void runBench() {
  HalPowerManager::Lock fullSpeed;  // 240 MHz, as while playing (idle, the reader drops to 80 MHz)
  const unsigned size = lc3_encoder_size(kDtUs, le::kRate);
  void* mem = heap_caps_malloc(size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  const bool stateInternal = mem != nullptr;
  if (!mem) mem = heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!mem) {
    log::line("encoder bench: no memory for an encoder state");
    return;
  }
  int16_t pcm[le::kFrameSamples];
  uint8_t out[le::kFrameOctets];
  uint32_t avgUs[2] = {}, maxUs[2] = {}, mhz[2] = {};
  for (int kind = 0; kind < 2; kind++) {
    lc3_encoder_t enc = lc3_setup_encoder(kDtUs, le::kRate, 0, mem);
    uint64_t sumUs = 0, sumCycles = 0;
    for (uint32_t f = 0; f < 320; f++) {
      Lc3Encoder::benchSignal(kind, f, pcm);
      const uint32_t c0 = esp_cpu_get_cycle_count();
      const unsigned long t0 = micros();
      lc3_encode(enc, LC3_PCM_FORMAT_S16, pcm, 1, le::kFrameOctets, out);
      const uint32_t us = static_cast<uint32_t>(micros() - t0);
      const uint32_t cycles = esp_cpu_get_cycle_count() - c0;
      if (f < 20) continue;  // warm-up: caches, the encoder's history
      sumUs += us;
      sumCycles += cycles;
      if (us > maxUs[kind]) maxUs[kind] = us;
    }
    avgUs[kind] = static_cast<uint32_t>(sumUs / 300);
    mhz[kind] = sumUs ? static_cast<uint32_t>(sumCycles / sumUs) : 0;
  }
  free(mem);
  log::line(
      "encoder bench (core 1, priority 5, state in %s, stack in internal RAM): 440 Hz -20 dBFS tone avg "
      "%lu.%02lu max %lu.%02lu ms (%lu MHz); speech-like avg %lu.%02lu max %lu.%02lu ms (%lu MHz). Build B "
      "measured 2.78 ms on its tone",
      stateInternal ? "internal RAM" : "PSRAM", static_cast<unsigned long>(avgUs[0] / 1000),
      static_cast<unsigned long>(avgUs[0] % 1000 / 10), static_cast<unsigned long>(maxUs[0] / 1000),
      static_cast<unsigned long>(maxUs[0] % 1000 / 10), static_cast<unsigned long>(mhz[0]),
      static_cast<unsigned long>(avgUs[1] / 1000), static_cast<unsigned long>(avgUs[1] % 1000 / 10),
      static_cast<unsigned long>(maxUs[1] / 1000), static_cast<unsigned long>(maxUs[1] % 1000 / 10),
      static_cast<unsigned long>(mhz[1]));
}

void benchTask(void*) {
  runBench();  // its locals (the CPU lock among them) end before the task does: vTaskDelete does not unwind
  vTaskDelete(nullptr);
}
}  // namespace
#endif

void Lc3Encoder::bench() {
#if CROSSFADE_AUDIO_USB
  // The encoder task's setting: core 1, priority 5, an internal stack (a PSRAM stack would not be comparable).
  if (xTaskCreatePinnedToCore(benchTask, "lc3bench", 8192, nullptr, 5, nullptr, 1) != pdPASS)
    log::line("encoder bench: no internal RAM for its 8 KB stack");
#else
  log::line("encoder bench: on the Picco only");
#endif
}

void Lc3Encoder::takeLaneTiming(const int lane, Timing& out) {
  out = Timing{};
  if (lane < 0 || lane >= le::kLanes) return;
  SpinLock::Guard guard(lock_);
  out = lane_[lane];
  lane_[lane] = Timing{};
}

void Lc3Encoder::takeTiming(Timing& out) {
  SpinLock::Guard guard(lock_);
  out = timing_;
  timing_ = Timing{};
}

}  // namespace audio

#endif  // CROSSFADE_AUDIO && CROSSFADE_AUDIO_LE
