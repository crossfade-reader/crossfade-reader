#pragma once

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO && CROSSFADE_AUDIO_LE

#include <cstdint>

#include "CfAudioStatus.h"
#include "activities/Activity.h"
#include "audio/LeAudioLink.h"
#include "crossfade/ui/CfFocus.h"
#include "crossfade/ui/CfUi.h"

namespace cf::settings {

// Settings > Audio > LE Audio devices (build 6): the devices the earbud link remembers, then the LE Audio earbuds
// and headphones it hears nearby, each by the name it advertises. A tap chooses one: it is paired if it is new,
// connected, and remembered; the page closes and Settings > Audio shows how that goes. Opening the page searches
// once (8 s on the radio link); "Search again" repeats it. The Wi-Fi network list's model.
// 6c: while the wired output is chosen the page only shows what the link remembers (and heard last): greyed, with
// one line in place of the search, no search when it opens, and nothing to choose (the link refuses both too).
class CfAudioDevicesActivity final : public Activity {
 public:
  CfAudioDevicesActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("AudioDevices", renderer, mappedInput) {}
  void onEnter() override;
  void loop() override;
  void render(RenderLock&&) override;

  static constexpr int kMaxRows = 8;

 private:
  enum Hit : int16_t { HitDevice = 1, HitSearch };
  struct Shown {
    audio::LeDevice rows[kMaxRows];
    int count = 0;
    bool searching = false;
    bool searched = false;  // a search has finished since the page opened
    bool operator==(const Shown& o) const;
  };
  Shown read() const;

  ui::HitTable hits_;
  ui::PageFocus focus_;  // the keys (8a)
  Shown shown_;
  bool wired_ = false;  // 6c: the wired output is chosen (read when the page opens: the choice is not made here)
  bool sawSearching_ = false;
  bool searched_ = false;
  unsigned long askedAt_ = 0;
  unsigned long lastPoll_ = 0;
  unsigned long lastRepaint_ = 0;
};

}  // namespace cf::settings

#endif  // CROSSFADE_AUDIO && CROSSFADE_AUDIO_LE
