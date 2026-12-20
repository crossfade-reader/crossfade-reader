// Simulator only (picco-sim, x4c-sim): the "open language|text-settings|library|transit-setup" commands of the screenshot scripts
// (sim/host/src/SimShot.cpp): a script on the X4 Classic (x4c-sim) reaches the shared lists without the keys' way
// there. Not part of the firmware.

#ifdef SIMULATOR

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include <cstring>
#include <memory>

#include "SdCardFontSystem.h"
#include "activities/ActivityManager.h"
#include "activities/settings/LanguageSelectActivity.h"
#include "activities/settings/TextSettingsActivity.h"
#include "crossfade/cosmos/TransitPages.h"

extern GfxRenderer renderer;
extern MappedInputManager mappedInputManager;

bool simOpenScreen(const char* page) {
  if (strcmp(page, "language") == 0) {
    activityManager.pushActivity(std::make_unique<LanguageSelectActivity>(renderer, mappedInputManager));
    return true;
  }
  if (strcmp(page, "text-settings") == 0) {
    // A tabbed list (Settings > Reader > Text in the stock screens).
    activityManager.pushActivity(std::make_unique<TextSettingsActivity>(
        renderer, mappedInputManager, &sdFontSystem.registry(), TextSettingsActivity::Tab::Family));
    return true;
  }
  if (strcmp(page, "library") == 0) {
    activityManager.goToLibrary();
    return true;
  }
  if (strcmp(page, "transit-setup") == 0) {
    // Display > App set-up > Transit (8a: its station search keyboard).
    if (auto setup = cf::cosmos::makeTransitSetupPage(renderer, mappedInputManager, nullptr)) {
      activityManager.pushActivity(std::move(setup));
    }
    return true;
  }
  return false;
}

#endif  // CROSSFADE_AUDIO

#endif  // SIMULATOR
