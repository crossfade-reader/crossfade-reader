#pragma once

#include <cstddef>
#include <cstdio>
#include <cstring>

// Small fixed-size save blobs for apps, kept on the SD card under
// /.crosspoint/apps/<app>/<file> through the HAL storage.
//
// Each file holds one struct written as raw bytes:
// give it a magic/version field and check it after load(). Writes go through
// <file>.tmp and a rename, so a power cut mid-save keeps the previous copy.
namespace apps::storage {

constexpr const char* kAppsRoot = "/.crosspoint/apps";

// Builds "/.crosspoint/apps/<app>/<file>" into out. Returns false (and
// leaves out empty) when it does not fit or a name is empty / contains '/'.
inline bool buildPath(char* out, const size_t outSize, const char* app, const char* file) {
  if (!out || outSize == 0) return false;
  out[0] = '\0';
  const auto valid = [](const char* name) { return name && name[0] && !strchr(name, '/'); };
  if (!valid(app) || !valid(file)) return false;
  const int n = snprintf(out, outSize, "%s/%s/%s", kAppsRoot, app, file);
  if (n < 0 || static_cast<size_t>(n) >= outSize) {
    out[0] = '\0';
    return false;
  }
  return true;
}

// Reads exactly size bytes. Returns false if the file is missing or short.
bool load(const char* app, const char* file, void* data, size_t size);
bool save(const char* app, const char* file, const void* data, size_t size);
bool exists(const char* app, const char* file);
bool remove(const char* app, const char* file);

}  // namespace apps::storage
