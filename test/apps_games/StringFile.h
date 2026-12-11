#pragma once

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <string>

// A read-only in-memory file with the `read` shape LineReader expects.
struct StringFile {
  std::string data;
  size_t pos = 0;
  explicit StringFile(std::string text) : data(std::move(text)) {}
  int read(void* buf, const size_t count) {
    const size_t n = std::min(count, data.size() - pos);
    memcpy(buf, data.data() + pos, n);
    pos += n;
    return static_cast<int>(n);
  }
  void seek(const size_t p) { pos = std::min(p, data.size()); }
};
