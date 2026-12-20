#pragma once

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include "CfTiles.h"
#include "activities/Activity.h"
#include "crossfade/ui/CfFocus.h"
#include "crossfade/ui/CfUi.h"

namespace cf::home {

// Settings > Display > Home tiles: the Tiles theme's layout as a list. Each row moves up or down, changes size
// where its kind comes in more than one, and (unless it is More or Settings) opens a chooser of what it can hold.
class CfHomeTilesActivity final : public Activity {
 public:
  CfHomeTilesActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("HomeTiles", renderer, mappedInput) {}
  void onEnter() override;
  void loop() override;
  void render(RenderLock&&) override;

 private:
  enum Hit : int16_t { HitUp = 1, HitDown, HitName, HitSize, HitAdd, HitPick, HitRemove };
  void drawList();
  void drawChooser();
  void pick(tiles::Kind kind);
  void cycleSize(int index);
  void focusRow();

  ui::HitTable hits_;
  ui::HitTable ringBoxes_;  // the keys' rings: the arrows, the size button, the name (8a)
  ui::PageFocus focus_;
  bool choosing_ = false;
  int target_ = -1;  // the tile being changed; the layout's count when adding one
};

}  // namespace cf::home

#endif  // CROSSFADE_AUDIO
