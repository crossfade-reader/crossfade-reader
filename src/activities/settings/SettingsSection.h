#pragma once

#include <I18n.h>

#include <cstddef>
#include <cstdint>

// Top-level groups on the Settings screen, in display order. End doubles as
// "no section" where one is optional.
#if CROSSFADE_AUDIO
// Audio is last: SettingsListActivity leaves it out where the audio apps do not run.
enum class SettingsSection : uint8_t { General, Display, Reader, Controls, Library, Network, Audio, End };
#else
enum class SettingsSection : uint8_t { General, Display, Reader, Controls, Library, Network, End };
#endif

inline constexpr size_t SETTINGS_SECTION_COUNT = static_cast<size_t>(SettingsSection::End);

// clang-format off
inline constexpr StrId SETTINGS_SECTION_TITLES[SETTINGS_SECTION_COUNT] = {
    StrId::STR_SETTINGS_GENERAL, StrId::STR_CAT_DISPLAY, StrId::STR_CAT_READER,
    StrId::STR_CAT_CONTROLS,     StrId::STR_LIBRARY,     StrId::STR_SETTINGS_NETWORK,
#if CROSSFADE_AUDIO
    StrId::STR_AUDIO,
#endif
};
// clang-format on
