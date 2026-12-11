#pragma once

// Log lines are kept so tests can look for them.
#include <cstdarg>
#include <cstdio>
#include <string>
#include <vector>

namespace hostlog {
inline std::vector<std::string>& lines() {
  static std::vector<std::string> l;
  return l;
}
inline void add(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
inline void add(const char* fmt, ...) {
  char buf[400];
  va_list args;
  va_start(args, fmt);
  vsnprintf(buf, sizeof(buf), fmt, args);
  va_end(args);
  lines().emplace_back(buf);
}
inline bool has(const char* text) {
  for (const auto& l : lines()) {
    if (l.find(text) != std::string::npos) return true;
  }
  return false;
}
}  // namespace hostlog

#define LOG_INF(tag, ...) hostlog::add(__VA_ARGS__)
#define LOG_ERR(tag, ...) hostlog::add(__VA_ARGS__)
#define LOG_DBG(tag, ...) hostlog::add(__VA_ARGS__)
