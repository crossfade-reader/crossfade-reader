#pragma once

// An SD card in memory for the src/audio host tests, with the two properties
// of the real one that the code under test has to survive:
//  - rename() fails when the target exists (FAT: there is no replace);
//  - power can go at any moment: powerCutAfter(n) lets n more changes through
//    and then ignores every later one, as if the card had been pulled.
// Every call takes one lock, like HalStorage's mutex: single calls are safe
// from two threads, a seek followed by a read is not.
#include <fcntl.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

struct HostFileData {
  std::vector<uint8_t> bytes;
  uint32_t modified = 0;
};

class HalStorage;

class HalFile {
 public:
  HalFile() = default;
  explicit operator bool() const { return isOpen(); }
  bool isOpen() const { return data_ != nullptr || dir_; }
  bool isDirectory() const { return dir_; }
  size_t getName(char* name, size_t len);
  size_t fileSize() { return static_cast<size_t>(fileSize64()); }
  uint64_t fileSize64();
  uint32_t modificationTime() { return data_ ? data_->modified : 0; }
  bool seek64(uint64_t pos);
  bool seek(const size_t pos) { return seek64(pos); }
  int read(void* buf, size_t count);
  size_t write(const void* buf, size_t count);
  void flush() {}
  bool close() {
    data_.reset();
    dir_ = false;
    pos_ = 0;
    return true;
  }
  HalFile openNextFile();

 private:
  friend class HalStorage;
  std::shared_ptr<HostFileData> data_;
  bool dir_ = false;
  bool writable_ = false;
  bool append_ = false;
  std::string path_;
  std::vector<std::string> children_;
  size_t child_ = 0;
  uint64_t pos_ = 0;
};

class HalStorage {
 public:
  static HalStorage& getInstance() {
    static HalStorage storage;
    return storage;
  }

  HalFile open(const char* path, int flags = O_RDONLY);
  bool mkdir(const char* path, bool = true);
  bool ensureDirectoryExists(const char* path) { return mkdir(path); }
  bool exists(const char* path);
  bool remove(const char* path);
  bool rename(const char* from, const char* to);
  // A folder and everything under it (as the device's and the simulator's removeDir).
  bool removeDir(const char* path);

  // --- Test helpers ---
  void reset() {
    std::lock_guard<std::mutex> lock(mutex_);
    files_.clear();
    dirs_.clear();
    changesLeft_ = -1;
    changes_ = 0;
  }
  void put(const std::string& path, std::vector<uint8_t> bytes);
  bool get(const std::string& path, std::vector<uint8_t>& out);
  // Lets `n` more changes (create, write, remove, rename, mkdir) happen, then none. -1: no cut.
  void powerCutAfter(const int n) {
    std::lock_guard<std::mutex> lock(mutex_);
    changesLeft_ = n;
  }
  int changes() {
    std::lock_guard<std::mutex> lock(mutex_);
    return changes_;
  }
  std::mutex& mutex() { return mutex_; }
  // Called with the lock held.
  bool change() {
    if (changesLeft_ == 0) return false;
    if (changesLeft_ > 0) changesLeft_--;
    changes_++;
    return true;
  }
  uint32_t tick() { return ++clock_; }

 private:
  friend class HalFile;
  std::mutex mutex_;
  std::map<std::string, std::shared_ptr<HostFileData>> files_;
  std::set<std::string> dirs_;
  int changesLeft_ = -1;
  int changes_ = 0;
  uint32_t clock_ = 1000;
};

#define Storage HalStorage::getInstance()
