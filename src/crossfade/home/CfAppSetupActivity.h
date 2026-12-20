#pragma once

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include "activities/Activity.h"
#include "crossfade/ui/CfFocus.h"
#include "crossfade/ui/CfUi.h"

namespace cf::home {

// Settings > Display > App set-up (Apps-AppSetup.dc.html), on every Home theme: what the apps on More > Apps and
// the Home widgets need before they can show anything. One row each, with what is set now at its right; a tap opens
// that thing's own set-up screen.
class CfAppSetupActivity final : public Activity {
 public:
  CfAppSetupActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("AppSetup", renderer, mappedInput) {}
  void onEnter() override;
  void loop() override;
  void render(RenderLock&&) override;

 private:
  enum Hit : int16_t { HitRow = 1 };
  enum Row : int16_t { City, Calendars, Horoscope, Stops, RowCount };
  void open(Row row);
  void read();

  ui::HitTable hits_;
  ui::PageFocus focus_;  // the keys (8a)
  char value_[RowCount][40] = {};
};

}  // namespace cf::home

#endif  // CROSSFADE_AUDIO
