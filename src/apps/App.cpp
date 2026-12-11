#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include <I18n.h>

#include "App.h"

namespace apps {

AppHints App::hints() const {
  AppHints hints;
  hints.back = tr(STR_BACK);
  return hints;
}

}  // namespace apps

#endif  // CROSSFADE_AUDIO
