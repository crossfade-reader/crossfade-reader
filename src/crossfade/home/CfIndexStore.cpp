#include "CfIndexShortcuts.h"

// The Index shortcuts' device side: what can be a shortcut (the registry's apps and games, the Horoscope and
// Weather pages) and the list's file.

#if CROSSFADE_AUDIO

#include <HalStorage.h>
#include <I18n.h>

#include <cstring>
#include <string>

#include "apps/AppRegistry.h"

namespace cf::home::index {

namespace {

constexpr const char* kDir = "/.crosspoint/crossfade";
constexpr const char* kPath = "/.crosspoint/crossfade/home-index.txt";

Shortcuts g_shortcuts;
bool g_loaded = false;

const apps::AppEntry* appFor(const char* id) {
  const apps::AppEntry* entry = id ? apps::findApp(id) : nullptr;
  return entry && !apps::isAudioApp(*entry) ? entry : nullptr;
}

}  // namespace

int targets(const char** out, const int max) {
  int n = 0;
  for (size_t i = 0; i < apps::appCount(); ++i) {
    const apps::AppEntry& entry = apps::appEntries()[i];
    if (apps::isAudioApp(entry) || !entry.id || strlen(entry.id) >= static_cast<size_t>(kIdMax)) continue;
    if (n < max) out[n++] = entry.id;
  }
  if (n < max) out[n++] = kHoroscope;
  if (n < max) out[n++] = kWeather;
  if (n < max) out[n++] = kCalendar;
  return n;
}

bool isTarget(const char* id) {
  if (!id) return false;
  return strcmp(id, kHoroscope) == 0 || strcmp(id, kWeather) == 0 || strcmp(id, kCalendar) == 0 || appFor(id) != nullptr;
}

const char* targetName(const char* id) {
  if (!id) return "";
  if (strcmp(id, kHoroscope) == 0) return tr(STR_CF_TILE_SIGN);
  if (strcmp(id, kWeather) == 0) return tr(STR_CF_TILE_WEATHER);
  if (strcmp(id, kCalendar) == 0) return tr(STR_CF_CALENDAR);
  const apps::AppEntry* entry = appFor(id);
  return entry ? I18N.get(entry->name) : "";
}

Shortcuts& shortcuts() {
  if (g_loaded) return g_shortcuts;
  g_loaded = true;
  g_shortcuts = Shortcuts{};
  std::string text;
  if (Storage.exists(kPath) && Storage.readFileToString("CFINDEX", kPath, 1024, text)) {
    parse(text.data(), text.size(), g_shortcuts, isTarget);
  }
  return g_shortcuts;
}

void save() {
  char text[kMaxShortcuts * (kIdMax + 1) + 1];
  const size_t n = format(g_shortcuts, text, sizeof(text));
  Storage.mkdir(kDir);
  HalFile f;
  if (!Storage.openFileForWrite("CFINDEX", kPath, f)) return;
  if (n) f.write(text, n);
  f.close();
}

}  // namespace cf::home::index

#endif  // CROSSFADE_AUDIO
