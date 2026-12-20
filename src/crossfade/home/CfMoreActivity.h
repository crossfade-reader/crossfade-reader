#pragma once

#include <I18n.h>

#include <atomic>

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include "CfNowPlaying.h"
#include "activities/Activity.h"
#include "crossfade/ui/CfFocus.h"
#include "crossfade/ui/CfUi.h"

namespace cf::home {

// More (Apps-More.dc.html): File transfer, Online catalogs (the OPDS browser), Browse files, Plugins, Apps (the
// Weather, Calendar, Horoscope and Transit pages, the apps and the games) and the now-playing bar. Each row opens
// the firmware's own screen. On a reader without a touchscreen (8a) the keys move a ring over the rows and the bar's
// parts; Confirm is a tap on what it marks (crossfade/ui/CfFocus.h PageFocus).
class CfMoreActivity final : public Activity {
 public:
  // appsPage (a net::Screen's value; 0: none): after a Wi-Fi session's restart, the Apps list is opened at once
  // and opens that page (6o); appsUpdate: the page runs its Update. Nothing of More is drawn before it.
  CfMoreActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, uint8_t appsPage = 0, bool appsUpdate = false)
      : Activity("More", renderer, mappedInput), appsPage_(appsPage), appsUpdate_(appsUpdate) {}
  void onEnter() override;
  const char* backTitle() const override { return tr(STR_CF_MORE); }
  void loop() override;
  void render(RenderLock&&) override;

 private:
  std::atomic<bool> cleanNext_{false};  // the next frame is a cleaning (half) refresh
  enum Hit : int16_t { HitRow = 1, HitNowPlaying, HitPlayPause, HitClosePlayer };
  enum Row : int16_t { FileTransfer, Catalogs, Files, Plugins, Apps };
  void open(Row row);
  void onHit(const ui::Hit& hit);

  ui::HitTable hits_;
  ui::PageFocus focus_;
  ui::HitTable ringBoxes_;  // the bar's parts (NowPlayingBar::draw)
  NowPlayingBar np_;
  std::atomic<uint8_t> appsPage_;
  bool appsUpdate_;
};

// A plain screen for an app this firmware does not have (yet): its name, "Not installed", Back.
class CfNotInstalledActivity final : public Activity {
 public:
  CfNotInstalledActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, const char* appName)
      : Activity("NotInstalled", renderer, mappedInput), appName_(appName) {}
  void onEnter() override;
  void loop() override;
  void render(RenderLock&&) override;

 private:
  const char* appName_;
};

}  // namespace cf::home

#endif  // CROSSFADE_AUDIO
