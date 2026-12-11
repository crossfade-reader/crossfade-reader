#pragma once

// In-memory HalStorage for the to-do list test: just the calls TodoStore.cpp makes.
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>

struct HostFileData {
  std::vector<uint8_t> bytes;
};

class HalFile {
 public:
  HalFile() = default;
  HalFile(std::shared_ptr<HostFileData> data, const bool writable) : data_(std::move(data)), writable_(writable) {}
  int read(void* out, const size_t n) {
    if (!data_) return -1;
    const size_t avail = data_->bytes.size() - std::min(pos_, data_->bytes.size());
    const size_t k = std::min(n, avail);
    memcpy(out, data_->bytes.data() + pos_, k);
    pos_ += k;
    return static_cast<int>(k);
  }
  bool seekSet(const size_t p) {
    if (!data_ || p > data_->bytes.size()) return false;
    pos_ = p;
    return true;
  }
  size_t write(const void* in, const size_t n) {
    if (!data_ || !writable_) return 0;
    if (pos_ + n > data_->bytes.size()) data_->bytes.resize(pos_ + n);
    memcpy(data_->bytes.data() + pos_, in, n);
    pos_ += n;
    return n;
  }
  void flush() {}
  bool close() {
    data_.reset();
    pos_ = 0;
    return true;
  }

 private:
  std::shared_ptr<HostFileData> data_;
  size_t pos_ = 0;
  bool writable_ = false;
};

class HalStorage {
 public:
  static HalStorage& getInstance() {
    static HalStorage storage;
    return storage;
  }
  void reset() { files_.clear(); }
  bool mkdir(const char*, bool = true) { return true; }
  bool exists(const char* path) const { return files_.count(path) > 0; }
  bool remove(const char* path) { return files_.erase(path) > 0; }
  bool rename(const char* from, const char* to) {
    const auto it = files_.find(from);
    if (it == files_.end() || files_.count(to)) return false;  // like the card: no rename over a file
    files_[to] = it->second;
    files_.erase(it);
    return true;
  }
  bool openFileForRead(const char*, const char* path, HalFile& file) {
    const auto it = files_.find(path);
    if (it == files_.end()) return false;
    file = HalFile(it->second, false);
    return true;
  }
  bool openFileForWrite(const char*, const char* path, HalFile& file) {
    auto data = std::make_shared<HostFileData>();
    files_[path] = data;
    file = HalFile(data, true);
    return true;
  }
  // Test helpers.
  void put(const std::string& path, const std::string& text) {
    auto data = std::make_shared<HostFileData>();
    data->bytes.assign(text.begin(), text.end());
    files_[path] = data;
  }
  std::string text(const std::string& path) const {
    const auto it = files_.find(path);
    if (it == files_.end()) return "<missing>";
    return std::string(it->second->bytes.begin(), it->second->bytes.end());
  }

 private:
  std::map<std::string, std::shared_ptr<HostFileData>> files_;
};

#define Storage HalStorage::getInstance()
