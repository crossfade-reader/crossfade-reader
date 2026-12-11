#include "RecentItems.h"

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO || defined(CF_HOST_TEST)

namespace cf::recent {

namespace {
// Zero-initialised before any static initialiser runs, so providers may register from theirs.
AudioProvider* providers[kMaxProviders];
int count;
}  // namespace

bool addProvider(AudioProvider* p) {
  if (!p || count >= kMaxProviders) return false;
  providers[count++] = p;
  return true;
}

int providerCount() { return count; }

AudioProvider* provider(const int index) { return index >= 0 && index < count ? providers[index] : nullptr; }

AudioProvider* providerFor(const Kind kind) {
  for (int i = 0; i < count; ++i) {
    if (providers[i]->kind() == kind) return providers[i];
  }
  return nullptr;
}

}  // namespace cf::recent

#endif
