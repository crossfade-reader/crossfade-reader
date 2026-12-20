#pragma once

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include <cstdint>

#include "CosmosModel.h"
#include "activities/Activity.h"
#include "components/OptionPopup.h"
#include "crossfade/ui/CfFocus.h"
#include "crossfade/ui/CfUi.h"

namespace cf::cosmos {

// Settings > Display > Home widgets: what the Cosmos data needs (CosmosData.h), in the CrossFade look. Two screens
// ("1 of 2"): Location (city or US ZIP, °F / °C), Transit (one row: the stops have their own screens,
// TransitSetupActivity) and the way to the calendar settings (src/crossfade/calendar);
// then Astrology, what the horoscope (the personal reading, the only one since 6c) needs: birth date, time or "I
// don't know", city, and the FreeAstroAPI key, with the address to get one under it. Choices open the firmware's option pop-up, text opens its keyboard (KeyboardEntryActivity),
// the birth date and time open an editor drawn over the page; each change is saved at once (settings.txt, the key
// in /cosmos/freeastro-key.txt). Ported from WriteInk's HomeSettingsActivity (its theme, quote, card and bus rows
// left out).
class CosmosSettingsActivity final : public Activity {
 public:
  // startPage: the screen it opens on (0 Location and Transit, 1 Astrology). backLabel: the word after the back
  // chevron; nullptr: "Display". pageTitles: opened for one of its screens (App set-up's City or Horoscope, the
  // Horoscope page and tile), the title names the screen shown, "City" or "Horoscope"; else it is "Home widgets".
  CosmosSettingsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, int startPage = 0,
                         const char* backLabel = nullptr, bool pageTitles = false)
      : Activity("CosmosSettings", renderer, mappedInput),
        startPage_(startPage),
        backLabel_(backLabel),
        pageTitles_(pageTitles) {}
  void onEnter() override;
  void loop() override;
  void render(RenderLock&&) override;

 private:
  enum Hit : int16_t {
    HitCity = 1,
    HitUnits,
    HitStops,
    HitBirthDate,
    HitBirthTime,
    HitBirthCity,
    HitKey,
    HitFooter,
    HitCalendars,
    // The date / time editor.
    HitPickerPlus,
    HitPickerMinus,
    HitPickerUnknown,
    HitPickerCancel,
    HitPickerSave,
    HitPickerBox,
  };

  // The birth date or time editor: three fields with + and - (day, month, year / hour 1-12, minute, am-pm), and for
  // the time an "I don't know" switch.
  struct Picker {
    bool active = false;
    bool time = false;
    int values[3] = {};
    bool unknown = false;
  };

  void onTap(const ui::Hit& hit);
  // The keys (8a): a pass, and the targets they pass over (ctx: this).
  bool keys();
  static bool skipTarget(const ui::Hit& hit, const void* ctx);
  void save();
  // The keyboard over this page; a confirmed text goes to onText (trimmed).
  void typeText(const char* title, const char* initial, size_t maxLength, bool password, uint8_t target);
  void onText(uint8_t target, const char* text);
  void chooseKey();
  void openPicker(bool time);
  void adjustPicker(int field, int delta);
  void savePicker();
  void drawPage0(int y);
  void drawPage1(int y);
  void drawPicker();
  int rowHeight() const;

  const int startPage_;
  const char* const backLabel_;  // a translation: it stays valid
  const bool pageTitles_;
  ui::HitTable hits_;
  ui::HitTable ringBoxes_;  // the keys' ring round the units control (8a)
  ui::PageFocus focus_{skipTarget, this};
  bool pickerShown_ = false;  // render task: the editor was open at the last frame
  bool pickerTime_ = false;   // and was the time's
  OptionPopup popup_;
  Settings settings_;
  char placeName_[32] = {};
  char keyTail_[8] = {};
  bool haveKey_ = false;
  int page_ = 0;
  Picker picker_;
  // A choice that leads to the keyboard opens it on the next loop, once the pop-up's callback has returned.
  bool pendingKeyboardKey_ = false;
  bool pendingMessage_ = false;
};

}  // namespace cf::cosmos

#endif  // CROSSFADE_AUDIO
