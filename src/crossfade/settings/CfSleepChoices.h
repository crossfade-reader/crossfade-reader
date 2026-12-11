#pragma once

// The Sleep Screen setting as CrossFade offers it (owner, 8 Dec 2026): Tiles, Cover, Custom, Dark, Light, in that
// order, with the Tiles screen's two layouts (Tiles, Wide) a setting of its own. The stored numbers stay
// CrossPoint's (CrossPointSettings::SLEEP_SCREEN_MODE, saved in settings.json as "sleepScreen"): the list is a view
// over them, and a number this list no longer offers is moved to one it does when the settings load.
// Header-only, plain logic: the host tests (test/crossfade_ui) check it; SettingsList.cpp checks the numbers below
// against CrossPointSettings.

#include <cstdint>

namespace cf::sleep {

// The stored numbers (CrossPointSettings::SLEEP_SCREEN_MODE); they never change meaning.
enum Stored : uint8_t {
  kDark = 0,
  kLight = 1,
  kCustom = 2,
  kCover = 3,
  kCoverCustom = 4,       // no longer offered: Cover
  kBlank = 5,             // "None": Dark
  kQuickResume = 6,       // Dark (the Quick resume after timeout setting stays)
  kTransparent = 7,       // Custom
  kCoverTransparent = 8,  // Cover
  kTiles = 9,
  kWideTiles = 10,  // Tiles with the Wide layout
  kStoredCount = 11,
};

// The list, in the order it is shown.
constexpr uint8_t kOffered[] = {kTiles, kCover, kCustom, kDark, kLight};
constexpr int kOfferedCount = static_cast<int>(sizeof(kOffered) / sizeof(kOffered[0]));

// The Tiles screen's layout (CrossPointSettings::sleepTilesLayout).
enum Layout : uint8_t { kLayoutTiles = 0, kLayoutWide = 1, kLayoutCount = 2 };

// A saved number as it loads: one the list offers, and whether the Tiles screen is to use the Wide layout. moved:
// the number was not one the list offers (the file is saved again with the new one, so it stays).
struct Loaded {
  uint8_t mode = kTiles;
  bool wide = false;
  bool moved = false;
};

constexpr Loaded load(const uint8_t saved, const uint8_t fallback = kTiles) {
  switch (saved) {
    case kTiles:
    case kCover:
    case kCustom:
    case kDark:
    case kLight:
      return Loaded{saved, false, false};
    case kCoverCustom:
    case kCoverTransparent:
      return Loaded{kCover, false, true};
    case kTransparent:
      return Loaded{kCustom, false, true};
    case kBlank:
    case kQuickResume:
      return Loaded{kDark, false, true};
    case kWideTiles:
      return Loaded{kTiles, true, true};
    default:
      return Loaded{fallback, false, true};  // a number no build ever stored
  }
}

// The row a stored number shows as (a number the list does not offer shows as what it loads as).
constexpr uint8_t position(const uint8_t stored) {
  const uint8_t mode = load(stored).mode;
  for (int i = 0; i < kOfferedCount; ++i) {
    if (kOffered[i] == mode) return static_cast<uint8_t>(i);
  }
  return 0;
}

// The stored number of a row of the list.
constexpr uint8_t storedAt(const uint8_t position) {
  return position < kOfferedCount ? kOffered[position] : kOffered[0];
}

}  // namespace cf::sleep
