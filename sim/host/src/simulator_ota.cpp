#include <Logging.h>

#if __has_include(<AppVersion.h>)
#include <AppVersion.h>
#endif

#ifdef CROSSINK_VERSION
#include <atomic>
#endif

#include "network/OtaUpdater.h"

#include <cstdlib>

// Settings > System shows "Check for updates" only where the card installer can work, never in the simulator;
// CF_SIM_UPDATE_ROW=1 shows the row for pictures of the page (network/CardUpdater.h).
bool cardupdate::possible() {
  const char *v = std::getenv("CF_SIM_UPDATE_ROW");
  return v && v[0] == '1';
}

bool OtaUpdater::isUpdateNewer() const { return false; }
const std::string &OtaUpdater::getLatestVersion() const {
  static const std::string version = "dev-simulator";
  return version;
}

OtaUpdater::OtaUpdaterError OtaUpdater::checkForUpdate() {
  LOG_DBG("OTA", "[SIM] OTA check is non-destructive; reporting no update");
  return NO_UPDATE;
}

#ifdef CROSSINK_VERSION
OtaUpdater::OtaUpdaterError
OtaUpdater::installUpdate(ProgressCallback onProgress, void *ctx,
                          std::atomic<bool> *cancelRequested) {
  LOG_DBG("OTA", "[SIM] OTA install is not supported in the native simulator");
  processedSize = 1;
  totalSize = 1;
  if (onProgress)
    onProgress(ctx);
  if (cancelRequested && cancelRequested->load())
    return CANCELLED_ERROR;
  return INTERNAL_UPDATE_ERROR;
}
#else
OtaUpdater::OtaUpdaterError
OtaUpdater::installUpdate(ProgressCallback onProgress, void *ctx) {
  LOG_DBG("OTA", "[SIM] OTA install is not supported in the native simulator");
  processedSize = 1;
  totalSize = 1;
  if (onProgress)
    onProgress(ctx);
  return INTERNAL_UPDATE_ERROR;
}
#endif

// No update by way of the card in the simulator (no installer, no factory slot).
OtaUpdater::OtaUpdaterError
OtaUpdater::installFrom(const cardupdate::Source &, ProgressCallback, void *) {
  LOG_DBG("OTA", "[SIM] an update by way of the card is not supported in the native simulator");
  return INTERNAL_UPDATE_ERROR;
}

// The running version, as OtaUpdater.cpp reports it (6f S5 added the call without a simulator definition).
const char *OtaUpdater::currentVersion() {
#ifdef CROSSFADE_VERSION
  return CROSSFADE_VERSION;
#else
  return CROSSPOINT_VERSION;
#endif
}
