#pragma once

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include <cstdint>

class GfxRenderer;

namespace cf::ui {
class HitTable;
}

namespace cf::home {

// The now-playing bar's data for the screens that show it (More; Home keeps its own copy of the same).
// poll() on the main task says when the bar needs a repaint (shown or hidden, a new title, play / pause).
class NowPlayingBar {
 public:
  void read();
  bool poll();  // true: repaint
  bool shown() const { return shown_; }
  // Draws the bar and adds its two hits (text: idText, the pause / play button: idButton). rings: where the keys'
  // ring goes around each of them (crossfade/ui/CfFocus.h PageFocus::ring), on a reader without a touchscreen.
  void draw(const GfxRenderer& r, ui::HitTable& hits, int idText, int idButton, int idClose,
            ui::HitTable* rings = nullptr) const;
  // The two taps: the button pauses or plays; the text opens the app that plays.
  void tapButton();
  // The X: stops what plays (its place is kept as on any stop) and the bar goes.
  void tapClose();
  static void tapText();

 private:
  bool shown_ = false;
  bool playing_ = false;
  char title_[96] = {};
  char artist_[64] = {};
  uint32_t version_ = 0;
  unsigned long lastPoll_ = 0;
};

}  // namespace cf::home

#endif  // CROSSFADE_AUDIO
