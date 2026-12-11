#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include "crossfade/about/CfVersion.h"

namespace apps::audiocheck {

// CrossFade's version (crossfade/about/CfVersion.h): the audio log's start line and Audio Check's report say
// "CrossFade <version>".
const char* firmwareVersion() { return cf::about::crossfadeVersion(); }

}  // namespace apps::audiocheck

#endif  // CROSSFADE_AUDIO
