#pragma once

// The Transit set-up screens, for whoever wires them into Home, Settings and the Apps page:
//
//   startActivityForResult(cf::cosmos::makeTransitSetupPage(renderer, mappedInput, tr(STR_COSMOS_SETTINGS_TITLE)), ...);
//
// The page lists the two stops; choosing one goes system > station (searched in the system's station list on the
// SD card) > line > direction, and saves the stop (CosmosData.h's stop() and arrivals() then answer for it).

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include <memory>

class Activity;
class GfxRenderer;
class MappedInputManager;

namespace cf::cosmos {

// backLabel: the word after the back chevron ("Home widgets", "Home"); nullptr = "Home widgets".
std::unique_ptr<Activity> makeTransitSetupPage(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                               const char* backLabel = nullptr);

// The Transit page (Apps > Transit): both stops, each with its two directions side by side, the next five trains
// of each as minutes and clock times; Update fetches; "Stops" at the foot opens the set-up above. backLabel: the
// word after the back chevron; nullptr = "Apps". updateOnOpen: the page runs its Update by itself when it opens
// (after a Wi-Fi session's restart that came before its jobs).
//
//   startActivityForResult(cf::cosmos::makeTransitPage(renderer, mappedInput), nullptr);
std::unique_ptr<Activity> makeTransitPage(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                          const char* backLabel = nullptr, bool updateOnOpen = false);
// refresh()'s returnTo for an Update on that page (net::Screen::Transit; NetSession.cpp checks they are the same).
constexpr uint8_t kReturnToTransit = 7;

}  // namespace cf::cosmos

#endif  // CROSSFADE_AUDIO
