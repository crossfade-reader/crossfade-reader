#include "AudioConfig.h"

#if CROSSFADE_AUDIO

#include <Arduino.h>
#include <AudioCore.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <new>

#include "AudioEngine.h"
#include "AudioLock.h"
#include "AudioLog.h"
#include "AudioOutput.h"
#include "HalAudioFile.h"
#include "RadioSource.h"

#ifndef SIMULATOR
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/idf_additions.h>
#include <freertos/task.h>
#endif

namespace audio {

namespace {
std::atomic<uint32_t> g_strainMs{0};
std::atomic<bool> g_strained{false};
}  // namespace

void noteStrain() {
  g_strainMs.store(static_cast<uint32_t>(millis()));
  g_strained.store(true);
}

uint32_t sinceStrainMs() {
  return g_strained.load() ? static_cast<uint32_t>(millis()) - g_strainMs.load() : 0xFFFFFFFFu;
}


namespace {

constexpr size_t kPathMax = 256;
constexpr int kChunkFrames = 1152;
constexpr int kTableSize = 160;  // entries: one per file / rate / speed change still in the ring (addEntry)
// Chunks decoded per pump() before commands are looked at again (about 0.2 s
// of sound): a decoder that is behind must still hear pause, seek and stop.
constexpr int kChunksPerPump = 8;
constexpr unsigned long kLoadLogMs = 30000;

// Settings › Sound "Play a test sound": two soft tones, -20 dBFS, 1.6 s.
class ToneDecoder final : public Decoder {
 public:
  bool open(AudioFile*) override {
    frame_ = 0;
    return true;
  }
  int decode(int16_t* out, const int maxFrames) override {
    const uint32_t total = kRate * 16 / 10;
    int n = 0;
    while (n < maxFrames && frame_ < total) {
      const float t = static_cast<float>(frame_) / kRate;
      const float freq = frame_ < total / 2 ? 523.25f : 659.25f;
      const uint32_t inHalf = frame_ % (total / 2);
      float env = 1.0f;
      const uint32_t ramp = kRate / 50;
      if (inHalf < ramp) env = static_cast<float>(inHalf) / ramp;
      if (total / 2 - inHalf < ramp) env = static_cast<float>(total / 2 - inHalf) / ramp;
      const int16_t s = static_cast<int16_t>(sinf(6.2831853f * freq * t) * 3277.0f * env);  // -20 dBFS
      out[2 * n] = s;
      out[2 * n + 1] = s;
      n++;
      frame_++;
    }
    return n;
  }
  uint32_t sampleRate() const override { return kRate; }
  uint8_t channels() const override { return 2; }
  bool seekMs(const uint32_t ms) override {
    frame_ = static_cast<uint32_t>(static_cast<uint64_t>(ms) * kRate / 1000);
    return true;
  }
  uint32_t positionMs() const override { return static_cast<uint32_t>(static_cast<uint64_t>(frame_) * 1000 / kRate); }
  uint32_t durationMs() const override { return 1600; }

 private:
  static constexpr uint32_t kRate = 48000;
  uint32_t frame_ = 0;
};

struct TableEntry {
  uint32_t writeEnd;  // ring bytes written in total after this chunk
  uint32_t serial;
  uint32_t srcMsEnd;  // file position at the end of this chunk
  uint32_t outRate;
  uint16_t speedX100;
  uint32_t durationMs;
};

// --- Shared between the main task and the decode task (g_lock). ---
struct Shared {
  bool playCmd = false;
  char playPath[kPathMax] = {};
  uint32_t playStartMs = 0;
  float playSpeed = 1.0f;
  bool playRunning = true;
  uint32_t playSerial = 0;
  bool nextCmd = false;
  char nextPath[kPathMax] = {};
  bool pauseCmd = false;
  bool resumeCmd = false;
  bool stopCmd = false;
  bool seekCmd = false;
  uint32_t seekMs = 0;
  bool speedCmd = false;
  float speed = 1.0f;
  uint32_t pauseAtMs = 0;  // when pause() was asked (for the log)
  // Reported by the decode task.
  TableEntry table[kTableSize] = {};
  int tableCount = 0;
  int tableHead = 0;  // next slot to write
  uint32_t written = 0;
  // Where playback is while the table is empty: after play(), a seek, a speed
  // change or a new stream, until the first chunk is decoded (or for good,
  // when the file or the output would not start).
  uint32_t pendingMs = 0;
  uint32_t pendingSerial = 0;
  bool stalled = false;  // the output would not run: stopped without an error
  bool loaded = false;
  bool inputDone = false;
  bool ended = false;
  bool failed = false;
  bool wantRunning = false;
  uint32_t fileRate = 0;
  uint32_t outRate = 0;
  char error[64] = {};
};

SpinLock g_lock;
#ifndef SIMULATOR
// c.9.2: in PSRAM on the Picco (4.5 KB of internal RAM back): the main task and the decode task share it under
// g_lock; no interrupt touches it. Made at start, before setup() (the PSRAM heap is up by then).
Shared& makeShared() {
  void* p = heap_caps_malloc(sizeof(Shared), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!p) p = malloc(sizeof(Shared));
  return *new (p) Shared();
}
Shared& g_shared = makeShared();
#else
Shared g_shared;
#endif
uint32_t g_serialCounter = 0;  // main task

// --- Decode task only. ---
struct Decode {
  Decoder* dec = nullptr;
  bool tone = false;
  HalAudioFile file;
  Pipeline pipe;
  uint32_t serial = 0;
  uint32_t outRate = 0;
  float speed = 1.0f;
  bool inputDone = true;
  char next[kPathMax] = {};
  bool drainForRate = false;  // the next file needs another rate: wait for the ring to empty
  uint32_t pendingRate = 0;
  bool running = false;
  int16_t buf[kChunkFrames * 2];
};

Decode* g_dec = nullptr;
bool g_begun = false;

void closeDecoder(Decode& d) {
  if (d.dec) {
    if (d.tone) {
      delete d.dec;
    } else {
      destroyDecoder(d.dec);
    }
  }
  d.dec = nullptr;
  d.tone = false;
  d.file.close();
}

void setError(const char* text) {
  SpinLock::Guard guard(g_lock);
  g_shared.failed = true;
  strncpy(g_shared.error, text, sizeof(g_shared.error) - 1);
}

// Opens `path` (seeking to startMs) as the decoder; false on failure.
bool openFile(Decode& d, const char* path, const uint32_t startMs) {
  closeDecoder(d);
  const unsigned long t0 = millis();
  if (strncmp(path, "tone:", 5) == 0) {
    d.dec = new (std::nothrow) ToneDecoder();
    d.tone = true;
    if (!d.dec || !d.dec->open(nullptr)) return false;
  } else if (strncmp(path, "radio:", 6) == 0) {
    // 6t-8 test: a live AAC stream from the source the Wi-Fi test set (audio/RadioSource.h). No file, no length.
    const bool mp3 = strcmp(path + 6, "mp3") == 0;
    d.dec = mp3 ? newMp3StreamDecoder() : newAdtsStreamDecoder();
    const bool opened = d.dec && d.dec->open(radioSource());
    log::line("decoder open (%s stream)%s", mp3 ? "MP3" : "AAC", opened ? "" : " FAILED");
    if (!opened) {
      closeDecoder(d);
      return false;
    }
  } else {
    const Format fmt = formatFromPath(path);
    if (fmt == Format::Unknown) {
      log::line("not an audio file: %s", path);
      return false;
    }
    if (!formatSupported(fmt)) {
      log::line("unsupported format in this build (no AAC decoder): %s", path);
      return false;
    }
    if (!d.file.open(path)) {
      log::line("cannot open %s", path);
      return false;
    }
    // What the decoder takes: the heaps before and after it is made and has decoded its first frame, and how much
    // it asked the AudioCore allocator for (PSRAM on the device). Other tasks' allocations in between show too.
    const AllocTotals asked0 = allocTotals();
#ifndef SIMULATOR
    const size_t int0 = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    const size_t ps0 = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
#endif
    d.dec = makeDecoder(fmt);
    const bool opened = d.dec && d.dec->open(&d.file);
    const AllocTotals asked1 = allocTotals();
#ifndef SIMULATOR
    log::line("decoder open (%s)%s: internal RAM free %u -> %u, PSRAM free %u -> %u, asked for %u bytes in %u blocks",
              decoderName(fmt), opened ? "" : " FAILED", static_cast<unsigned>(int0),
              static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)), static_cast<unsigned>(ps0),
              static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)),
              static_cast<unsigned>(asked1.bytes - asked0.bytes), static_cast<unsigned>(asked1.blocks - asked0.blocks));
#else
    log::line("decoder open (%s)%s: asked for %u bytes in %u blocks", decoderName(fmt), opened ? "" : " FAILED",
              static_cast<unsigned>(asked1.bytes - asked0.bytes), static_cast<unsigned>(asked1.blocks - asked0.blocks));
#endif
    if (!opened) {
      log::line("cannot decode %s", path);
      closeDecoder(d);
      return false;
    }
  }
  if (startMs > 0) d.dec->seekMs(startMs);
  log::line("open %s: %lu Hz %u ch, %lu ms long, at %lu ms (%lu ms)", path,
            static_cast<unsigned long>(d.dec->sampleRate()), d.dec->channels(),
            static_cast<unsigned long>(d.dec->durationMs()), static_cast<unsigned long>(startMs), millis() - t0);
  return true;
}

// The pipeline for the open decoder at the output rate it needs.
bool startPipeline(Decode& d, const uint32_t outRate) {
  if (!d.pipe.open(d.dec, outRate)) return false;
  d.pipe.setSpeed(d.speed);
  d.outRate = outRate;
  d.inputDone = false;
  SpinLock::Guard guard(g_lock);
  g_shared.fileRate = d.dec->sampleRate();
  g_shared.outRate = outRate;
  g_shared.loaded = true;
  g_shared.inputDone = false;
  g_shared.ended = false;
  return true;
}

// Empties the position table after a flush. `written` restarts level with
// what the output has played (its count never restarts), so the differences
// audible() and the end-of-file test take stay "bytes still to play". Until
// c.8.3 it restarted at 0 against a count that only grew: positions were the
// decoder's (up to 2 s early), the end came 2 s early, and after ~3 hours of
// sound the sign flipped and positions read 0.
void resetTable(const uint32_t played, const uint32_t positionMs, const uint32_t serial) {
  SpinLock::Guard guard(g_lock);
  g_shared.tableCount = 0;
  g_shared.tableHead = 0;
  g_shared.written = played;
  g_shared.pendingMs = positionMs;
  g_shared.pendingSerial = serial;
}

void addEntry(const Decode& d, const uint32_t bytes) {
  SpinLock::Guard guard(g_lock);
  g_shared.written += bytes;
  // c.9.7: a chunk that goes on the stream of the newest entry (same file, rate and speed) extends that entry: the
  // position inside it is linear in the bytes still ahead, as it was chunk by chunk. A new entry only at a file, rate
  // or speed change, so the 8 s ring of the Picco (333 chunks) no longer outruns the 160 entries (an independent review
  // found it did: the next file was reported about 4 s early at every file's end).
  if (g_shared.tableCount > 0) {
    TableEntry& last = g_shared.table[(g_shared.tableHead - 1 + kTableSize) % kTableSize];
    const uint16_t speedX100 = static_cast<uint16_t>(lroundf(d.speed * 100.0f));
    if (last.serial == d.serial && last.outRate == d.outRate && last.speedX100 == speedX100) {
      last.writeEnd = g_shared.written;
      last.srcMsEnd = d.pipe.sourcePositionMs();
      last.durationMs = d.dec ? d.dec->durationMs() : 0;
      return;
    }
  }
  TableEntry& e = g_shared.table[g_shared.tableHead];
  e.writeEnd = g_shared.written;
  e.serial = d.serial;
  e.srcMsEnd = d.pipe.sourcePositionMs();
  e.outRate = d.outRate;
  e.speedX100 = static_cast<uint16_t>(lroundf(d.speed * 100.0f));
  e.durationMs = d.dec ? d.dec->durationMs() : 0;
  g_shared.tableHead = (g_shared.tableHead + 1) % kTableSize;
  g_shared.tableCount = std::min(kTableSize, g_shared.tableCount + 1);
}

// The audible position from the table: the first chunk not fully played.
// With an empty table it is where decoding will start. (g_lock held.)
void audible(const uint32_t played, EngineStatus& out) {
  const int count = g_shared.tableCount;
  if (count == 0) {
    out.serial = g_shared.pendingSerial;
    out.positionMs = g_shared.pendingMs;
    return;
  }
  const int oldest = (g_shared.tableHead - count + kTableSize) % kTableSize;
  for (int i = 0; i < count; i++) {
    const TableEntry& e = g_shared.table[(oldest + i) % kTableSize];
    const int32_t ahead = static_cast<int32_t>(e.writeEnd - played);
    if (ahead > 0 || i == count - 1) {
      const uint32_t aheadBytes = ahead > 0 ? static_cast<uint32_t>(ahead) : 0;
      const uint64_t aheadMs = static_cast<uint64_t>(aheadBytes / 4) * 1000 / std::max<uint32_t>(1, e.outRate);
      const uint64_t srcAhead = aheadMs * e.speedX100 / 100;
      out.serial = e.serial;
      out.positionMs = e.srcMsEnd > srcAhead ? static_cast<uint32_t>(e.srcMsEnd - srcAhead) : 0;
      out.durationMs = e.durationMs;
      return;
    }
  }
}

void handleCommands(Decode& d) {
  Shared cmd;
  {
    SpinLock::Guard guard(g_lock);
    if (!(g_shared.playCmd || g_shared.nextCmd || g_shared.pauseCmd || g_shared.resumeCmd || g_shared.stopCmd ||
          g_shared.seekCmd || g_shared.speedCmd)) {
      return;
    }
    cmd.playCmd = g_shared.playCmd;
    memcpy(cmd.playPath, g_shared.playPath, kPathMax);
    cmd.playStartMs = g_shared.playStartMs;
    cmd.playSpeed = g_shared.playSpeed;
    cmd.playRunning = g_shared.playRunning;
    cmd.playSerial = g_shared.playSerial;
    cmd.nextCmd = g_shared.nextCmd;
    memcpy(cmd.nextPath, g_shared.nextPath, kPathMax);
    cmd.pauseCmd = g_shared.pauseCmd;
    cmd.resumeCmd = g_shared.resumeCmd;
    cmd.stopCmd = g_shared.stopCmd;
    cmd.seekCmd = g_shared.seekCmd;
    cmd.seekMs = g_shared.seekMs;
    cmd.speedCmd = g_shared.speedCmd;
    cmd.speed = g_shared.speed;
    cmd.pauseAtMs = g_shared.pauseAtMs;
    g_shared.playCmd = g_shared.nextCmd = g_shared.pauseCmd = g_shared.resumeCmd = false;
    g_shared.stopCmd = g_shared.seekCmd = g_shared.speedCmd = false;
  }
  Output& out = Output::get();
  if (cmd.stopCmd) {
    out.flushRing();
    closeDecoder(d);
    d.inputDone = true;
    d.next[0] = '\0';
    d.running = false;
    resetTable(out.bytesPlayed(), 0, d.serial);
    {
      SpinLock::Guard guard(g_lock);
      g_shared.loaded = false;
      g_shared.ended = false;
      g_shared.inputDone = true;
    }
    log::line("stop");  // after the lock: logging inside it runs with interrupts off
  }
  if (cmd.playCmd) {
    out.flushRing();
    resetTable(out.bytesPlayed(), cmd.playStartMs, cmd.playSerial);
    {
      SpinLock::Guard guard(g_lock);
      g_shared.failed = false;
      g_shared.error[0] = '\0';
      g_shared.ended = false;
    }
    d.serial = cmd.playSerial;
    d.speed = cmd.playSpeed;
    d.next[0] = '\0';
    d.drainForRate = false;
    d.running = cmd.playRunning;
    // Earphones that are still being opened (just plugged in, or the host
    // only now started): wait a moment rather than fail.
    for (int i = 0; i < 100 && out.started() && !out.hasOutput(); i++) {
      if (i == 0) log::line("waiting for the earphones");
#ifndef SIMULATOR
      vTaskDelay(pdMS_TO_TICKS(20));
#endif
    }
    if (!openFile(d, cmd.playPath, cmd.playStartMs)) {
      setError("cannot open");
      d.inputDone = true;
      d.running = false;
    } else {
      const uint32_t rate = out.rateFor(d.dec->sampleRate());
      if (!out.openStream(rate)) {
        log::line("no output for %lu Hz", static_cast<unsigned long>(rate));
        setError("no output");
        closeDecoder(d);
        d.inputDone = true;
        d.running = false;
      } else if (!startPipeline(d, rate)) {
        setError("no memory");
        closeDecoder(d);
        d.inputDone = true;
        d.running = false;
      }
    }
  }
  if (cmd.nextCmd) {
    strncpy(d.next, cmd.nextPath, kPathMax - 1);
    d.next[kPathMax - 1] = '\0';
  }
  if (cmd.speedCmd && std::fabs(cmd.speed - d.speed) > 0.001f) {
    d.speed = cmd.speed;
    if (d.dec && !d.inputDone) {
      // Re-decode from what is audible now, so the new speed is heard at once.
      EngineStatus st;
      {
        const uint32_t played = out.bytesPlayed();
        SpinLock::Guard guard(g_lock);
        audible(played, st);
      }
      const bool wasRunning = d.running;
      out.flushRing();
      resetTable(out.bytesPlayed(), st.positionMs, st.serial);
      d.pipe.setSpeed(d.speed);
      d.pipe.seekMs(st.positionMs);
      if (wasRunning) d.running = true;
    }
  }
  if (cmd.seekCmd && d.dec) {
    out.flushRing();
    resetTable(out.bytesPlayed(), cmd.seekMs, d.serial);
    if (d.inputDone) {
      d.inputDone = false;
      SpinLock::Guard guard(g_lock);
      g_shared.inputDone = false;
      g_shared.ended = false;
    }
    d.pipe.seekMs(cmd.seekMs);
    log::line("seek %lu ms", static_cast<unsigned long>(cmd.seekMs));
  }
  if (cmd.pauseCmd) {
    d.running = false;
    const bool was = out.running();
    out.setRunning(false);
    if (was) {
      log::line("paused: silent %lu ms after the request (ring %lu bytes)", millis() - cmd.pauseAtMs,
                static_cast<unsigned long>(out.ring().available()));
    }
  }
  if (cmd.resumeCmd && d.dec) d.running = true;
}

// A gapless change to the queued next file. False when there is none.
bool advance(Decode& d) {
  if (!d.next[0]) return false;
  char path[kPathMax];
  memcpy(path, d.next, kPathMax);
  d.next[0] = '\0';
  if (!openFile(d, path, 0)) {
    setError("cannot open");
    return false;
  }
  d.serial++;
  const uint32_t rate = Output::get().rateFor(d.dec->sampleRate());
  if (rate != d.outRate) {
    // Let what is buffered play out, then restart the stream at the new rate.
    d.drainForRate = true;
    d.pendingRate = rate;
    return true;
  }
  if (!startPipeline(d, rate)) {
    setError("no memory");
    return false;
  }
  return true;
}

uint32_t g_lastUnderruns = 0;
unsigned long g_lastUnderrunLog = 0;

// Decode task: work against sound produced since `since` (for the log).
struct Load {
  uint64_t busyUs = 0;
  uint64_t audioUs = 0;
  uint32_t slowestUs = 0;
  unsigned long since = 0;
};
Load g_load;

}  // namespace

Engine& Engine::get() {
  static Engine engine;
  return engine;
}

#ifndef SIMULATOR
namespace {
void decodeTask(void*) {
  for (;;) {
    // Sleep when there was nothing to do; give way for a tick after work.
    // A decoder that is behind "works" on every pass, and without the tick
    // core 0's idle task never ran: the task watchdog restarts the Picco after 5 s.
    vTaskDelay(Engine::get().pump() ? 1 : pdMS_TO_TICKS(8));
    // 6j: this task's spare stack, logged when its low mark falls (checked every 20 s). A stack overflow was reported
    // in this task on 6 Dec at +18 dBm with the front light full; the figure shows how close ordinary playing comes.
    static uint32_t lastCheckMs = 0;
    static unsigned lowest = 0xFFFFFFFFu;
    const uint32_t nowMs = millis();
    if (nowMs - lastCheckMs >= 20000) {
      lastCheckMs = nowMs;
      const unsigned spare = static_cast<unsigned>(uxTaskGetStackHighWaterMark(nullptr));
      if (spare < lowest) {
        lowest = spare;
        log::line("decoder task spare stack %u of 16384 bytes (lowest so far)", spare);
      }
    }
  }
}
}  // namespace
#endif

namespace {
bool g_decStackPsram = false;
}
bool Engine::decoderStackInPsram() { return g_decStackPsram; }

void Engine::begin() {
  if (g_begun) return;
  g_begun = true;
  g_dec = new (std::nothrow) Decode();
  if (!g_dec) {
    log::line("no memory for the decoder state");
    return;
  }
#ifndef SIMULATOR
  // Core 0 (the main loop and the display run on core 1). The decoders keep
  // their large scratch on the heap; 16 KB covers the rest.
  // c.9.2: on the earbuds route the stack lives in PSRAM: the radio needs the
  // internal RAM (the task makes no flash or NVS calls). USB-C: as before.
  BaseType_t ok = pdFAIL;
  const bool earbuds = Output::get().route() == OutputRoute::LeAudio;
  if (earbuds)
    ok = xTaskCreatePinnedToCoreWithCaps(decodeTask, "audio_dec", 16384, nullptr, 4, nullptr, 0,
                                         MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (ok != pdPASS) xTaskCreatePinnedToCore(decodeTask, "audio_dec", 16384, nullptr, 4, nullptr, 0);
  g_decStackPsram = earbuds && ok == pdPASS;
  if (earbuds) {
    log::line("decoder task stack in %s", ok == pdPASS ? "PSRAM" : "internal RAM (no PSRAM free)");
    log::line("earbuds route on: internal RAM free %u, largest %u",
              static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
              static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)));
  }
#endif
}

uint32_t Engine::play(const char* path, const uint32_t startMs, const float speed, const bool running) {
  const uint32_t serial = ++g_serialCounter * 1000;  // room for 999 gapless changes
  SpinLock::Guard guard(g_lock);
  g_shared.playCmd = true;
  strncpy(g_shared.playPath, path, kPathMax - 1);
  g_shared.playPath[kPathMax - 1] = '\0';
  g_shared.playStartMs = startMs;
  g_shared.playSpeed = speed;
  g_shared.playRunning = running;
  g_shared.playSerial = serial;
  g_shared.nextCmd = false;
  g_shared.seekCmd = false;
  g_shared.speedCmd = false;
  g_shared.stopCmd = false;
  g_shared.pauseCmd = false;
  g_shared.resumeCmd = false;
  g_shared.loaded = true;  // until the decode task says otherwise
  g_shared.ended = false;
  g_shared.failed = false;
  g_shared.wantRunning = running;
  g_shared.stalled = false;
  g_shared.tableCount = 0;
  g_shared.tableHead = 0;
  g_shared.pendingMs = startMs;
  g_shared.pendingSerial = serial;
  return serial;
}

void Engine::setNext(const char* path) {
  SpinLock::Guard guard(g_lock);
  g_shared.nextCmd = true;
  strncpy(g_shared.nextPath, path ? path : "", kPathMax - 1);
  g_shared.nextPath[kPathMax - 1] = '\0';
}

void Engine::pause() {
  SpinLock::Guard guard(g_lock);
  g_shared.pauseAtMs = millis();
  g_shared.pauseCmd = true;
  g_shared.resumeCmd = false;
  g_shared.wantRunning = false;
}

void Engine::resume() {
  SpinLock::Guard guard(g_lock);
  g_shared.resumeCmd = true;
  g_shared.pauseCmd = false;
  g_shared.wantRunning = true;
  g_shared.stalled = false;
}

void Engine::stop() {
  SpinLock::Guard guard(g_lock);
  g_shared.stopCmd = true;
  g_shared.playCmd = false;
  g_shared.wantRunning = false;
  g_shared.loaded = false;
}

void Engine::seek(const uint32_t ms) {
  SpinLock::Guard guard(g_lock);
  g_shared.seekCmd = true;
  g_shared.seekMs = ms;
  // Report the target at once (the table is rebuilt from there), in the file
  // that was audible.
  if (g_shared.tableCount > 0) {
    g_shared.pendingSerial = g_shared.table[(g_shared.tableHead - 1 + kTableSize) % kTableSize].serial;
  }
  g_shared.pendingMs = ms;
  g_shared.tableCount = 0;
  g_shared.tableHead = 0;
}

void Engine::setSpeed(const float speed) {
  SpinLock::Guard guard(g_lock);
  g_shared.speedCmd = true;
  g_shared.speed = std::max(0.5f, std::min(3.0f, speed));
}

void Engine::status(EngineStatus& out) const {
  const uint32_t played = Output::get().bytesPlayed();
  SpinLock::Guard guard(g_lock);
  out = EngineStatus{};
  out.loaded = g_shared.loaded;
  out.running = g_shared.wantRunning && g_shared.loaded && !g_shared.ended;
  out.ended = g_shared.ended;
  out.failed = g_shared.failed;
  out.fileRate = g_shared.fileRate;
  out.outRate = g_shared.outRate;
  memcpy(out.error, g_shared.error, sizeof(out.error));
  out.stalled = g_shared.stalled;
  audible(played, out);
  // A command the decode task has not taken yet: report where it will go, not
  // what the old chunks still in the table say.
  if (g_shared.playCmd) {
    out.serial = g_shared.playSerial;
    out.positionMs = g_shared.playStartMs;
    out.durationMs = 0;
  } else if (g_shared.seekCmd) {
    out.positionMs = g_shared.seekMs;
  }
}

bool Engine::pump() {
  if (!g_dec) return false;
  Decode& d = *g_dec;
  Output& out = Output::get();
#ifdef SIMULATOR
  out.simPump();
#endif
  handleCommands(d);
  bool worked = false;

  // A different rate for the next file: wait for the old sound to play out
  // (paused, it waits too: the end of the old file is still to be heard).
  if (d.drainForRate) {
    uint32_t written;
    {
      SpinLock::Guard guard(g_lock);
      written = g_shared.written;
    }
    if (static_cast<int32_t>(written - out.bytesPlayed()) <= 0) {
      d.drainForRate = false;
      out.setRunning(false);  // the earphones play out what they hold of the old file
      out.flushRing();
      resetTable(out.bytesPlayed(), 0, d.serial);
      if (!out.openStream(d.pendingRate) || !startPipeline(d, d.pendingRate)) {
        setError("no output");
        closeDecoder(d);
        d.inputDone = true;
        d.running = false;
      }
      worked = true;
    }
  }

  // Fill the ring, a few chunks at a time: the caller comes straight back
  // while there is more to do, and commands are handled in between. (Until
  // c.8.1 this loop only ended with a full ring, so a decoder that could not
  // keep up never saw pause.)
  int chunks = 0;
  while (d.dec && !d.inputDone && !d.drainForRate && out.ring().space() >= kChunkFrames * 4 &&
         chunks < kChunksPerPump) {
    const unsigned long t0 = micros();
    const uint32_t io0 = d.file.ioUs();
    const int frames = d.pipe.pull(d.buf, kChunkFrames);
    if (frames > 0) {
      const uint32_t bytes = static_cast<uint32_t>(frames) * 4;
      out.ring().write(d.buf, bytes);
      addEntry(d, bytes);
      worked = true;
      chunks++;
      // How hard the decoder works: time per chunk against the sound it made.
      const uint32_t us = static_cast<uint32_t>(micros() - t0);
      g_load.busyUs += us;
      g_load.audioUs += static_cast<uint64_t>(frames) * 1000000ULL / std::max<uint32_t>(1, d.outRate);
      if (us > g_load.slowestUs) g_load.slowestUs = us;
      // c.9.3: a chunk that took over 100 ms (24 ms of sound at 48 kHz): how much of it was waiting for the card.
      if (us > 100000) noteStrain();  // 7a-20
      if (us > 100000)
        log::line("slow decode chunk: %lu ms, of which %lu ms in SD reads and seeks (ring %lu ms)",
                  static_cast<unsigned long>(us / 1000), static_cast<unsigned long>((d.file.ioUs() - io0) / 1000),
                  static_cast<unsigned long>(static_cast<uint64_t>(out.ring().available()) * 1000 /
                                             (4ULL * std::max<uint32_t>(1, d.outRate))));
      continue;
    }
    if (frames < 0) log::line("decode error at %lu ms", static_cast<unsigned long>(d.pipe.sourcePositionMs()));
    if (advance(d)) {
      worked = true;
      continue;
    }
    d.inputDone = true;
    SpinLock::Guard guard(g_lock);
    g_shared.inputDone = true;
    break;
  }

  // Start (or keep) the sound flowing once there is enough buffered (c.9.3: route-dependent, see startBytes()).
  if (d.running && !out.running() && (out.ring().available() >= out.startBytes() || d.inputDone || d.drainForRate) &&
      d.dec) {
    // A stream that was stopped under us (Audio Check had the earphones) is
    // started again at the same rate; what is in the ring plays on.
    if (out.setRunning(true) || (out.openStream(d.outRate) && out.setRunning(true))) {
      worked = true;
    } else {
      // No stream to play into (earphones out, or taken by Audio Check, or
      // they refused): stop here and keep the place. The player pauses.
      d.running = false;
      log::line("output will not run: holding at the audible position");
      SpinLock::Guard guard(g_lock);
      g_shared.stalled = true;
      g_shared.wantRunning = false;
    }
  }

  // The end: everything decoded and played.
  if (d.inputDone && d.dec) {
    uint32_t written;
    {
      SpinLock::Guard guard(g_lock);
      written = g_shared.written;
    }
    if (static_cast<int32_t>(written - out.bytesPlayed()) <= 0) {
      // Nothing left to fade: this waits for the earphones to play what they
      // hold (the last 150 ms of the file) before the stream is suspended.
      out.setRunning(false);
      closeDecoder(d);
      d.running = false;
      log::line("ended");
      SpinLock::Guard guard(g_lock);
      g_shared.ended = true;
      g_shared.wantRunning = false;
    }
  }

  // Underruns: the earphones ran dry while playing (the ring was empty when
  // the feeder came for sound). At most one line a second.
  const uint32_t under = out.underruns();
  const unsigned long now = millis();
  if (under != g_lastUnderruns && now - g_lastUnderrunLog >= 1000) {
    log::line("underrun: the earphones ran dry %lu time(s) (total %lu); ring now %lu of %lu bytes",
              static_cast<unsigned long>(under - g_lastUnderruns), static_cast<unsigned long>(under),
              static_cast<unsigned long>(out.ring().available()), static_cast<unsigned long>(out.ringCapacity()));
    g_lastUnderruns = under;
    g_lastUnderrunLog = now;
  }
  // Decoder load, every 30 s of playing: under 100 % it keeps up.
  if (now - g_load.since >= kLoadLogMs) {
    if (g_load.audioUs > 2000000) {
      const uint32_t pct = static_cast<uint32_t>(g_load.busyUs * 100 / g_load.audioUs);
      log::line("decode load %lu%% (%lu ms of work for %lu ms of sound, slowest chunk %lu ms)",
                static_cast<unsigned long>(pct), static_cast<unsigned long>(g_load.busyUs / 1000),
                static_cast<unsigned long>(g_load.audioUs / 1000), static_cast<unsigned long>(g_load.slowestUs / 1000));
    }
    g_load = Load{};
    g_load.since = now;
  }
  return worked;
}

}  // namespace audio

#endif  // CROSSFADE_AUDIO
