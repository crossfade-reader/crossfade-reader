#include "BackgroundTask.h"

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include <Arduino.h>
#include <HalGPIO.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#ifndef SIMULATOR
#include <esp_heap_caps.h>
#endif

#include <atomic>

#include "CardDownload.h"
#include "audio/AudioLog.h"
#include "audio/AudioPlayer.h"
#include "util/BackgroundService.h"


namespace radio::bg {
namespace {

// Its stack holds a TLS handshake (wolfSSL, whose own memory is in PSRAM) and a feed's XML parser, as the radio's
// reader task's does: 16 KB, in PSRAM.
constexpr uint32_t kStack = 16 * 1024;
constexpr int kMaxJobs = 2;
// Sleep: how long the main task waits for the download in progress to let go (a piece; a TCP connect cannot be cut).
constexpr uint32_t kSleepWaitMs = 4000;

Job g_jobs[kMaxJobs];
int g_jobCount = 0;
TaskHandle_t g_task = nullptr;
std::atomic<bool> g_again{false};
std::atomic<bool> g_sleep{false};
std::atomic<bool> g_audio{false};
std::atomic<bool> g_inRun{false};

// One call waiting for the main task (only the download task posts).
std::atomic<void (*)(void*)> g_mainFn{nullptr};
void* g_mainCtx = nullptr;
std::atomic<bool> g_mainDone{false};

void runMainCall() {
  void (*fn)(void*) = g_mainFn.load();
  if (!fn) return;
  fn(g_mainCtx);
  g_mainFn.store(nullptr);
  g_mainDone.store(true);
  if (g_task) xTaskNotifyGive(g_task);
}

void taskMain(void*) {
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    while (g_again.exchange(false)) {
      if (g_sleep.load()) break;
      g_inRun.store(true);
      for (int i = 0; i < g_jobCount && !g_sleep.load(); i++) {
        if (g_jobs[i].run) g_jobs[i].run();
      }
      g_inRun.store(false);
    }
  }
}

bool ensureTask() {
  if (g_task) return true;
#ifdef SIMULATOR
  const bool made = xTaskCreate(taskMain, "downloads", kStack, nullptr, 1, &g_task) == pdPASS;
#else
  // Core 1, at the main loop's priority (1), below every audio and Bluetooth task, as the radio's reader task. A task
  // made WithCaps is never deleted.
  const bool made = xTaskCreatePinnedToCoreWithCaps(taskMain, "downloads", kStack, nullptr, 1, &g_task, 1,
                                                    MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) == pdPASS;
#endif
  if (!made) {
    g_task = nullptr;
    audio::log::line("downloads: the download task could not be started (no memory)");
    return false;
  }
  audio::log::line("downloads: the download task started, stack in PSRAM");
  return true;
}

// --- The background service (util/BackgroundService.h), main task ---
void serviceTick() {
  g_audio.store(audio::Player::get().playing());
  runMainCall();
  for (int i = 0; i < g_jobCount; i++) {
    if (g_jobs[i].tick) g_jobs[i].tick();
  }
}

// On USB power a download that runs keeps the reader awake; on battery the reader sleeps as it always does (the
// download pauses, 7a-20: until Download now).
bool serviceKeepsAwake() { return busy() && gpio.isUsbConnected(); }

void stopAndSave() {
  if (!g_task) return;
  g_sleep.store(true);
  const uint32_t t0 = millis();
  bool wasBusy = false;
  while (busy() && millis() - t0 < kSleepWaitMs) {
    wasBusy = true;
    runMainCall();  // a job may ask the main task for its last step as it stops
    delay(10);
  }
  if (wasBusy) {
    audio::log::line("downloads: sleep or restart: the download in progress %s after %lu ms", busy() ? "did NOT stop" : "stopped",
                     static_cast<unsigned long>(millis() - t0));
  }
  for (int i = 0; i < g_jobCount; i++) {
    if (g_jobs[i].sleeping) g_jobs[i].sleeping();
  }
}

// Deep sleep or a restart: nothing runs after it until the next start.
void serviceShutdown() { stopAndSave(); }

const bool g_registered = [] {
  background::add({&serviceTick, &serviceKeepsAwake, &serviceShutdown});
  return true;
}();

}  // namespace

bool add(const Job& job) {
  if (g_jobCount >= kMaxJobs) return false;
  g_jobs[g_jobCount++] = job;
  return true;
}

void start() {
  if (!card::available() || g_sleep.load()) return;
  if (!ensureTask()) return;
  // The audio as it is now (a Download now that paused it just now): the task's first look must not see it playing.
  g_audio.store(audio::Player::get().playing());
  g_again.store(true);
  xTaskNotifyGive(g_task);
}

void stopForCard() {
  stopAndSave();
  g_sleep.store(false);
}

bool busy() {
  for (int i = 0; i < g_jobCount; i++) {
    if (g_jobs[i].busy && g_jobs[i].busy()) return true;
  }
  return false;
}

bool onTask() { return g_task && xTaskGetCurrentTaskHandle() == g_task; }

bool sleepAsked() { return g_sleep.load(); }
bool audioWanted() { return g_audio.load(); }

void onMain(void (*fn)(void* ctx), void* ctx) {
  if (!onTask()) {
    fn(ctx);
    return;
  }
  g_mainDone.store(false);
  g_mainCtx = ctx;
  g_mainFn.store(fn);
  while (!g_mainDone.load()) ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(50));
}

}  // namespace radio::bg

#else

namespace radio::bg {
bool add(const Job&) { return false; }
void start() {}
void stopForCard() {}
bool busy() { return false; }
bool onTask() { return false; }
bool sleepAsked() { return false; }
bool audioWanted() { return false; }
void onMain(void (*fn)(void* ctx), void* ctx) { fn(ctx); }
}  // namespace radio::bg

#endif
