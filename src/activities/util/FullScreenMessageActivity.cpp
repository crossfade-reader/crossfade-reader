#include "FullScreenMessageActivity.h"

#include <GfxRenderer.h>

#include "audio/AudioConfig.h"
#include "crossfade/ui/CfTheme.h"
#include "fontIds.h"
#if CROSSFADE_AUDIO
#include "crossfade/ui/CfList.h"
#endif

void FullScreenMessageActivity::onEnter() {
  Activity::onEnter();

  const auto height = renderer.getLineHeight(UI_10_FONT_ID);
  const auto top = (renderer.getScreenHeight() - height) / 2;

  renderer.clearScreen();
#if CROSSFADE_AUDIO
  if (cf::active()) {
    // The CrossFade message: a warning mark and the line, at the page's start edge a little above the middle.
    cf::ui::messageBlock(renderer, renderer.getScreenHeight() / 2 - 80, cf::ui::MessageIcon::Warning, text.c_str(),
                         nullptr);
    renderer.displayBuffer(refreshMode);
    return;
  }
#endif
  renderer.drawCenteredText(UI_10_FONT_ID, top, text.c_str(), true, style);
  renderer.displayBuffer(refreshMode);
}
