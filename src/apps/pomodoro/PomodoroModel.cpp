#include "PomodoroModel.h"

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include <Arduino.h>
#include <Logging.h>

#include "apps/AppRtc.h"
#include "apps/AppStorage.h"

namespace apps::pomodoro {

namespace {
constexpr const char* kAppId = "pomodoro";
constexpr const char* kStateFile = "state.bin";
}  // namespace

Model& Model::get() {
  static Model model;
  model.load();
  return model;
}

void Model::load() {
  if (loaded_) return;
  loaded_ = true;
  Save save;
  if (!storage::load(kAppId, kStateFile, &save, sizeof(save))) return;
  int64_t utc = 0;
  const bool haveUtc = rtc::nowUtc(utc);
  core_.restore(save, millis(), haveUtc, utc);
}

void Model::persist() {
  int64_t utc = 0;
  const bool haveUtc = rtc::nowUtc(utc);
  const Save save = core_.toSave(millis(), haveUtc, utc);
  storage::save(kAppId, kStateFile, &save, sizeof(save));
}

void Model::changed() {
  ++version_;
  persist();
}

bool Model::update() {
  if (!core_.update(millis())) return false;
  LOG_INF("POMO", "Phase %u started", static_cast<unsigned>(core_.phase()));
  changed();
  return true;
}

Phase Model::phase() {
  update();
  return core_.phase();
}

uint8_t Model::completed() {
  update();
  return core_.completed();
}

RunState Model::state() { return core_.state(); }

uint32_t Model::remainingMs() {
  update();
  return core_.remainingMs(millis());
}

void Model::toggle() {
  update();
  core_.toggle(millis());
  changed();
}

void Model::reset() {
  update();
  core_.reset(millis());
  changed();
}

void Model::skip() {
  update();
  core_.skip(millis());
  changed();
}

}  // namespace apps::pomodoro

#endif  // CROSSFADE_AUDIO
