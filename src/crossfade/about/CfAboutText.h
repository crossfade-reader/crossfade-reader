#pragma once

// Words for the About card and the Device info page that are worked out from data (pure; host-tested in
// test/crossfade_ui).

#include <cstddef>

namespace cf::about {

// CrossPoint's release number out of its version string: a development build's "2.0.0-dev-<branch>-<sha>" (whose
// branch and commit are CrossFade's, not CrossPoint's) gives "2.0.0"; any other string is kept as it is
// ("2.0.0", "2.0.0-rc+abc"). Writes at most cap - 1 characters and returns out.
const char* upstreamNumber(const char* version, char* out, size_t cap);

// The Device info "Earbuds" value for the remembered LE Audio devices: "None" for none, the names joined with ", "
// when that takes at most maxChars characters, otherwise "<n> remembered". A nameless device counts as "Unnamed".
// Writes at most cap - 1 characters and returns out.
const char* earbudsValue(const char* const* names, int count, size_t maxChars, char* out, size_t cap);

}  // namespace cf::about
