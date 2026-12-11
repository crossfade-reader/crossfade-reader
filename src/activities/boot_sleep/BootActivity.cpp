#include "BootActivity.h"

#include <GfxRenderer.h>
#include <I18n.h>

#include "CfBootArt.h"
#include "fontIds.h"
#include "images/Logo120.h"
#if CROSSFADE_AUDIO
#include "crossfade/about/CfVersion.h"
#endif

void BootActivity::onEnter() {
  Activity::onEnter();

  const auto pageWidth = renderer.getScreenWidth();
  const auto pageHeight = renderer.getScreenHeight();

#if CROSSFADE_AUDIO
  // The CrossFade builds: the logo in its grey steps, and CrossFade's version at the foot.
  cf::boot::show(renderer, cf::boot::bootLook(), /*dark=*/false, cf::about::crossfadeVersion(), /*atFoot=*/true,
                 HalDisplay::FAST_REFRESH);
  return;
#endif
  renderer.clearScreen();
  renderer.drawImage(Logo120, (pageWidth - 120) / 2, (pageHeight - 120) / 2, 120, 120);
  renderer.drawCenteredText(UI_10_FONT_ID, pageHeight / 2 + 70, tr(STR_CROSSPOINT), true, EpdFontFamily::BOLD);
  renderer.drawCenteredText(SMALL_FONT_ID, pageHeight / 2 + 95, tr(STR_BOOTING));
  renderer.drawCenteredText(SMALL_FONT_ID, pageHeight - 30, CROSSPOINT_VERSION);
  renderer.displayBuffer();
}
