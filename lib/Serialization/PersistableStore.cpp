#include "PersistableStore.h"

#include <HalStorage.h>
#include <Logging.h>
#include <ObfuscationUtils.h>

#include <cstring>
#include <limits>
#include <mutex>

#include "WriteMemo.h"

namespace {
// 5j: what each file last held, so a save that changes nothing does not touch the card (WriteMemo.h). The mutex is
// held across the card access of a write or a read, so the memo and the file cannot be recorded out of order by two
// tasks; nothing takes it on a path the screen is drawn from.
WriteMemo writeMemo;
std::mutex writeMemoMutex;
}  // namespace

bool PersistableStoreBase::writeDocToFile(const char* path, const JsonDocument& doc) {
  String json;
  serializeJson(doc, json);
  // String drops text it cannot allocate; a short result must not replace the file.
  if (json.length() != measureJson(doc)) {
    LOG_ERR("PERSIST", "Out of memory writing %s", path);
    return false;
  }
  std::lock_guard<std::mutex> lock(writeMemoMutex);
  // The same text as the file holds, and the file is still there (one directory look-up, no write).
  if (writeMemo.same(path, json.c_str(), json.length()) && Storage.exists(path)) {
    LOG_DBG("STORE", "%s unchanged (%u bytes): not written", path, static_cast<unsigned>(json.length()));
    return true;
  }
  const unsigned long t0 = millis();
  Storage.mkdir("/.crosspoint");
  if (!Storage.writeFile(path, json)) {
    writeMemo.forget(path);  // what the card holds now is not known: the next save writes
    LOG_ERR("PERSIST", "Failed to write %s", path);
    return false;
  }
  writeMemo.record(path, json.c_str(), json.length());
  LOG_DBG("STORE", "%s written: %u bytes in %lu ms", path, static_cast<unsigned>(json.length()), millis() - t0);
  return true;
}

bool PersistableStoreBase::readDocFromFile(const char* path, JsonDocument& doc) {
  std::lock_guard<std::mutex> lock(writeMemoMutex);
  if (!Storage.exists(path)) {
    writeMemo.forget(path);
    return false;  // Expected on first boot — not an error.
  }
  String json = Storage.readFile(path);
  if (json.isEmpty()) {
    writeMemo.forget(path);
    LOG_ERR("PERSIST", "Failed to read %s (empty)", path);
    return false;
  }
  auto error = deserializeJson(doc, json);
  if (error) {
    writeMemo.forget(path);
    LOG_ERR("PERSIST", "JSON parse error in %s: %s", path, error.c_str());
    return false;
  }
  // The first save after this load is compared against what the card holds.
  writeMemo.record(path, json.c_str(), json.length());
  return true;
}

std::string PersistableStoreBase::extractPassword(JsonVariantConst doc, bool& needsResave) {
  bool valid = false;
  return extractPassword(doc, needsResave, std::numeric_limits<size_t>::max(), valid);
}

std::string PersistableStoreBase::extractPassword(JsonVariantConst doc, bool& needsResave, const size_t maxLength,
                                                  bool& valid) {
  valid = true;
  bool ok = false;
  bool tooLong = false;
  std::string pass = obfuscation::deobfuscateFromBase64(doc["password_obf"] | "", maxLength, &ok, &tooLong);
  if (tooLong) {
    valid = false;
    return "";
  }
  if (!ok) {
    // Deobfuscation failed — fall back to legacy plaintext password.
    const char* legacyPassword = doc["password"] | "";
    const size_t legacyLength = strlen(legacyPassword);
    if (legacyLength > maxLength) {
      valid = false;
      return "";
    }
    pass.assign(legacyPassword, legacyLength);
    if (!pass.empty()) needsResave = true;
  }
  // A successfully decoded empty string is a legitimate value; preserve as-is.
  return pass;
}
