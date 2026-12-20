#pragma once

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include <string>
#include <vector>

#include "activities/Activity.h"
#include "crossfade/ui/CfFocus.h"
#include "crossfade/ui/CfUi.h"
#include "util/PsramFirst.h"

namespace cf::home {

// The Horoscope page (R2-Horoscope-Page.dc.html): the personal reading, the only horoscope since 6c. Not set up (no
// key, or the birth details are missing): "Not set up" and "Set up ›", which opens the set-up, as the Transit page
// does, and nothing else. Set up: the sign's symbol (the one the reading names), its name and the date; with today's
// reading a card of its five scores (overall, love, career, money, health), YOUR READING, THE SKY (where the Moon and
// the Sun are, what turns or is retrograde) and TRANSITS (each of the day's transits: its name and strength, when it
// is exact, the explanation and its tips); without one THE SKY, and under YOUR READING a line saying today's has not
// been fetched. When the text is longer than the screen a swipe up or down turns its pages. A tap on a Horoscope
// tile that is set up, or a Horoscope shortcut, opens it. Nothing is fetched by opening it: while today's reading is
// missing, the head has an Update button (cf::cosmos::refresh(), as the weather page's), and the foot says why when
// it could not fetch.
// 8a, a reader with keys alone (CfFocus.h PageFocus), as the older button firmware's reading pages: every direction
// key turns the reading's pages (Left/Right the other way right to left), Up/Down after moving the ring on and off
// Update where the first page has it; Confirm acts as a tap on the ringed Update or "Set up ›"; Back leaves.
class CfHoroscopeActivity final : public Activity {
 public:
  // backLabel: the word after the back chevron; nullptr: "Home".
  CfHoroscopeActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, const char* backLabel = nullptr)
      : Activity("Horoscope", renderer, mappedInput), backLabel_(backLabel) {}
  void onEnter() override;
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
  struct Line {
    // Label: a section's name. Text: a paragraph. Scores: the score card (n = the five scores). Transit: a
    // transit's name (value = its strength). When: the small line under it. Tip: one of its tips.
    enum Kind : uint8_t { Label, Text, Scores, Transit, When, Tip } kind;
    psram::String text;  // 7a-26: from PSRAM (util/PsramFirst.h)
    uint8_t value = 0;
    int8_t n[5] = {-1, -1, -1, -1, -1};
  };
  enum Hit : int16_t { HitUpdate = 1, HitSetUp };
  // sign: the one today's reading names (cosmos::Reading::kNoSign without one).
  void build(psram::Vector<Line>& out, uint8_t& sign) const;
  void turn(int delta);
  void update(bool tapped = true);
  void openSetUp();
  void renderNotSetUp();
  void keys();  // 8a

  ui::HitTable hits_;
  ui::HitTable ringBoxes_;  // keys alone: Update's ring, clear of its frame
  ui::PageFocus focus_;
  bool updating_ = false;
  bool updateOnOpen_ = false;
  char note_[64] = {};  // why the last Update here did not fetch
  int page_ = 0;
  int pages_ = 1;  // as the last frame laid it out
  bool cleanNext_ = true;
  // 7a-26: the internal heap when the page opened, for one line once its first frame is laid out.
  bool logBuilt_ = false;
  uint32_t openFree_ = 0;
  uint32_t openLargest_ = 0;
};

}  // namespace cf::home

#endif  // CROSSFADE_AUDIO
