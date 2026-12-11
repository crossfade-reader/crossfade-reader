// Shared set-up for the src/audio host tests: the real Engine, Output (with its
// pretend earphones) and Player, on a clock the test moves and a card in memory.
#pragma once

#include <Arduino.h>
#include <HalStorage.h>
#include <Logging.h>

#include <string>
#include <vector>

#include "AudioEngine.h"
#include "AudioOutput.h"
#include "AudioPlayer.h"
#include "AudioSettings.h"
#include "TestUtil.h"

namespace enginetest {

using audio::Engine;
using audio::EngineStatus;
using audio::Output;
using audio::Player;

constexpr const char* kLongMp3 = "/music/long.mp3";  // 22.05 kHz mono, plays at 48 kHz
constexpr uint32_t kLongMs = 32000;

// One pass of the device's tasks every 5 ms of pretend time: the decode task
// (which, off the device, also runs the feeder) and optionally the main loop.
inline void run(const unsigned long ms, const bool mainLoop = false) {
  for (unsigned long t = 0; t < ms; t += 5) {
    delay(5);
    for (int i = 0; i < 4 && Engine::get().pump(); i++) {
    }
    if (mainLoop) Player::get().tick();
  }
}

inline EngineStatus status() {
  EngineStatus st;
  Engine::get().status(st);
  return st;
}

// The 1.6 s CBR fixture's frames repeated: `seconds` of 22.05 kHz mono MP3.
inline std::vector<uint8_t> longMp3(const int seconds) {
  std::vector<uint8_t> one = audiotest::readFile(audiotest::fixture("cbr_22k_mono_v1.mp3"));
  if (one.size() > 128 && memcmp(one.data() + one.size() - 128, "TAG", 3) == 0) one.resize(one.size() - 128);
  std::vector<uint8_t> out;
  const int copies = (seconds * 1000 + 1599) / 1600;
  for (int i = 0; i < copies; i++) out.insert(out.end(), one.begin(), one.end());
  return out;
}

inline void putFixture(const char* cardPath, const char* fixtureName) {
  Storage.put(cardPath, audiotest::readFile(audiotest::fixture(fixtureName)));
}

// Everything back to "just started, earphones in, empty card with one long song".
inline void resetWorld() {
  Output& out = Output::get();
  Player::get().stop();
  // The USB-C earphones route (c.8), whatever an earbuds test left behind.
  audio::settings().output = 0;
  out.setRoute(audio::OutputRoute::Usb);
  out.start();
  Engine::get().begin();
  Engine::get().stop();
  out.simBorrow(false);
  out.simPlug();
  out.sim().resumeFails = false;
  out.sim().stalled = false;
  run(50);
  out.clearUnplugged();
  out.sim().cutBySuspend = 0;
  out.sim().cutByFlush = 0;
  out.sim().playedFrames = 0;
  Storage.reset();
  Storage.put(kLongMp3, longMp3(kLongMs / 1000));
  hostlog::lines().clear();
}

// Milliseconds of sound the earphones have taken since `fromBytes`.
inline uint32_t playedMsSince(const uint32_t fromBytes, const uint32_t rate) {
  return static_cast<uint32_t>(static_cast<uint64_t>(Output::get().bytesPlayed() - fromBytes) / 4 * 1000 / rate);
}

}  // namespace enginetest
