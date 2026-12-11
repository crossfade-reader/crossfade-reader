#pragma once

#include <I18n.h>

#include <cstddef>
#include <memory>

#include "App.h"

namespace apps {

// Heap-allocates the app (nothrow); nullptr when memory is short.
using AppFactory = std::unique_ptr<App> (*)(AppCanvas& canvas);

struct AppEntry {
  StrId name;  // Row label and header title.
  AppFactory factory;
  const char* id;  // Save folder: /.crosspoint/apps/<id>/
};

// The registry table, in AppRegistry.cpp.
const AppEntry* appEntries();
size_t appCount();
// True for the audio apps (Music, Audiobooks, Podcasts, Audio Check). Every other entry is listed under
// Home > More > Apps.
bool isAudioApp(const AppEntry& entry);
// True for the games (touch, full screen): More > Apps lists them last, under their own label.
bool isGame(const AppEntry& entry);
// The entry with this id, or nullptr.
const AppEntry* findApp(const char* id);

}  // namespace apps
