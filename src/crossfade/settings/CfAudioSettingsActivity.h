#pragma once

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include <cstdint>

#include "CfAudioStatus.h"
#include "activities/Activity.h"
#include "components/OptionPopup.h"
#include "crossfade/ui/CfFocus.h"
#include "crossfade/ui/CfUi.h"

namespace cf::settings {

// Settings > Audio in the CrossFade look (A-Settings.dc.html), with the owner's change after testing: the earbuds
// as a list of saved devices, the Wi-Fi network list's model. Output (wired / Bluetooth earbuds), starting volume;
// Saved devices: each device by name with its status, the left and right earbud's state, Connect / Disconnect
// (Cancel while it looks), and Forget with a confirmation; the page turner note; Test sound and Audio check.
//
// Build 6: the card is the chosen device (by the name it advertises), with Forget for that one device; "LE Audio
// devices" under it opens the list of the remembered ones and those nearby (CfAudioDevicesActivity), where another
// is chosen. With nothing chosen the card's button leads to the list.
// The values live in the audio settings file and the link, as for the stock screen (AudioSettingsActivity).
class CfAudioSettingsActivity final : public Activity {
 public:
  CfAudioSettingsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("AudioSettings", renderer, mappedInput) {}
  void onEnter() override;
  void loop() override;
  void render(RenderLock&&) override;

 private:
  enum Hit : int16_t {
    HitOutput = 1,
    HitVolume,
    HitDeviceButton,
    HitForget,
    HitTestSound,
    HitAudioCheck,
    HitDevices,
    HitLinkMode,
    HitFooter
  };

  // Everything the page shows that can change on its own (the link moves through several states while it
  // connects): a repaint only when it differs.
  struct Shown {
    bool earbudsRoute = false;
    uint8_t volume = 0;
    bool linkOutdoor = false;  // 6j: Earbud link, Indoor (false) or Outdoor
#if CROSSFADE_AUDIO_LE
    char name[32] = {};
    bool single = false;  // the remembered device is one device, not a pair
    bool saved = false;  // a device is remembered; else the card is the empty "Bluetooth LE Audio" one
    EarbudsCard card;
    // The link is unavailable and Wi-Fi ran earlier in this start-up: the card says to restart.
    char why[48] = {};  // the radio cannot start: the link's own short reason
#endif
    bool operator==(const Shown& o) const;
  };
  Shown read() const;
  void refresh();  // read() into shown_, under the render lock (render() draws from it)
  void pickVolume();
  void pickLinkMode();  // 6j
  void askForget();
  void deviceButton();
  void openDevices();  // build 6: the list of remembered and nearby LE Audio devices
  // Main task: +1 / -1 screen, or 2 for the footer's "More settings" (on from the last back to the first).
  void turnPage(int step);
  // What a tap on a target does (a tap, or Confirm on the keys' ring); chooseOutput: wired or the earbuds.
  void onHit(const ui::Hit& hit);
  void chooseOutput(bool earbuds);
  // The keys (8a): the Output control is one target (its first segment's; Left/Right choose, as on the Settings
  // pages), the footer is none (the keys turn the screens); ringBoxes_: the control and the card's button.
  static bool skipTarget(const ui::Hit& hit, const void* ctx);
  bool keys();

  ui::HitTable hits_;
  ui::HitTable ringBoxes_;
  ui::PageFocus focus_{skipTarget};
  OptionPopup popup_;
  Shown shown_;
  unsigned long lastPoll_ = 0;
  unsigned long lastRepaint_ = 0;
  // The screen in view and how many (render task's, turned on the main task under the render lock).
  int page_ = 0;
  int pages_ = 1;
};

}  // namespace cf::settings

#endif  // CROSSFADE_AUDIO
