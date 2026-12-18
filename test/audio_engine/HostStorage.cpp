// The in-memory SD card of stubs/HalStorage.h.
#include <HalStorage.h>

namespace {
std::string parentOf(const std::string& path) {
  const size_t slash = path.rfind('/');
  return slash == std::string::npos || slash == 0 ? std::string("/") : path.substr(0, slash);
}
}  // namespace

size_t HalFile::getName(char* name, const size_t len) {
  const size_t slash = path_.rfind('/');
  const std::string base = slash == std::string::npos ? path_ : path_.substr(slash + 1);
  snprintf(name, len, "%s", base.c_str());
  return strlen(name);
}

uint64_t HalFile::fileSize64() {
  std::lock_guard<std::mutex> lock(Storage.mutex());
  return data_ ? data_->bytes.size() : 0;
}

bool HalFile::seek64(const uint64_t pos) {
  std::lock_guard<std::mutex> lock(Storage.mutex());
  if (!data_ || pos > data_->bytes.size()) return false;
  pos_ = pos;
  return true;
}

int HalFile::read(void* buf, const size_t count) {
  std::lock_guard<std::mutex> lock(Storage.mutex());
  if (!data_) return -1;
  const uint64_t size = data_->bytes.size();
  const size_t n = static_cast<size_t>(std::min<uint64_t>(count, size - std::min(pos_, size)));
  if (n) memcpy(buf, data_->bytes.data() + pos_, n);
  pos_ += n;
  return static_cast<int>(n);
}

size_t HalFile::write(const void* buf, const size_t count) {
  std::lock_guard<std::mutex> lock(Storage.mutex());
  if (!data_ || !writable_) return 0;
  if (!Storage.change()) return 0;  // the card is gone
  if (append_) pos_ = data_->bytes.size();
  if (pos_ + count > data_->bytes.size()) data_->bytes.resize(pos_ + count);
  memcpy(data_->bytes.data() + pos_, buf, count);
  pos_ += count;
  data_->modified = Storage.tick();
  return count;
}

HalFile HalFile::openNextFile() {
  if (!dir_ || child_ >= children_.size()) return HalFile{};
  return Storage.open(children_[child_++].c_str(), O_RDONLY);
}

HalFile HalStorage::open(const char* path, const int flags) {
  std::lock_guard<std::mutex> lock(mutex_);
  HalFile f;
  f.path_ = path;
  const auto it = files_.find(path);
  if (it == files_.end()) {
    const bool isDir = dirs_.count(path) > 0 || strcmp(path, "/") == 0;
    if (isDir) {
      f.dir_ = true;
      const std::string prefix = std::string(path) == "/" ? "/" : std::string(path) + "/";
      std::set<std::string> names;
      for (const auto& e : files_) {
        if (e.first.compare(0, prefix.size(), prefix) == 0 && e.first.find('/', prefix.size()) == std::string::npos) {
          names.insert(e.first);
        }
      }
      for (const auto& d : dirs_) {
        if (d.compare(0, prefix.size(), prefix) == 0 && d.find('/', prefix.size()) == std::string::npos)
          names.insert(d);
      }
      f.children_.assign(names.begin(), names.end());
      return f;
    }
    if (!(flags & O_CREAT) || !change()) return HalFile{};
    auto data = std::make_shared<HostFileData>();
    data->modified = tick();
    files_[path] = data;
    for (std::string d = parentOf(path); d != "/"; d = parentOf(d)) dirs_.insert(d);
    f.data_ = data;
  } else {
    f.data_ = it->second;
    if ((flags & O_TRUNC) && !f.data_->bytes.empty()) {
      if (!change()) return HalFile{};
      f.data_->bytes.clear();
    }
  }
  const int mode = flags & O_ACCMODE;
  f.writable_ = mode == O_WRONLY || mode == O_RDWR;
  f.append_ = (flags & O_APPEND) != 0;
  return f;
}

bool HalStorage::mkdir(const char* path, bool) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (dirs_.count(path)) return true;
  if (!change()) return false;
  for (std::string d = path; d != "/" && !d.empty(); d = parentOf(d)) dirs_.insert(d);
  return true;
}

bool HalStorage::exists(const char* path) {
  std::lock_guard<std::mutex> lock(mutex_);
  return files_.count(path) > 0 || dirs_.count(path) > 0;
}

bool HalStorage::remove(const char* path) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!files_.count(path)) return false;
  if (!change()) return false;
  files_.erase(path);
  return true;
}

bool HalStorage::rename(const char* from, const char* to) {
  std::lock_guard<std::mutex> lock(mutex_);
  const auto it = files_.find(from);
  if (it == files_.end() || files_.count(to)) return false;  // FAT: never onto an existing name
  if (!change()) return false;
  files_[to] = it->second;
  files_.erase(from);
  return true;
}

void HalStorage::put(const std::string& path, std::vector<uint8_t> bytes) {
  std::lock_guard<std::mutex> lock(mutex_);
  auto data = std::make_shared<HostFileData>();
  data->bytes = std::move(bytes);
  data->modified = tick();
  files_[path] = std::move(data);
  for (std::string d = parentOf(path); d != "/"; d = parentOf(d)) dirs_.insert(d);
}

bool HalStorage::get(const std::string& path, std::vector<uint8_t>& out) {
  std::lock_guard<std::mutex> lock(mutex_);
  const auto it = files_.find(path);
  if (it == files_.end()) return false;
  out = it->second->bytes;
  return true;
}

bool HalStorage::removeDir(const char* path) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!dirs_.count(path)) return false;
  if (!change()) return false;
  const std::string prefix = std::string(path) + "/";
  for (auto it = files_.begin(); it != files_.end();) {
    it = it->first.compare(0, prefix.size(), prefix) == 0 ? files_.erase(it) : std::next(it);
  }
  for (auto it = dirs_.begin(); it != dirs_.end();) {
    it = (*it == path || it->compare(0, prefix.size(), prefix) == 0) ? dirs_.erase(it) : std::next(it);
  }
  return true;
}
