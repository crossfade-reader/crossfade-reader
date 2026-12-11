#include "CfApp.h"

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include "HapticFeedback.h"

namespace apps {

namespace {
constexpr int kFastRefreshesPerFull = 15;
}

bool CfApp::handleTouch(const AppTouch kind, const int x, const int y) {
  if (kind != AppTouch::Tap) return false;
  const cf::ui::Hit* hit = hits_.find(x, y);
  if (!hit) return false;
  const cf::ui::Hit found = *hit;
  haptic_feedback::touchAction();
  return onHit(found.id, found.value);
}

bool CfApp::takeFullRefresh() {
  if (!full_ && fastRefreshes_ < kFastRefreshesPerFull) {
    ++fastRefreshes_;
    return false;
  }
  full_ = false;
  fastRefreshes_ = 0;
  return true;
}

void CfApp::beginPage() {
  r().fillRect(0, 0, d_.width(), d_.height(), false);
  hits_.clear();
  cf::ui::statusBar(r());
}

int CfApp::pageHeader(const char* backLabel, const char* title) {
  return cf::ui::pageHeader(r(), cf::ui::kBackTop, backLabel, title);
}

}  // namespace apps

#endif  // CROSSFADE_AUDIO
