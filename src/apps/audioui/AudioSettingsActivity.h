#pragma once

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include <GfxRenderer.h>

#include <string>
#include <vector>

#include "activities/UiListActivity.h"
#include "components/OptionPopup.h"

class MappedInputManager;

namespace apps::audioui {

// Settings > Audio. A list screen built like the firmware's other settings sub-screens (the Bluetooth page turner's
// is the model: rows with a value or a line of status under them, a poll that repaints only when something shown
// has changed), in three groups:
//   Output   - where sound goes, the starting volume for music, a test sound
//   Earbuds  - one row that connects, cancels or disconnects and shows what the earbud link is doing, and Forget
//              (Bluetooth LE Audio builds only)
//   More     - the Music app and Audio Check
// The values live in the audio settings file (audio/AudioSettings.h), not in CrossPointSettings.
class AudioSettingsActivity final : public UiListActivity {
 public:
  explicit AudioSettingsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : UiListActivity("AudioSettings", renderer, mappedInput) {}

  void onEnter() override;
  void loop() override;
  void render(RenderLock&& lock) override;

 private:
  int listCount() const override { return static_cast<int>(rows.size()); }
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;
  const char* headerTitle() const override;
  bool handleCustomInput() override;

  // Everything the rows show, as text: the screen repaints when it differs from what is on it.
  struct Shown {
    std::string output, volume, earbuds, earbudsNote;
    int earbudsAction = 0;
    bool earbudsEnabled = true;
    bool operator==(const Shown&) const = default;
  };
  Shown read() const;
  void refresh();
  void pickVolume();
  void askForget();

  // Written on the main loop under the render lock, read by buildScreen on the render task.
  std::vector<freeink::ui::ListItem> rows;
  Shown shown;
  OptionPopup optionPopup;
  unsigned long lastPollMs = 0;
  unsigned long lastStatusRepaintMs = 0;
};

}  // namespace apps::audioui

#endif  // CROSSFADE_AUDIO
