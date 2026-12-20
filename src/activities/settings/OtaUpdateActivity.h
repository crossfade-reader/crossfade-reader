#pragma once

#include "activities/Activity.h"
#include "components/OptionPopup.h"
#include "crossfade/ui/CfFocus.h"
#include "network/OtaUpdater.h"

class OtaUpdateActivity : public Activity {
  enum State {
    WIFI_SELECTION,
    CHECKING_FOR_UPDATE,
    WAITING_CONFIRMATION,
    UPDATE_IN_PROGRESS,
    NO_UPDATE,
    FAILED,
    FINISHED,
    SHUTTING_DOWN,
    // By way of the card: the image waits on the card and the reader restarts into the installer. This screen stays
    // on the panel while the installer copies, with no power to the display.
    INSTALLING
  };

  // Release: the latest release, after a check and a yes. Console: an image the development console named
  // (CMD:UPDATE), straight away. Report: at start-up, an update by way of the card that did not install.
  enum class Mode : uint8_t { Release, Console, Report };

  // Can't initialize this to 0 or the first render doesn't happen
  static constexpr unsigned int UNINITIALIZED_PERCENTAGE = 111;

  Mode mode = Mode::Release;
  State state = WIFI_SELECTION;
  unsigned int lastUpdaterPercentage = UNINITIALIZED_PERCENTAGE;
  cardupdate::Phase lastRenderedPhase = cardupdate::Phase::Download;
  OtaUpdater updater;
  cardupdate::Source consoleSource;
  // Console mode with a file on the card: no Wi-Fi, the install starts from the first loop().
  bool startPending = false;
  // The update goes by way of the card (OtaUpdater::usesCard(), read in onEnter on the main task).
  bool viaCard = false;
  // Optional detail line shown under the generic "Update failed" heading.
  // Points into the i18n string table (flash-resident, so no lifetime concern);
  // nullptr means no extra detail.
  const char* failedDetail = nullptr;
  // Cancel/Update confirmation over the version info (replaces the old
  // hand-rolled bottom tap rects).
  OptionPopup confirmPopup;
  cf::ui::ReleaseKeys cfRelease;

  void onWifiSelectionComplete(bool success);
  void runUpdateInstall();
  void fail(const char* detail);
  const char* progressText() const;

 public:
  explicit OtaUpdateActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("OtaUpdate", renderer, mappedInput), updater() {}
  // The development console's update (Mode::Console).
  OtaUpdateActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, cardupdate::Source source);
  // What the installer reported at start-up (Mode::Report).
  OtaUpdateActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, const cardupdate::BootReport& report);
  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool preventAutoSleep() override {
    return state == CHECKING_FOR_UPDATE || state == UPDATE_IN_PROGRESS || state == INSTALLING;
  }
  bool skipLoopDelay() override { return true; }  // Prevent power-saving mode
};
