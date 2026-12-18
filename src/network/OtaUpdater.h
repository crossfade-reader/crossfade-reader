#pragma once

#include <string>

#include "CardUpdater.h"

class OtaUpdater {
  bool updateAvailable = false;
  std::string latestVersion;
  std::string otaUrl;
  std::string assetName;
  // The release's SHA256SUMS.txt, when it has one.
  std::string checksumsUrl;
  size_t otaSize = 0;
  size_t processedSize = 0;
  size_t totalSize = 0;
  // By way of the card (CardUpdater.h): the step under way, how the last try ended, and an image waiting for the
  // restart into the installer.
  cardupdate::Phase cardPhase = cardupdate::Phase::Download;
  cardupdate::Error cardError = cardupdate::Error::None;
  bool cardPending = false;

  cardupdate::Error expectedSha(cardupdate::Source& source) const;

 public:
  using ProgressCallback = void (*)(void* ctx);

  enum OtaUpdaterError {
    OK = 0,
    NO_UPDATE,
    HTTP_ERROR,
    JSON_PARSE_ERROR,
    UPDATE_OLDER_ERROR,
    INTERNAL_UPDATE_ERROR,
    OOM_ERROR,
    WRONG_DEVICE_ERROR,
    CARD_UPDATE_ERROR,  // by way of the card: lastCardError() says what
  };

  size_t getProcessedSize() const { return processedSize; }

  size_t getTotalSize() const { return totalSize; }

  OtaUpdater() = default;
  // The running firmware's number, as a release's tag is compared with it (CrossFade's own).
  static const char* currentVersion();
  bool isUpdateNewer() const;
  const std::string& getLatestVersion() const;
  OtaUpdaterError checkForUpdate();
  OtaUpdaterError installUpdate(ProgressCallback onProgress = nullptr, void* ctx = nullptr);

  // A reader with one app slot updates by way of the SD card when the build carries the installer (CardUpdater.h).
  static bool usesCard() { return cardupdate::possible(); }
  // By way of the card, from anywhere and whatever the version (the development console, CMD:UPDATE).
  OtaUpdaterError installFrom(const cardupdate::Source& source, ProgressCallback onProgress = nullptr,
                              void* ctx = nullptr);
  // After an OK install by way of the card: the image waits on the card, and cardupdate::handOver() and a restart
  // install it.
  bool cardInstallPending() const { return cardPending; }
  cardupdate::Phase getCardPhase() const { return cardPhase; }
  cardupdate::Error lastCardError() const { return cardError; }
};
