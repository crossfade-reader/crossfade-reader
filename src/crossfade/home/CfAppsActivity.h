#pragma once

#include <atomic>

#include <I18n.h>

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include "activities/Activity.h"
#include "crossfade/ui/CfFocus.h"
#include "crossfade/ui/CfUi.h"

namespace cf::home {

// More > Apps (Apps-List.dc.html), on every Home theme: the four pages (Weather, Calendar, Horoscope, Transit),
// then one row per registered app that is not an audio app, the games last under their own label (the registry's
// own list: an app that is added there shows up here). A row says what its app has to say now where it has
// something ("48° Clear", "3 left"): read from what is saved, never fetched here. A tap opens the page or the app
// over this screen, so Back comes back to the list. On a reader without a touchscreen (8a) the keys move a ring over
// the rows and turn the screens at their ends (crossfade/ui/CfFocus.h PageFocus); Confirm opens the ringed row.
class CfAppsActivity final : public Activity {
 public:
  // bootPage (a net::Screen's value; 0: none): that page is opened at once, after a Wi-Fi session's restart (6o);
  // bootUpdate: it runs its Update. Nothing of the list is drawn before it.
  CfAppsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, uint8_t bootPage = 0, bool bootUpdate = false)
      : Activity("Apps", renderer, mappedInput), bootPage_(bootPage), bootUpdate_(bootUpdate) {}
  void onEnter() override;
  const char* backTitle() const override { return tr(STR_CF_APPS); }
  void loop() override;
  void render(RenderLock&&) override;

 private:
  enum Hit : int16_t { HitRow = 1, HitNext };
  enum Page : uint8_t { Weather, Calendar, Horoscope, Transit, PageCount };
  static constexpr int kMaxItems = 32;
  static constexpr int kMaxScreens = 4;

  struct Item {
    const void* app = nullptr;  // an apps::AppEntry*; nullptr: one of the four pages
    Page page = Weather;
    bool game = false;
    char value[48] = {};  // what the row says at its right
    char tail[16] = {};   // and after it, never cut (an event's time)
  };

  void build();
  void readValues();
  void open(int index);
  void openPage(Page page, bool update);
  int rowHeight() const;
  int labelHeight() const;
  // The first item of each screen, for rows from `top`. Returns the screens.
  int screens(int top, int* first) const;

  ui::HitTable hits_;
  // The keys (8a): the footer's "Next page" is passed over (the keys turn the screens at their ends).
  static bool skipTarget(const ui::Hit& hit, const void*) { return hit.id == HitNext; }
  ui::PageFocus focus_{skipTarget};
  Item items_[kMaxItems];
  int count_ = 0;
  int screen_ = 0;
  int screenCount_ = 1;  // as the last frame drew them
  std::atomic<uint8_t> bootPage_;
  bool bootUpdate_;
};

}  // namespace cf::home

#endif  // CROSSFADE_AUDIO
