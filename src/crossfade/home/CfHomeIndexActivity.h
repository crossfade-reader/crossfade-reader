#pragma once

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include "activities/Activity.h"
#include "crossfade/ui/CfFocus.h"
#include "crossfade/ui/CfUi.h"

namespace cf::home {

// Settings > Display > Home index (Cal-HomeIndex.dc.html): the city the masthead's weather is for (the same
// setting as on the Home widgets page), the ways to the Horoscope's settings and to the calendar settings
// (src/crossfade/calendar), then the Index theme's shortcuts, each with up,
// down and remove, and "Add a shortcut", which opens a chooser of what is not on the list yet.
class CfHomeIndexActivity final : public Activity {
 public:
  CfHomeIndexActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("HomeIndex", renderer, mappedInput) {}
  void onEnter() override;
  void loop() override;
  void render(RenderLock&&) override;

 private:
  enum Hit : int16_t { HitWidgets = 20, HitCalendars = 21, HitCity = 1, HitUp, HitDown, HitRemove, HitAdd, HitPick };
  void drawList();
  void drawChooser();
  void typeCity();
  void readCity();

  ui::HitTable hits_;
  ui::HitTable ringBoxes_;  // the keys' rings: the boxes and the Add button (8a)
  ui::PageFocus focus_;
  bool choosing_ = false;
  char city_[40] = {};  // the looked-up place name, or the location as typed
};

}  // namespace cf::home

#endif  // CROSSFADE_AUDIO
