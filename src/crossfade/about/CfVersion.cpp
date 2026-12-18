#include "CfVersion.h"

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

// In a file of its own: scripts/git_branch.py gives CROSSFADE_VERSION and CROSSPOINT_VERSION to development builds
// only in the source files that name them, so a new commit recompiles this file and nothing else.
#ifndef CROSSFADE_VERSION
#error "CROSSFADE_VERSION is not set: platformio.ini sets it for release envs, scripts/git_branch.py for the others"
#endif

namespace cf::about {

const char* crossfadeVersion() { return CROSSFADE_VERSION; }
const char* crosspointVersion() { return CROSSPOINT_VERSION; }
// 7a-16: with the product's public site as the contact, as Project Gutenberg asks of apps that use its catalogue (and
// as other services ask of automated clients).
const char* userAgent() { return "CrossFade/" CROSSFADE_VERSION " (+https://crossfade.cc)"; }

}  // namespace cf::about

#endif  // CROSSFADE_AUDIO
