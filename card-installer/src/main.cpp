// The card installer (build 7b): the reader's factory app. The firmware stages a new image on the SD card, writes a
// job beside it, erases the boot selection and restarts; the bootloader, finding no selection, starts this program,
// which copies the image into the app slot and boots it (../src/network/CardUpdatePlan.h). It draws nothing: the
// e-ink panel keeps the firmware's last screen ("Updating... Do not power off!") without power. It logs to the USB
// serial port.
//
// Every start decides afresh from what is on the card and in the app slot, so a power cut at any point leads back
// here and on: until the copy is read back and checked, the boot selection stays empty and the reader keeps starting
// this program.

#include <Arduino.h>
#include <BoardConfig.h>
#include <PowerManager.h>
#include <SDCardManager.h>
#include <driver/gpio.h>
#include <esp_flash_partitions.h>
#include <esp_ota_ops.h>
#include <esp_partition.h>
#include <esp_rom_crc.h>
#include <esp_sleep.h>
#include <esp_system.h>
#include <mbedtls/sha256.h>
#include <spi_flash_mmap.h>

#include <cstdarg>
#include <cstring>

#include "CardUpdatePlan.h"
#include "FirmwareBoardName.h"

namespace {

using namespace cardupdate;

// The firmware's board tag, here too: the firmware checks the installer it embeds with the same scanner it checks
// firmware images with, so an installer built for another reader is never written to a factory slot. The start-up
// log prints it, which also keeps the linker from dropping it.
const char kBoardTag[] = "CROSSPOINT-BOARD-V1:" CROSSPOINT_BOARD_NAME ";";
constexpr char kBoardName[] = CROSSPOINT_BOARD_NAME;

constexpr size_t kChunk = 16 * 1024;
constexpr size_t kEraseBlock = 64 * 1024;
constexpr int kMountTries = 3;
constexpr int kBootSelectTries = 3;

// Internal RAM, word-aligned: the SD driver reads straight into it.
alignas(4) uint8_t g_buf[kChunk];

// --- Log ----------------------------------------------------------------------------------------------------------

void logLine(const char* level, const char* format, ...) {
  char line[256];
  const int head = snprintf(line, sizeof(line), "[%lu] [%s] [INSTALL] ", millis(), level);
  va_list args;
  va_start(args, format);
  vsnprintf(line + head, sizeof(line) - head, format, args);
  va_end(args);
  Serial.println(line);
}

#define LOGI(...) logLine("INF", __VA_ARGS__)
#define LOGE(...) logLine("ERR", __VA_ARGS__)

const char* hexOf(const uint8_t* sha, char out[kShaHexLen + 1]) {
  toHex(sha, kShaLen, out);
  return out;
}

// --- SHA-256 ------------------------------------------------------------------------------------------------------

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

// --- Flash --------------------------------------------------------------------------------------------------------

// The app slot: the first OTA app partition (the only one on a reader that updates by way of the card).
const esp_partition_t* appSlot() {
  return esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_0, nullptr);
}

// This program's own chip_id (image header offset 12): a firmware image for this reader carries the same.
uint16_t ownChip() {
  const esp_partition_t* self = esp_ota_get_running_partition();
  uint16_t id = 0xFFFF;
  if (!self || esp_partition_read(self, 12, &id, sizeof(id)) != ESP_OK) return 0xFFFF;
  return id;
}

struct SlotState {
  bool valid = false;   // a whole image whose own SHA-256 matches
  bool staged = false;  // ... and it is the job's image
};

// One pass over the app slot: the image's own structure and SHA-256 and, with a job, the SHA-256 of its first
// job->size bytes.
SlotState checkSlot(const esp_partition_t* slot, const Job* job) {
  const uint32_t started = millis();
  ImageWalker::Expect expect;
  expect.chip = ownChip();
  expect.limit = slot->size;
  Sha256 body;
  Sha256 prefix;
  ImageWalker walker(expect, &Sha256::feed, &body);
  const size_t prefixLen = job ? job->size : 0;
  size_t offset = 0;
  bool readOk = true;
  while (offset < slot->size && !walker.failed() && (!walker.ended() || offset < prefixLen)) {
    const size_t want = std::min<size_t>(kChunk, slot->size - offset);
    if (esp_partition_read(slot, offset, g_buf, want) != ESP_OK) {
      LOGE("app slot: read failed at %u", static_cast<unsigned>(offset));
      readOk = false;
      break;
    }
    if (!walker.ended()) walker.feed(g_buf, want);
    if (offset < prefixLen) prefix.update(g_buf, std::min<size_t>(want, prefixLen - offset));
    offset += want;
    if (offset % (16 * kChunk) == 0) delay(1);  // the idle task's turn, for the task watchdog
  }
  SlotState state;
  const ImageCheck check = readOk ? walker.finish() : ImageCheck::Short;
  uint8_t digest[kShaLen];
  body.finish(digest);
  state.valid = check == ImageCheck::Ok && (!walker.hashAppended() || memcmp(digest, walker.trailer(), kShaLen) == 0);
  if (state.valid && job && walker.imageSize() == job->size) {
    prefix.finish(digest);
    state.staged = memcmp(digest, job->sha, kShaLen) == 0;
  }
  LOGI("app slot @0x%x: %s (%s, %u bytes), %s the job's image, %lu ms", static_cast<unsigned>(slot->address),
       state.valid ? "whole" : "not whole", imageCheckName(check), static_cast<unsigned>(walker.imageSize()),
       state.staged ? "is" : "is not", static_cast<unsigned long>(millis() - started));
  return state;
}

// Points the bootloader at `slot` with a fresh entry in the inactive otadata sector, read back after writing. VALID
// rather than NEW: the copy has been checked, and a bootloader built with rollback must not undo it because the app
// did not confirm itself.
bool selectBoot(const esp_partition_t* slot) {
  const esp_partition_t* otadata =
      esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_OTA, nullptr);
  if (!otadata || otadata->size < 2 * SPI_FLASH_SEC_SIZE) {
    LOGE("boot select: no otadata partition");
    return false;
  }
  esp_ota_select_entry_t entries[2];
  if (esp_partition_read(otadata, 0, &entries[0], sizeof(entries[0])) != ESP_OK ||
      esp_partition_read(otadata, SPI_FLASH_SEC_SIZE, &entries[1], sizeof(entries[1])) != ESP_OK) {
    LOGE("boot select: otadata read failed");
    return false;
  }
  int active = -1;
  uint32_t activeSeq = 0;
  for (int i = 0; i < 2; i++) {
    const esp_ota_select_entry_t& e = entries[i];
    if (e.ota_seq == UINT32_MAX) continue;
    if (e.crc != esp_rom_crc32_le(UINT32_MAX, reinterpret_cast<const uint8_t*>(&e.ota_seq), sizeof(e.ota_seq)))
      continue;
    if (e.ota_state == ESP_OTA_IMG_INVALID || e.ota_state == ESP_OTA_IMG_ABORTED) continue;
    if (active < 0 || e.ota_seq > activeSeq) {
      active = i;
      activeSeq = e.ota_seq;
    }
  }
  // The bootloader boots OTA slot (seq - 1) % <number of OTA slots>.
  uint32_t slots = 0;
  for (int t = ESP_PARTITION_SUBTYPE_APP_OTA_MIN; t < ESP_PARTITION_SUBTYPE_APP_OTA_MAX; t++) {
    if (esp_partition_find_first(ESP_PARTITION_TYPE_APP, static_cast<esp_partition_subtype_t>(t), nullptr)) slots++;
  }
  const uint32_t index = static_cast<uint32_t>(slot->subtype - ESP_PARTITION_SUBTYPE_APP_OTA_MIN);
  if (slots == 0 || index >= slots) {
    LOGE("boot select: slot index %u of %u OTA slots", static_cast<unsigned>(index), static_cast<unsigned>(slots));
    return false;
  }
  uint32_t seq = activeSeq + 1;
  while ((seq - 1) % slots != index) seq++;
  esp_ota_select_entry_t next;
  memset(&next, 0xFF, sizeof(next));
  next.ota_seq = seq;
  next.ota_state = ESP_OTA_IMG_VALID;
  next.crc = esp_rom_crc32_le(UINT32_MAX, reinterpret_cast<const uint8_t*>(&next.ota_seq), sizeof(next.ota_seq));
  const int target = active == 0 ? 1 : 0;
  const size_t at = static_cast<size_t>(target) * SPI_FLASH_SEC_SIZE;
  esp_ota_select_entry_t check;
  if (esp_partition_erase_range(otadata, at, SPI_FLASH_SEC_SIZE) != ESP_OK ||
      esp_partition_write(otadata, at, &next, sizeof(next)) != ESP_OK ||
      esp_partition_read(otadata, at, &check, sizeof(check)) != ESP_OK || memcmp(&check, &next, sizeof(next)) != 0) {
    LOGE("boot select: otadata sector %d write failed", target);
    return false;
  }
  LOGI("boot select: otadata sector %d seq %u -> %s @0x%x", target, static_cast<unsigned>(seq), slot->label,
       static_cast<unsigned>(slot->address));
  return true;
}

// --- Card ---------------------------------------------------------------------------------------------------------

SDCardManager& card() { return SDCardManager::getInstance(); }

bool mountCard() {
  for (int i = 1; i <= kMountTries; i++) {
    if (card().begin()) {
      LOGI("card mounted (try %d)", i);
      return true;
    }
    LOGE("card mount failed (try %d of %d)", i, kMountTries);
    delay(300);
  }
  return false;
}

// A small text file, whole. False when it is missing, empty, too large for `cap` or unreadable.
bool readText(const char* path, char* text, const size_t cap, size_t& len) {
  len = 0;
  if (!card().exists(path)) return false;
  FsFile file = card().open(path, O_RDONLY);
  if (!file) return false;
  const size_t size = file.fileSize();
  const bool ok = size > 0 && size < cap && file.read(text, size) == static_cast<int>(size);
  file.close();
  if (!ok) return false;
  text[size] = '\0';
  len = size;
  return true;
}

bool writeText(const char* path, const char* text) {
  if (!card().ensureDirectoryExists(kDir)) return false;
  return card().writeFile(path, String(text));
}

void removeFile(const char* path) {
  // writeFile() keeps a .tmp and a .bak beside its files while it replaces them.
  char sibling[96];
  for (const char* suffix : {"", ".tmp", ".bak"}) {
    snprintf(sibling, sizeof(sibling), "%s%s", path, suffix);
    if (card().exists(sibling) && !card().remove(sibling)) LOGE("could not remove %s", sibling);
  }
}

// Everything but the result: the job is over, whichever way.
void clearJob() {
  for (const char* path : kAllPaths) {
    if (path != kResultPath) removeFile(path);
  }
  card().syncFilesystem();
}

void writeResult(const Outcome outcome, const Reason reason, const uint32_t attempts, const Job* job) {
  Result result;
  result.outcome = outcome;
  result.reason = reason;
  result.attempts = attempts;
  if (job) snprintf(result.version, sizeof(result.version), "%s", job->version);
  char text[192];
  if (formatResult(result, text, sizeof(text)) == 0 || !writeText(kResultPath, text)) {
    LOGE("could not write the result (%s, %s)", outcomeToken(outcome), reasonToken(reason));
    return;
  }
  LOGI("result: %s, %s, %u attempts", outcomeToken(outcome), reasonToken(reason), static_cast<unsigned>(attempts));
}

// firmware.bin against the job, before anything is erased: its size, its structure, chip and board, its own
// SHA-256, and the SHA-256 of the whole file.
Reason checkStaged(const Job& job, const esp_partition_t* slot) {
  if (job.size > slot->size) {
    LOGE("staged image: %u bytes, the app slot takes %u", static_cast<unsigned>(job.size),
         static_cast<unsigned>(slot->size));
    return Reason::TooLarge;
  }
  FsFile file = card().open(kImagePath, O_RDONLY);
  if (!file) {
    LOGE("staged image: %s missing", kImagePath);
    return Reason::NoImage;
  }
  const size_t size = file.fileSize();
  if (size != job.size) {
    file.close();
    LOGE("staged image: %u bytes, the job says %u", static_cast<unsigned>(size), static_cast<unsigned>(job.size));
    return Reason::Size;
  }
  const uint32_t started = millis();
  ImageWalker::Expect expect;
  expect.chip = ownChip();
  expect.board = kBoardName;
  expect.boardLen = strlen(kBoardName);
  expect.limit = slot->size;
  expect.fileSize = size;
  Sha256 whole;
  Sha256 body;
  ImageWalker walker(expect, &Sha256::feed, &body);
  size_t done = 0;
  while (done < size) {
    const size_t want = std::min<size_t>(kChunk, size - done);
    if (file.read(g_buf, want) != static_cast<int>(want)) {
      file.close();
      LOGE("staged image: read failed at %u", static_cast<unsigned>(done));
      return Reason::NoImage;
    }
    whole.update(g_buf, want);
    done += want;
    if (!walker.feed(g_buf, want)) break;
  }
  file.close();
  const ImageCheck check = walker.finish();
  if (check != ImageCheck::Ok) {
    LOGE("staged image: %s (chip 0x%04x, board tag '%s')", imageCheckName(check), walker.chip(), walker.tags().found());
    return reasonFor(check);
  }
  uint8_t digest[kShaLen];
  if (walker.hashAppended()) {
    body.finish(digest);
    if (memcmp(digest, walker.trailer(), kShaLen) != 0) {
      LOGE("staged image: its own SHA-256 does not match its contents");
      return Reason::Image;
    }
  }
  whole.finish(digest);
  char hex[kShaHexLen + 1];
  if (memcmp(digest, job.sha, kShaLen) != 0) {
    LOGE("staged image: SHA-256 %s, the job says another", hexOf(digest, hex));
    return Reason::Sha256;
  }
  LOGI("staged image: %u bytes, SHA-256 %s, board '%s', checked in %lu ms", static_cast<unsigned>(size),
       hexOf(digest, hex), walker.tags().matched() ? kBoardName : "(no tag)",
       static_cast<unsigned long>(millis() - started));
  return Reason::None;
}

// Erases the app slot just ahead of the writes, copies firmware.bin in, and reads the copy back. The bytes written
// are hashed too: a card that reads differently now than at the check is caught before the read-back.
Reason copyToSlot(const Job& job, const esp_partition_t* slot) {
  FsFile file = card().open(kImagePath, O_RDONLY);
  if (!file || file.fileSize() != job.size) {
    if (file) file.close();
    LOGE("copy: %s missing or changed", kImagePath);
    return Reason::NoImage;
  }
  const uint32_t started = millis();
  LOGI("copy: %u bytes into %s @0x%x", static_cast<unsigned>(job.size), slot->label,
       static_cast<unsigned>(slot->address));
  Sha256 written;
  size_t offset = 0;
  size_t erased = 0;
  size_t nextLog = 0;
  while (offset < job.size) {
    if (offset >= erased) {
      const size_t len = std::min<size_t>(kEraseBlock, slot->size - erased);
      if (esp_partition_erase_range(slot, erased, len) != ESP_OK) {
        file.close();
        LOGE("copy: erase failed at %u", static_cast<unsigned>(erased));
        return Reason::Erase;
      }
      erased += len;
    }
    const size_t want = std::min<size_t>(kChunk, job.size - offset);
    if (file.read(g_buf, want) != static_cast<int>(want)) {
      file.close();
      LOGE("copy: card read failed at %u", static_cast<unsigned>(offset));
      return Reason::NoImage;
    }
    written.update(g_buf, want);
    if (esp_partition_write(slot, offset, g_buf, want) != ESP_OK) {
      file.close();
      LOGE("copy: write failed at %u", static_cast<unsigned>(offset));
      return Reason::Write;
    }
    offset += want;
    if (offset >= nextLog) {
      LOGI("copy: %u of %u bytes, %lu ms", static_cast<unsigned>(offset), static_cast<unsigned>(job.size),
           static_cast<unsigned long>(millis() - started));
      nextLog += job.size / 10;
    }
    delay(1);  // the idle task's turn, for the task watchdog
  }
  file.close();
  uint8_t digest[kShaLen];
  written.finish(digest);
  if (memcmp(digest, job.sha, kShaLen) != 0) {
    LOGE("copy: the card gave other bytes than at the check");
    return Reason::Sha256;
  }
  LOGI("copy: written in %lu ms; reading it back", static_cast<unsigned long>(millis() - started));
  if (!checkSlot(slot, &job).staged) {
    LOGE("copy: the read-back is not the image");
    return Reason::Verify;
  }
  return Reason::None;
}

// --- Endings ------------------------------------------------------------------------------------------------------

[[noreturn]] void restart() {
  LOGI("restarting");
  Serial.flush();
  delay(100);
  esp_restart();
}

// Keeps the board's power latches held through deep sleep, as the firmware's own sleep does, so a battery-latched
// reader stays powered for the power button to wake it.
void holdLatchesForSleep() {
  for (const int8_t pin : {BoardConfig::ACTIVE.power.latch0, BoardConfig::ACTIVE.power.latch1}) {
    if (pin < 0 || BoardConfig::latchConflictsWithBus(pin)) continue;
    const auto g = static_cast<gpio_num_t>(pin);
    gpio_hold_dis(g);
    pinMode(pin, OUTPUT);
    digitalWrite(pin, HIGH);
    gpio_hold_en(g);
  }
}

// The app slot is not whole and this start cannot finish it. Sleep until a person presses the power button: each
// such wake (or a power-on) is one more copy (kAutoAttempts). Nothing restarts on its own from here.
[[noreturn]] void waitForUser(const bool cardMounted, const Reason why, const uint32_t attempts, const Job* job) {
  if (cardMounted) {
    writeResult(Outcome::Waiting, why, attempts, job);
    card().syncFilesystem();
  }
  LOGE("waiting: the app slot is not whole (%s); the power button tries again", reasonToken(why));
  Serial.flush();
  delay(100);
  holdLatchesForSleep();
  freeink::PowerManager::powerDownRailsForSleep();
  freeink::PowerManager::deepSleepUntilPowerButton();
}

// Boots the app slot as it is. A result says why, unless nothing was asked (no job).
[[noreturn]] void bootApp(const esp_partition_t* slot, const bool cardMounted, const Reason why,
                          const uint32_t attempts, const Job* job) {
  if (cardMounted && why != Reason::NoJob) {
    writeResult(Outcome::Failed, why, attempts, job);
    clearJob();
  }
  for (int i = 0; i < kBootSelectTries; i++) {
    if (selectBoot(slot)) restart();
  }
  waitForUser(cardMounted, Reason::BootSelect, attempts, job);
}

// The app slot holds the job's image. The result and the cleared folder come first: a power cut before the boot
// selection leads back here with no job, and that boots the slot without a word.
[[noreturn]] void finalize(const esp_partition_t* slot, const uint32_t attempts, const Job& job) {
  writeResult(Outcome::Installed, Reason::None, attempts, &job);
  clearJob();
  for (int i = 0; i < kBootSelectTries; i++) {
    if (selectBoot(slot)) {
      LOGI("installed %s", job.version[0] ? job.version : "(no version)");
      restart();
    }
  }
  waitForUser(true, Reason::BootSelect, attempts, &job);
}

// --- The run ------------------------------------------------------------------------------------------------------

bool startedByUser() {
  const esp_reset_reason_t reset = esp_reset_reason();
  if (reset == ESP_RST_POWERON) return true;
  if (reset != ESP_RST_DEEPSLEEP) return false;
  const esp_sleep_wakeup_cause_t cause = esp_sleep_get_wakeup_cause();
  return cause == ESP_SLEEP_WAKEUP_EXT0 || cause == ESP_SLEEP_WAKEUP_EXT1 || cause == ESP_SLEEP_WAKEUP_GPIO;
}

// This program's last start ended in a panic or a watchdog reset.
bool crashedLastTime() {
  switch (esp_reset_reason()) {
    case ESP_RST_PANIC:
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT:
      return true;
    default:
      return false;
  }
}

[[noreturn]] void run() {
  const esp_partition_t* slot = appSlot();
  if (!slot) {
    LOGE("no app slot (ota_0) in the partition table");
    waitForUser(false, Reason::NoImage, 0, nullptr);
  }

  // After a crash here, a whole app slot boots without touching the card, so a fault in this program cannot keep the
  // reader from starting; the app finds its job with no result. A slot that is not whole goes on below: copying is
  // its only way back, and kAutoAttempts bounds the retries.
  if (crashedLastTime() && checkSlot(slot, nullptr).valid) {
    LOGE("the last start crashed (reset reason %d): booting the app slot as it is",
         static_cast<int>(esp_reset_reason()));
    bootApp(slot, false, Reason::None, 0, nullptr);
  }

  InstallerFacts facts;
  facts.userWake = startedByUser();
  Job job;
  char text[512];
  size_t len = 0;

  facts.cardMounted = mountCard();
  if (facts.cardMounted) {
    facts.jobPresent = card().exists(kJobPath);
    if (facts.jobPresent) {
      facts.jobValid = readText(kJobPath, text, sizeof(text), len) && parseJob(text, len, job);
      if (facts.jobValid && strcmp(job.board, kBoardName) != 0) {
        LOGE("job: for '%s', this installer is for '%s'", job.board, kBoardName);
        facts.jobValid = false;
      }
      char hex[kShaHexLen + 1];
      LOGI("job: %s, version '%s', %u bytes, SHA-256 %s", facts.jobValid ? "valid" : "not valid", job.version,
           static_cast<unsigned>(job.size), hexOf(job.sha, hex));
    } else {
      LOGI("job: none");
    }
    const bool attemptsPresent = readText(kAttemptsPath, text, sizeof(text), len);
    facts.attempts = parseAttempts(attemptsPresent || card().exists(kAttemptsPath), text, len);
    if (facts.jobValid) facts.imageProblem = checkStaged(job, slot);
  }
  const bool imageReady = facts.jobValid && facts.imageProblem == Reason::None;
  const SlotState state = checkSlot(slot, imageReady ? &job : nullptr);
  facts.appValid = state.valid;
  facts.appIsStaged = state.staged;

  Reason lastCopyProblem = Reason::None;
  for (;;) {
    const InstallerDecision decision = decide(facts);
    LOGI("decision: %s (%s); card %s, job %s, image %s, app slot %s, attempts %u, %s", stepName(decision.step),
         reasonToken(decision.reason), facts.cardMounted ? "mounted" : "missing",
         !facts.jobPresent ? "none"
         : facts.jobValid  ? "valid"
                           : "not valid",
         reasonToken(facts.imageProblem),
         facts.appIsStaged ? "holds the image"
         : facts.appValid  ? "whole"
                           : "not whole",
         static_cast<unsigned>(facts.attempts), facts.userWake ? "started by the user" : "started by a reset");
    // Out of attempts after copies that failed in this start: the result names how the last one failed.
    const Reason why =
        decision.reason == Reason::GaveUp && lastCopyProblem != Reason::None ? lastCopyProblem : decision.reason;
    switch (decision.step) {
      case Step::BootApp:
        bootApp(slot, facts.cardMounted, why, facts.attempts, facts.jobValid ? &job : nullptr);
      case Step::Finalize:
        finalize(slot, facts.attempts, job);
      case Step::Wait:
        waitForUser(facts.cardMounted, why, facts.attempts, facts.jobValid ? &job : nullptr);
      case Step::Install:
        break;
    }
    // Counted before the erase, so a copy cut short by a reset or a power cut still counts.
    char count[16];
    if (formatAttempts(facts.attempts + 1, count, sizeof(count)) == 0 || !writeText(kAttemptsPath, count)) {
      LOGE("could not record attempt %u: no copy without it", static_cast<unsigned>(facts.attempts + 1));
      if (facts.appValid) bootApp(slot, true, Reason::CardWrite, facts.attempts, &job);
      waitForUser(true, Reason::CardWrite, facts.attempts, &job);
    }
    facts.attempts++;
    LOGI("attempt %u", static_cast<unsigned>(facts.attempts));
    const Reason copy = copyToSlot(job, slot);
    if (copy == Reason::None) {
      facts.appValid = true;
      facts.appIsStaged = true;
      continue;
    }
    LOGE("attempt %u failed: %s", static_cast<unsigned>(facts.attempts), reasonToken(copy));
    lastCopyProblem = copy;
    facts.userWake = false;  // a wake gives one copy
    facts.imageProblem = checkStaged(job, slot);
    const SlotState after = checkSlot(slot, facts.imageProblem == Reason::None ? &job : nullptr);
    facts.appValid = after.valid;
    facts.appIsStaged = after.staged;
  }
}

}  // namespace

void setup() {
  // First, before anything slow: a battery-latched reader powers off when its latch is not driven.
  BoardConfig::holdPowerRails();
  Serial.begin(115200);
  Serial.setTxTimeoutMs(1);
  // With a cable in, give the host a moment to reopen the port after the restart, so the log starts at the top.
  if (HWCDC::isPlugged()) {
    const uint32_t since = millis();
    while (!Serial && millis() - since < 1500) delay(10);
  }
  LOGI("CrossFade card installer, %s, job format 1; reset reason %d, wake cause %d", kBoardTag,
       static_cast<int>(esp_reset_reason()), static_cast<int>(esp_sleep_get_wakeup_cause()));
  run();
}

void loop() {}
