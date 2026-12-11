#include "CfTheme.h"

#include "CrossPointSettings.h"
#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO
#include <GfxRenderer.h>
#include <HalDisplay.h>

#include <algorithm>

#include "CfList.h"
#include "CfUi.h"
#include "activities/ActivityManager.h"

void CrossFadeTheme::drawHeader(const GfxRenderer& renderer, const Rect rect, const char* title, const char* subtitle,
                                const bool backButton) const {
  if (!title) {
    LyraTheme::drawHeader(renderer, rect, title, subtitle, backButton);
    return;
  }
  cf::ui::statusBar(renderer);
  cf::ui::pageHeader(renderer, cf::ui::kBackTop, backButton ? activityManager.backLabel() : nullptr, title);
}
Rect CrossFadeTheme::drawPopup(const GfxRenderer& renderer, const char* message) const {
  const cf::ui::Box b = cf::ui::workingBox(renderer, message);
  renderer.displayBuffer();
  return Rect{b.x, b.y, b.w, b.h};
}

void CrossFadeTheme::fillPopupProgress(const GfxRenderer& renderer, const Rect& layout, const int progress) const {
  const int barW = std::max(0, layout.width - 16);
  const int fill = barW * std::max(0, std::min(100, progress)) / 100;
  if (fill > 0) renderer.fillRect(layout.x + 8, layout.y + layout.height - 7, fill, 3, true);
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}
#endif

namespace cf {

#if CROSSFADE_AUDIO
bool active() { return SETTINGS.uiTheme == CrossPointSettings::CROSSFADE; }
#else
bool active() { return false; }
#endif

}  // namespace cf
