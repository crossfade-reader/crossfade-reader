#include "AudioConfig.h"

#if CROSSFADE_AUDIO

#include <algorithm>

#include "AudioSettings.h"
#include "ListenRules.h"
#include "apps/AppStorage.h"

namespace audio {

namespace {
AudioSettings g_settings;
bool g_loaded = false;

uint8_t clampVolume(const uint8_t v) { return std::max<uint8_t>(5, std::min<uint8_t>(60, v)); }
}  // namespace

AudioSettings& settings() {
  if (!g_loaded) loadSettings();
  return g_settings;
}

void loadSettings() {
  g_loaded = true;
  AudioSettings s;
  if (apps::storage::load("audio", "settings.bin", &s, sizeof(s)) && s.magic == AudioSettings{}.magic) {
    s.bookStartVolume = clampVolume(s.bookStartVolume);
    s.musicStartVolume = clampVolume(s.musicStartVolume);
    s.repeat = std::min<uint8_t>(2, s.repeat);
    s.output = std::min<uint8_t>(1, s.output);
    s.earbudLink = std::min<uint8_t>(1, s.earbudLink);
    g_settings = s;
  }
}

void saveSettings() { apps::storage::save("audio", "settings.bin", &g_settings, sizeof(g_settings)); }

namespace {
ListenSpeeds g_speeds;
bool g_speedsLoaded = false;
}  // namespace

ListenSpeeds& speeds() {
  if (!g_speedsLoaded) {
    g_speedsLoaded = true;
    ListenSpeeds s;
    if (apps::storage::load("audio", "speeds.bin", &s, sizeof(s)) && s.magic == ListenSpeeds{}.magic) {
      s.bookX100 = rules::validSpeed(s.bookX100);
      s.podcastX100 = rules::validSpeed(s.podcastX100);
      g_speeds = s;
    }
  }
  return g_speeds;
}

void saveSpeeds() { apps::storage::save("audio", "speeds.bin", &speeds(), sizeof(ListenSpeeds)); }

}  // namespace audio

#endif  // CROSSFADE_AUDIO
