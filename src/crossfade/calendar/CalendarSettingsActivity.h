#pragma once

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include <string>

#include "CalendarData.h"
#include "activities/Activity.h"
#include "crossfade/ui/CfFocus.h"
#include "crossfade/ui/CfUi.h"

namespace cf::calendar {

// Settings > Calendars (mock-up Cal-Settings): a switch for each subscribed calendar, how many days ahead to show
// (a tap steps through 7, 14, 30, 60), when the events were last fetched, an Update now button (the handler set
// with setUpdateHandler, CalendarPages.h) and where the addresses come from. Each change is saved at once.
class CalendarSettingsActivity final : public Activity {
 public:
  CalendarSettingsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, const char* backLabel)
      : Activity("CalendarSettings", renderer, mappedInput), backLabel_(backLabel ? backLabel : "") {}
  void onEnter() override;
  void loop() override;
  void render(RenderLock&&) override;

 private:
  enum Hit : int16_t { HitCalendar = 1, HitShow, HitUpdate };

  void update();
  int rowHeight() const;

  std::string backLabel_;
  ui::HitTable hits_;
  ui::HitTable ringBoxes_;  // the keys' ring round the Update button (8a)
  ui::PageFocus focus_;
  uint32_t version_ = 0;
  bool updating_ = false;
};

}  // namespace cf::calendar

#endif  // CROSSFADE_AUDIO
