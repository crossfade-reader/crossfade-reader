#pragma once
#include "AudioFile.h"

namespace audio {
// Entries are reported with absolute paths. URLs and drive-letter paths are skipped. Return false from the
// callback to stop. Returns false only on a read error.
bool parseM3u(AudioFile& f, const char* playlistDir, bool (*onEntry)(const char* absPath, void* ctx), void* ctx);
}  // namespace audio
