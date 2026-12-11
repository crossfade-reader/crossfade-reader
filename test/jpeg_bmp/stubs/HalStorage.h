#pragma once
// Host stand-in for the HalFile calls the JPEG converter makes: a read-only file on the host.
#include <cstddef>
#include <cstdio>

class HalFile {
 public:
  HalFile() = default;
  ~HalFile() {
    if (f_) std::fclose(f_);
  }
  HalFile(const HalFile&) = delete;
  HalFile& operator=(const HalFile&) = delete;
  bool open(const char* path) {
    f_ = std::fopen(path, "rb");
    return f_ != nullptr;
  }
  explicit operator bool() const { return f_ != nullptr; }
  bool seek(size_t pos) { return f_ && std::fseek(f_, static_cast<long>(pos), SEEK_SET) == 0; }
  size_t size() const {
    if (!f_) return 0;
    const long at = std::ftell(f_);
    std::fseek(f_, 0, SEEK_END);
    const long n = std::ftell(f_);
    std::fseek(f_, at, SEEK_SET);
    return static_cast<size_t>(n);
  }
  int read(void* buf, size_t n) { return f_ ? static_cast<int>(std::fread(buf, 1, n, f_)) : -1; }

 private:
  std::FILE* f_ = nullptr;
};
