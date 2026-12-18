#include "CardUpdater.h"

#if CF_CARD_INSTALLER

// clang-format off
// HttpDownloader.h pulls Arduino/SdFat, whose macros collide with lwip's ip4_addr.h unless seen first (OtaUpdater.cpp).
#include "HttpDownloader.h"
#include <Logging.h>
// clang-format on
#include <Arduino.h>
#include <HalStorage.h>
#include <esp_heap_caps.h>
#include <esp_ota_ops.h>
#include <esp_partition.h>
#include <mbedtls/sha256.h>
#include <spi_flash_mmap.h>

#include <algorithm>
#include <cstring>

#include "FirmwareBoardTag.h"
#include "FirmwareFlasher.h"
#include "audio/AudioConfig.h"
#if CROSSFADE_AUDIO
#include "crossfade/about/CfVersion.h"
#endif

// The installer's image, assembled into this firmware by scripts/card_installer.py.
extern "C" const uint8_t cf_card_installer_start[];
extern "C" const uint8_t cf_card_installer_end[];

namespace cardupdate {

namespace {

// Internal RAM: flash writes cannot read their source from PSRAM, and 8 KB keeps clear of what Wi-Fi needs.
constexpr size_t kChunk = 8 * 1024;
// Room left on the card beside the image, for the FAT and everything else the reader writes.
constexpr uint64_t kSpaceMargin = 1024 * 1024;

class Sha256 {
 public:
  Sha256() {
    mbedtls_sha256_init(&ctx_);
    mbedtls_sha256_starts(&ctx_, /*is224=*/0);
  }
  ~Sha256() { mbedtls_sha256_free(&ctx_); }
  Sha256(const Sha256&) = delete;
  Sha256& operator=(const Sha256&) = delete;

  void update(const uint8_t* data, const size_t len) { mbedtls_sha256_update(&ctx_, data, len); }
  void finish(uint8_t out[kShaLen]) { mbedtls_sha256_finish(&ctx_, out); }
  static void feed(void* self, const uint8_t* data, const size_t len) { static_cast<Sha256*>(self)->update(data, len); }

 private:
  mbedtls_sha256_context ctx_;
};

struct Buffer {
  uint8_t* data = static_cast<uint8_t*>(heap_caps_malloc(kChunk, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
  Buffer() = default;
  Buffer(const Buffer&) = delete;
  Buffer& operator=(const Buffer&) = delete;
  ~Buffer() { heap_caps_free(data); }
};

const char* hexOf(const uint8_t* sha, char out[kShaHexLen + 1]) {
  toHex(sha, kShaLen, out);
  return out;
}

const esp_partition_t* appSlot() {
  return esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_0, nullptr);
}

const esp_partition_t* factorySlot() {
  return esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_FACTORY, nullptr);
}

size_t installerSize() { return static_cast<size_t>(cf_card_installer_end - cf_card_installer_start); }

void report(const ProgressSink& progress, const Phase phase, const size_t done, const size_t total) {
  if (progress.fn) progress.fn(progress.ctx, phase, done, total);
}

// What an image for this reader's app slot must be: this chip, this reader's board tag, no larger than the slot.
ImageWalker::Expect expectForApp(const size_t fileSize) {
  ImageWalker::Expect expect;
  expect.chip = firmware_flash::runningPartitionChipId();
  expect.board = board_tag::boardName();
  expect.boardLen = board_tag::boardNameLen();
  const esp_partition_t* slot = appSlot();
  expect.limit = slot ? slot->size : 0;
  expect.fileSize = fileSize;
  return expect;
}

Error errorFor(const ImageCheck check) {
  switch (check) {
    case ImageCheck::Ok:
      return Error::None;
    case ImageCheck::WrongChip:
    case ImageCheck::WrongBoard:
      return Error::WrongDevice;
    case ImageCheck::TooLarge:
      return Error::TooLarge;
    default:
      return Error::Image;
  }
}

void removeWithSiblings(const char* path) {
  char sibling[96];
  for (const char* suffix : {"", ".tmp", ".bak"}) {
    snprintf(sibling, sizeof(sibling), "%s%s", path, suffix);
    if (Storage.exists(sibling) && !Storage.remove(sibling)) LOG_ERR("CARDUPD", "could not remove %s", sibling);
  }
}

void clearFolder() {
  for (const char* path : kAllPaths) removeWithSiblings(path);
}

bool enoughSpace(const size_t imageSize) {
  uint64_t used = 0;
  const uint64_t total = Storage.sdTotalBytes();
  if (total == 0 || !Storage.sdUsedBytes(used)) return true;  // not known: a full card shows up as a failed write
  const uint64_t free = total > used ? total - used : 0;
  const uint64_t need = static_cast<uint64_t>(imageSize) + kSpaceMargin;
  LOG_INF("CARDUPD", "card: %u MB free, %u MB needed", static_cast<unsigned>(free >> 20),
          static_cast<unsigned>((need + (1 << 20) - 1) >> 20));
  return free >= need;
}

// Writes the image to firmware.bin.part as it comes in, walking and hashing it on the way, so a wrong image stops
// the transfer early.
class Stager {
 public:
  explicit Stager(const Source& source) : source_(source), walker_(expectForApp(source.size), &Sha256::feed, &body_) {}

  bool open() {
    if (!Storage.ensureDirectoryExists(kDir) || !Storage.openFileForWrite("CARDUPD", kPartPath, file_)) {
      LOG_ERR("CARDUPD", "cannot create %s", kPartPath);
      return false;
    }
    return true;
  }

  bool write(const uint8_t* data, const size_t len) {
    whole_.update(data, len);
    if (!walker_.ended()) walker_.feed(data, len);
    if (walker_.failed()) return false;
    if (file_.write(data, len) != len) {
      LOG_ERR("CARDUPD", "card write failed at %u", static_cast<unsigned>(bytes_));
      cardFailed_ = true;
      return false;
    }
    bytes_ += len;
    return true;
  }

  // The checks once the last byte is in. The image goes from .part to firmware.bin only when they pass.
  Error finish(uint8_t digest[kShaLen]) {
    file_.flush();
    file_.close();
    whole_.finish(digest);
    if (cardFailed_) return Error::CardWrite;
    ImageCheck check = walker_.finish();
    if (check == ImageCheck::Ok && walker_.imageSize() != bytes_) check = ImageCheck::BadSize;
    if (check != ImageCheck::Ok) {
      LOG_ERR("CARDUPD", "image: %s after %u bytes (chip 0x%04x, board tag '%s')", imageCheckName(check),
              static_cast<unsigned>(bytes_), walker_.chip(), walker_.tags().found());
      return errorFor(check);
    }
    if (source_.size != 0 && bytes_ != source_.size) {
      LOG_ERR("CARDUPD", "image: %u bytes, the release says %u", static_cast<unsigned>(bytes_),
              static_cast<unsigned>(source_.size));
      return Error::Image;
    }
    uint8_t own[kShaLen];
    body_.finish(own);
    if (walker_.hashAppended() && memcmp(own, walker_.trailer(), kShaLen) != 0) {
      LOG_ERR("CARDUPD", "image: its own SHA-256 does not match its contents");
      return Error::Image;
    }
    char hex[kShaHexLen + 1];
    if (source_.haveSha && memcmp(digest, source_.sha, kShaLen) != 0) {
      char want[kShaHexLen + 1];
      LOG_ERR("CARDUPD", "image: SHA-256 %s, expected %s", hexOf(digest, hex), hexOf(source_.sha, want));
      return Error::Sha256;
    }
    LOG_INF("CARDUPD", "image: %u bytes, SHA-256 %s (%s), board '%s'", static_cast<unsigned>(bytes_),
            hexOf(digest, hex), source_.haveSha ? "as expected" : "no checksum to compare with",
            walker_.tags().matched() ? board_tag::boardName() : "(no tag)");
    return Error::None;
  }

  // A transfer that stopped: the file is closed unchecked (prepare() clears the folder).
  void abandon() { file_.close(); }

  bool walkerFailed() const { return walker_.failed(); }
  ImageCheck walkerProblem() const { return walker_.finish(); }
  bool cardFailed() const { return cardFailed_; }
  size_t bytes() const { return bytes_; }

 private:
  const Source& source_;
  Sha256 whole_;
  Sha256 body_;
  ImageWalker walker_;
  HalFile file_;
  size_t bytes_ = 0;
  bool cardFailed_ = false;
};

Error download(const Source& source, Stager& stager, const ProgressSink& progress) {
#if CROSSFADE_AUDIO
  const HttpDownloader::AgentOverride agent(cf::about::userAgent());
#endif
  // Whole-percent steps at most (each wakes the render task, see OtaUpdater::installUpdate); every 256 KB when the
  // size is not known.
  size_t lastStep = SIZE_MAX;
  const bool ok = HttpDownloader::fetchUrl(source.url, [&](const uint8_t* data, const size_t len) {
    if (!stager.write(data, len)) return false;
    const size_t step = source.size != 0
                            ? static_cast<size_t>(static_cast<uint64_t>(stager.bytes()) * 100 / source.size)
                            : stager.bytes() >> 18;
    if (step != lastStep) {
      lastStep = step;
      report(progress, Phase::Download, stager.bytes(), source.size);
    }
    return true;
  });
  if (stager.walkerFailed()) return errorFor(stager.walkerProblem());
  if (stager.cardFailed()) return Error::CardWrite;
  if (!ok) {
    LOG_ERR("CARDUPD", "download failed after %u bytes (HTTP %d)", static_cast<unsigned>(stager.bytes()),
            HttpDownloader::lastStatus());
    return Error::Download;
  }
  return Error::None;
}

Error copyFromCard(const Source& source, Stager& stager, const ProgressSink& progress) {
  HalFile in;
  if (!Storage.openFileForRead("CARDUPD", source.cardPath.c_str(), in)) return Error::CardWrite;
  const size_t size = in.fileSize();
  Buffer buf;
  if (!buf.data) return Error::CardWrite;
  size_t done = 0;
  while (done < size) {
    const size_t want = std::min(kChunk, size - done);
    if (in.read(buf.data, want) != static_cast<int>(want)) {
      LOG_ERR("CARDUPD", "%s: read failed at %u", source.cardPath.c_str(), static_cast<unsigned>(done));
      return Error::CardWrite;
    }
    if (!stager.write(buf.data, want)) break;
    done += want;
    if (done % (kChunk * 64) == 0 || done == size) report(progress, Phase::Download, done, size);
  }
  in.close();
  if (stager.walkerFailed()) return errorFor(stager.walkerProblem());
  if (stager.cardFailed()) return Error::CardWrite;
  return Error::None;
}

// firmware.bin read back from the card must be what came in.
Error readBack(const size_t size, const uint8_t expected[kShaLen], const ProgressSink& progress) {
  const uint32_t started = millis();
  HalFile in;
  if (!Storage.openFileForRead("CARDUPD", kImagePath, in) || in.fileSize() != size) {
    LOG_ERR("CARDUPD", "read-back: %s missing or not %u bytes", kImagePath, static_cast<unsigned>(size));
    return Error::CardWrite;
  }
  Buffer buf;
  if (!buf.data) return Error::CardWrite;
  Sha256 whole;
  Sha256 body;
  ImageWalker walker(expectForApp(size), &Sha256::feed, &body);
  size_t done = 0;
  while (done < size) {
    const size_t want = std::min(kChunk, size - done);
    if (in.read(buf.data, want) != static_cast<int>(want)) {
      LOG_ERR("CARDUPD", "read-back: read failed at %u", static_cast<unsigned>(done));
      return Error::CardWrite;
    }
    whole.update(buf.data, want);
    walker.feed(buf.data, want);
    done += want;
    if (done % (kChunk * 64) == 0 || done == size) report(progress, Phase::Verify, done, size);
  }
  in.close();
  uint8_t digest[kShaLen];
  whole.finish(digest);
  uint8_t own[kShaLen];
  body.finish(own);
  const ImageCheck check = walker.finish();
  if (check != ImageCheck::Ok || memcmp(digest, expected, kShaLen) != 0 ||
      (walker.hashAppended() && memcmp(own, walker.trailer(), kShaLen) != 0)) {
    LOG_ERR("CARDUPD", "read-back: not the image that came in (%s)", imageCheckName(check));
    return Error::CardWrite;
  }
  LOG_INF("CARDUPD", "read-back: %u bytes match, %lu ms", static_cast<unsigned>(size),
          static_cast<unsigned long>(millis() - started));
  return Error::None;
}

Error stage(const Source& source, const ProgressSink& progress, uint8_t digest[kShaLen], size_t& size) {
  const uint32_t started = millis();
  clearFolder();
  const esp_partition_t* slot = appSlot();
  if (!enoughSpace(source.size != 0 ? source.size : slot->size)) return Error::NoSpace;
  Stager stager(source);
  if (!stager.open()) return Error::CardWrite;
  LOG_INF("CARDUPD", "staging %s %s", source.url.empty() ? "card file" : "download",
          source.url.empty() ? source.cardPath.c_str() : HttpDownloader::addressForLog(source.url).c_str());
  Error err = source.url.empty() ? copyFromCard(source, stager, progress) : download(source, stager, progress);
  if (err != Error::None) {
    stager.abandon();
    return err;
  }
  err = stager.finish(digest);
  size = stager.bytes();
  if (err != Error::None) return err;
  LOG_INF("CARDUPD", "staged %u bytes in %lu ms", static_cast<unsigned>(size),
          static_cast<unsigned long>(millis() - started));
  if (!Storage.rename(kPartPath, kImagePath)) {
    LOG_ERR("CARDUPD", "cannot rename %s", kPartPath);
    return Error::CardWrite;
  }
  err = readBack(size, digest, progress);
  if (err != Error::None) return err;
  // For a person checking the card: sha256sum's own format.
  char hex[kShaHexLen + 1];
  char line[kShaHexLen + 32];
  snprintf(line, sizeof(line), "%s  firmware.bin\n", hexOf(digest, hex));
  if (!Storage.writeFile(kSumPath, String(line))) LOG_ERR("CARDUPD", "could not write %s", kSumPath);
  return Error::None;
}

// Reads `len` bytes of `part` from `offset` through `buf`, hashing them.
bool hashFlash(const esp_partition_t* part, const size_t len, uint8_t* buf, Sha256& sha, ImageWalker* walker) {
  for (size_t offset = 0; offset < len;) {
    const size_t want = std::min(kChunk, len - offset);
    if (esp_partition_read(part, offset, buf, want) != ESP_OK) return false;
    sha.update(buf, want);
    if (walker) walker->feed(buf, want);
    offset += want;
  }
  return true;
}

// The installer in the factory slot, written only when the slot holds anything else (an older installer, the
// vendor's program, nothing). The embedded image is checked first like any firmware image, the copy after.
Error putInstaller(const ProgressSink& progress) {
  const esp_partition_t* factory = factorySlot();
  const uint8_t* image = cf_card_installer_start;
  const size_t size = installerSize();
  if (!factory || size == 0 || size > factory->size) return Error::NotPossible;

  ImageWalker::Expect expect = expectForApp(size);
  expect.limit = factory->size;
  Sha256 whole;
  Sha256 body;
  ImageWalker walker(expect, &Sha256::feed, &body);
  walker.feed(image, size);
  whole.update(image, size);
  uint8_t digest[kShaLen];
  uint8_t own[kShaLen];
  whole.finish(digest);
  body.finish(own);
  const ImageCheck check = walker.finish();
  char hex[kShaHexLen + 1];
  if (check != ImageCheck::Ok || (walker.hashAppended() && memcmp(own, walker.trailer(), kShaLen) != 0)) {
    LOG_ERR("CARDUPD", "installer: the embedded image fails its check (%s, board tag '%s')", imageCheckName(check),
            walker.tags().found());
    return Error::Installer;
  }

  Buffer buf;
  if (!buf.data) return Error::Installer;
  Sha256 present;
  uint8_t presentDigest[kShaLen];
  if (hashFlash(factory, size, buf.data, present, nullptr)) {
    present.finish(presentDigest);
    if (memcmp(presentDigest, digest, kShaLen) == 0) {
      LOG_INF("CARDUPD", "installer: in place in '%s' @0x%x (%u bytes, SHA-256 %s)", factory->label,
              static_cast<unsigned>(factory->address), static_cast<unsigned>(size), hexOf(digest, hex));
      return Error::None;
    }
  }

  esp_app_desc_t desc;
  if (esp_ota_get_partition_description(factory, &desc) == ESP_OK) {
    LOG_INF("CARDUPD", "installer: factory slot '%s' @0x%x holds '%.32s' version '%.32s' (%.16s), replaced now",
            factory->label, static_cast<unsigned>(factory->address), desc.project_name, desc.version, desc.date);
  } else {
    LOG_INF("CARDUPD", "installer: factory slot '%s' @0x%x holds no app image", factory->label,
            static_cast<unsigned>(factory->address));
  }
  const uint32_t started = millis();
  const size_t eraseLen = (size + SPI_FLASH_SEC_SIZE - 1) & ~static_cast<size_t>(SPI_FLASH_SEC_SIZE - 1);
  if (esp_partition_erase_range(factory, 0, eraseLen) != ESP_OK) {
    LOG_ERR("CARDUPD", "installer: erase failed");
    return Error::Installer;
  }
  for (size_t offset = 0; offset < size;) {
    const size_t want = std::min(kChunk, size - offset);
    memcpy(buf.data, image + offset, want);
    if (esp_partition_write(factory, offset, buf.data, want) != ESP_OK) {
      LOG_ERR("CARDUPD", "installer: write failed at %u", static_cast<unsigned>(offset));
      return Error::Installer;
    }
    offset += want;
    report(progress, Phase::Installer, offset, size);
  }
  // Read back: the same bytes, and a whole image to the bootloader's eyes.
  Sha256 copy;
  Sha256 copyBody;
  ImageWalker copyWalker(expect, &Sha256::feed, &copyBody);
  uint8_t copyDigest[kShaLen];
  const bool read = hashFlash(factory, size, buf.data, copy, &copyWalker);
  copy.finish(copyDigest);
  copyBody.finish(own);
  if (!read || memcmp(copyDigest, digest, kShaLen) != 0 || copyWalker.finish() != ImageCheck::Ok ||
      (copyWalker.hashAppended() && memcmp(own, copyWalker.trailer(), kShaLen) != 0)) {
    LOG_ERR("CARDUPD", "installer: the copy in the factory slot is not the image");
    return Error::Installer;
  }
  LOG_INF("CARDUPD", "installer: written to '%s' @0x%x and read back (%u bytes, SHA-256 %s), %lu ms", factory->label,
          static_cast<unsigned>(factory->address), static_cast<unsigned>(size), hexOf(digest, hex),
          static_cast<unsigned long>(millis() - started));
  return Error::None;
}

Error writeJob(const uint8_t digest[kShaLen], const size_t size, const std::string& version) {
  Job job;
  job.size = static_cast<uint32_t>(size);
  memcpy(job.sha, digest, kShaLen);
  snprintf(job.board, sizeof(job.board), "%.*s", static_cast<int>(board_tag::boardNameLen()), board_tag::boardName());
  snprintf(job.version, sizeof(job.version), "%s", version.c_str());
  char text[256];
  if (formatJob(job, text, sizeof(text)) == 0 || !Storage.writeFile(kJobPath, String(text))) {
    LOG_ERR("CARDUPD", "could not write %s", kJobPath);
    return Error::CardWrite;
  }
  LOG_INF("CARDUPD", "job written: version '%s', %u bytes", job.version, static_cast<unsigned>(size));
  return Error::None;
}

}  // namespace

bool possible() {
  static const bool ok = [] {
    const esp_partition_t* running = esp_ota_get_running_partition();
    const esp_partition_t* next = esp_ota_get_next_update_partition(nullptr);
    const esp_partition_t* slot = appSlot();
    const esp_partition_t* factory = factorySlot();
    const bool secondSlot = running && next && next->address != running->address;
    const bool fits = running && slot && factory && running->address == slot->address && installerSize() > 0 &&
                      installerSize() <= factory->size;
    return choosePath(secondSlot, fits) == Path::Card;
  }();
  return ok;
}

Error prepare(const Source& source, const ProgressSink& progress) {
  if (!possible()) return Error::NotPossible;
  uint8_t digest[kShaLen];
  size_t size = 0;
  Error err = stage(source, progress, digest, size);
  if (err == Error::None) err = putInstaller(progress);
  if (err == Error::None) err = writeJob(digest, size, source.version);
  if (err != Error::None) {
    LOG_ERR("CARDUPD", "update stopped: %s", errorName(err));
    clearFolder();
  }
  return err;
}

Error handOver() {
  const esp_partition_t* otadata =
      esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_OTA, nullptr);
  if (!otadata || esp_partition_erase_range(otadata, 0, otadata->size) != ESP_OK) {
    LOG_ERR("CARDUPD", "could not erase the boot selection");
    return Error::BootSelect;
  }
  LOG_INF("CARDUPD", "boot selection erased: the installer in the factory slot starts next");
  return Error::None;
}

void abandon() { clearFolder(); }

BootReport takeBootReport() {
  if (!Storage.exists(kDir)) return {};
  const bool jobPresent = Storage.exists(kJobPath);
  Result result;
  bool parsed = false;
  std::string text;
  if (Storage.exists(kResultPath)) {
    parsed =
        Storage.readFileToString("CARDUPD", kResultPath, 512, text) && parseResult(text.data(), text.size(), result);
    if (!parsed) LOG_ERR("CARDUPD", "result file does not read");
  }
  const BootReport report = bootReport(parsed ? &result : nullptr, jobPresent);
  if (parsed) {
    LOG_INF("CARDUPD", "last update: %s (%s), %u attempts, version '%s'; running %s", outcomeToken(result.outcome),
            reasonToken(result.reason), static_cast<unsigned>(result.attempts), result.version,
#if CROSSFADE_AUDIO
            cf::about::crossfadeVersion()
#else
            CROSSPOINT_VERSION
#endif
    );
  } else if (jobPresent) {
    LOG_ERR("CARDUPD", "last update: a job was left with no result: the installer did not run");
  }
  clearFolder();
  return report;
}

}  // namespace cardupdate

#endif  // CF_CARD_INSTALLER
