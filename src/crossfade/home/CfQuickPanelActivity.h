#pragma once

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include <atomic>
#include <cstdint>

#include "activities/Activity.h"
#include "crossfade/ui/CfUi.h"
#include "util/ScreenshotInfo.h"

namespace cf::home {

// The swipe-down panel (QuickPanel-Home / QuickPanel-Book), in place of the stock control center while the
// CrossFade theme is on: Refresh, Dark (night mode), Light (front light on / off) and Settings tiles; Brightness and
// Warmth with - / + and a bar (a tap on the bar sets the level there); in a book also Contents, Bookmark, Text size
// and Reader settings. It is drawn over the screen it was pulled down on, which stays in place below it; a tap
// below it, a swipe up or Back closes it. No player controls (the now-playing bar below stays as it was).
//
// The book buttons close the panel with a MenuResult carrying a QuickAction; ActivityManager hands it to the reader
// (ReaderActivity::quickPanelAction).
class CfQuickPanelActivity final : public Activity {
 public:
  enum QuickAction : int { Contents = 0, Bookmark = 1, TextSize = 2, ReaderSettings = 3 };

  CfQuickPanelActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, bool inBook, bool bookActions,
                       const ScreenshotInfo& book)
      : Activity("FrontlightPanel", renderer, mappedInput), inBook_(inBook), bookActions_(bookActions), book_(book) {}
  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool handleHomeGesture() override;

 private:
  enum Hit : int16_t { HitTile = 1, HitBrightDown, HitBrightUp, HitBrightBar, HitWarmDown, HitWarmUp, HitWarmBar,
                       HitBook };
  int panelHeight() const;
  void runTile(int tile);
  void setBrightness(int value);
  void setWarmth(int value);
  void persist();

  const bool inBook_;
  const bool bookActions_;
  const ScreenshotInfo book_;
  ui::HitTable hits_;
  uint8_t brightness_ = 60;
  uint8_t warmth_ = 50;
  bool lightOn_ = false;
  bool lightOnChanged_ = false;
  GfxRenderer::Orientation savedOrientation_ = GfxRenderer::Orientation::Portrait;
  std::atomic<bool> cleanRefresh_{false};  // set by loop(), taken by render()
  bool drawn_ = false;
  int barX_ = 88;
  int barW_ = 304;
};

}  // namespace cf::home

#endif  // CROSSFADE_AUDIO
