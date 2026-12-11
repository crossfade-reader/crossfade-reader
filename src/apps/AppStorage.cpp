#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include <HalStorage.h>
#include <Logging.h>

#include "AppStorage.h"

namespace apps::storage {

namespace {
constexpr size_t kPathMax = 96;
}  // namespace

bool load(const char* app, const char* file, void* data, const size_t size) {
  char path[kPathMax];
  if (!buildPath(path, sizeof(path), app, file)) return false;
  HalFile f = Storage.open(path, O_RDONLY);
  if (!f) {
    // save() removes the old file only after the .tmp copy is complete, so a
    // lone .tmp is a finished save that lost power before its rename.
    char temp[kPathMax + 4];
    snprintf(temp, sizeof(temp), "%s.tmp", path);
    f = Storage.open(temp, O_RDONLY);
  }
  if (!f) return false;  // Not saved yet: expected, not an error.
  const int read = f.read(data, size);
  f.close();
  if (read != static_cast<int>(size)) {
    LOG_ERR("APPS", "Short save file %s (%d of %u bytes)", path, read, static_cast<unsigned>(size));
    return false;
  }
  return true;
}

bool save(const char* app, const char* file, const void* data, const size_t size) {
  char path[kPathMax];
  char temp[kPathMax + 4];
  if (!buildPath(path, sizeof(path), app, file)) {
    LOG_ERR("APPS", "Bad save path %s/%s", app ? app : "", file ? file : "");
    return false;
  }
  snprintf(temp, sizeof(temp), "%s.tmp", path);
  char dir[kPathMax];
  snprintf(dir, sizeof(dir), "%s/%s", kAppsRoot, app);
  if (!Storage.ensureDirectoryExists(dir)) {
    LOG_ERR("APPS", "Cannot create %s", dir);
    return false;
  }

  HalFile f = Storage.open(temp, O_WRONLY | O_CREAT | O_TRUNC);
  if (!f) {
    LOG_ERR("APPS", "Cannot open %s", temp);
    return false;
  }
  const size_t written = f.write(data, size);
  f.flush();
  f.close();
  if (written != size) {
    LOG_ERR("APPS", "Write failed for %s", temp);
    Storage.remove(temp);
    return false;
  }
  // FAT rename does not replace an existing file.
  if (Storage.exists(path) && !Storage.remove(path)) {
    LOG_ERR("APPS", "Cannot replace %s", path);
    Storage.remove(temp);
    return false;
  }
  if (!Storage.rename(temp, path)) {
    LOG_ERR("APPS", "Cannot rename %s", temp);
    return false;
  }
  return true;
}

bool exists(const char* app, const char* file) {
  char path[kPathMax];
  return buildPath(path, sizeof(path), app, file) && Storage.exists(path);
}

bool remove(const char* app, const char* file) {
  char path[kPathMax];
  if (!buildPath(path, sizeof(path), app, file)) return false;
  return !Storage.exists(path) || Storage.remove(path);
}

}  // namespace apps::storage

#endif  // CROSSFADE_AUDIO
