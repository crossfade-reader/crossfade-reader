#pragma once

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include "activities/Activity.h"
#include "crossfade/cosmos/CosmosData.h"
#include "crossfade/ui/CfFocus.h"
#include "crossfade/ui/CfUi.h"

namespace cf::home {

// The weather page: the place as the title and the Update button on every page, then one of four pages
// (CfWeatherPages.h), turned by a sideways swipe or the side buttons, with four quiet dots at the foot:
//   Now      (R2-Weather-Page.dc.html) the conditions now, the next six hours, the five days and six facts
//   Hourly   the day in one sentence, then the hours ahead: the hour, its symbol and words, the chance of rain,
//            the temperature
//   Week     today and the five days: the weekday, the symbol and words, the high and the low
//   Air+Sun  the air quality, the UV index, sunrise, sunset and the length of the day, the Moon
// Each shows only what the Cosmos cache holds; what is absent is left out. A tap on any weather tile ("See more"
// on the Large one), the Index masthead's weather or a Weather shortcut opens it. Nothing is fetched by opening
// it: the Update button fetches (cf::cosmos::refresh(), which refuses while LE Audio holds the radio) and the line
// at the foot says why when it could not.
// 8a, a reader with keys alone (CfFocus.h), as the older button firmware's weather page: Left/Right turn the pages
// (right to left the other way), Up/Down too (as the side buttons do on a touch reader), Confirm is Update (the ring
// is on it, the one thing to choose: the page dots are passed over), Back leaves.
class CfWeatherActivity final : public Activity {
 public:
  // backLabel: the word after the back chevron; nullptr: "Home".
  CfWeatherActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, const char* backLabel = nullptr)
      : Activity("Weather", renderer, mappedInput), backLabel_(backLabel) {}
  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  // After a Wi-Fi session's restart that came before its jobs: the page runs its Update by itself when it opens,
  // already saying "Updating" on its first frame. Call before the page is started.
  void updateOnOpen() {
    updateOnOpen_ = true;
    updating_ = true;
  }

 private:
  const char* const backLabel_;  // a translation: it stays valid
  enum Hit : int16_t { HitUpdate = 1, HitDots };
  void turn(int to);
  void update(bool tapped = true);
  // The pages under the title; `y` is the top of the page's own area, `w` today's weather.
  void drawNow(int y, const cosmos::Weather& w);
  void drawHourly(int y, const cosmos::Weather& w);
  void drawWeek(int y, const cosmos::Weather& w);
  void drawAirSun(int y, const cosmos::Weather& w);
  // Keys alone (8a).
  static bool skipTarget(const ui::Hit& hit, const void* ctx);
  void keys();

  ui::HitTable hits_;
  ui::PageFocus focus_{skipTarget};
  int page_ = 0;
  int pages_ = 1;  // as the last frame had them
  bool updating_ = false;
  bool updateOnOpen_ = false;
  bool cleanNext_ = true;
  char note_[64] = {};  // why the last Update here did not fetch everything
};

}  // namespace cf::home

#endif  // CROSSFADE_AUDIO
