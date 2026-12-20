#pragma once

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include <cstdint>
#include <string>
#include <vector>

#include "CalendarData.h"
#include "CalendarKeys.h"
#include "activities/Activity.h"
#include "crossfade/ui/CfFocus.h"
#include "crossfade/ui/CfUi.h"

namespace cf::calendar {

// The calendar page (mock-up Cal-Page): the month as the title with an Update button, this week as a strip with
// today inverted, and under it the agenda of the days ahead grouped by day; days with nothing are left out. A
// vertical swipe (or the page buttons) turns the agenda's pages; a tap on a day of the strip starts the agenda at
// that day (the next day with events when it has none). Read-only: events come from cf::calendar (CalendarData.h),
// Update calls the handler set with setUpdateHandler (CalendarPages.h).
// 8a, a reader with keys alone (CalendarKeys.h): Up/Down walk a ring through Update and the strip's days from today,
// Left/Right turn the agenda's pages (right to left the other way), Confirm acts as a tap on the ringed target, Back
// leaves. The ring opens on today (or on the day the page opens at, when the strip shows it).
class CalendarActivity final : public Activity {
 public:
  // updateOnOpen: the page runs its Update by itself when it opens (CalendarPages.h).
  CalendarActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, const char* backLabel, int startDay = 0,
                   bool updateOnOpen = false)
      : Activity("Calendar", renderer, mappedInput),
        backLabel_(backLabel ? backLabel : ""),
        startDay_(startDay),
        updating_(updateOnOpen),
        updateOnOpen_(updateOnOpen) {}
  void onEnter() override;
  void loop() override;
  void render(RenderLock&&) override;

 private:
  enum Hit : int16_t { HitUpdate = keys::kHitUpdate, HitDay = keys::kHitDay };
  static constexpr int kDayMax = 24;  // events listed under one day

  // One line of the agenda: a day's heading (index < 0) or its index-th event.
  struct Row {
    int8_t day;     // days after today
    int8_t index;
    uint8_t height;
  };

  // Lays the agenda out again from the events as they are now, with a page starting at anchorDay_.
  void rebuild();
  void update();
  void jumpTo(int dayOffset);
  int headingHeight() const;
  int eventHeight(const Event& event) const;
  int agendaTop() const;
  int agendaBottom() const;
  int drawStrip(int y);
  void drawHeading(int y, int dayOffset);
  void drawEvent(int y, int height, const Event& event);
  void drawFooter();
  // Keys alone (8a): one pass of the keys; the ring as the last thing drawn.
  void keyPass();
  void drawRing();

  std::string backLabel_;
  ui::FocusKeys keyIn_;
  ui::HitFocus focus_;
  int startDay_ = 0;  // the day the agenda opens at (a Home tile's day)
  ui::HitTable hits_;
  std::vector<Row> rows_;
  std::vector<uint16_t> pages_;  // the first row of each page
  int page_ = 0;
  int anchorDay_ = -1;
  uint32_t version_ = 0;
  int32_t todayKey_ = 0;  // year * 372 + month * 31 + day when the rows were laid out
  bool haveToday_ = false;
  DateTime today_;
  bool updating_ = false;
  bool updateOnOpen_ = false;
  Event dayEvents_[kDayMax];  // the day being measured or drawn
};

}  // namespace cf::calendar

#endif  // CROSSFADE_AUDIO
