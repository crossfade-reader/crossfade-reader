#pragma once
// Host stub of the ESP32 NVS Preferences: an in-memory store, lost on exit.
#include <cstdint>
#include <map>
#include <string>

#include "WString.h"

class Preferences {
  static std::map<std::string, std::string>& store() {
    static std::map<std::string, std::string> s;
    return s;
  }
  std::string ns_;
  bool ro_ = false;
  std::string key(const char* k) const { return ns_ + "/" + k; }

 public:
  bool begin(const char* name, bool readOnly = false) {
    ns_ = name ? name : "";
    ro_ = readOnly;
    return true;
  }
  void end() {}
  bool clear() {
    for (auto it = store().begin(); it != store().end();) it = it->first.rfind(ns_ + "/", 0) == 0 ? store().erase(it) : std::next(it);
    return true;
  }
  bool remove(const char* k) { return store().erase(key(k)) > 0; }
  bool isKey(const char* k) const { return store().count(key(k)) > 0; }
  size_t putBytes(const char* k, const void* v, size_t n) {
    if (!ro_) store()[key(k)] = std::string(static_cast<const char*>(v), n);
    return n;
  }
  size_t getBytesLength(const char* k) const {
    auto it = store().find(key(k));
    return it == store().end() ? 0 : it->second.size();
  }
  size_t getBytes(const char* k, void* buf, size_t max) const {
    auto it = store().find(key(k));
    if (it == store().end()) return 0;
    const size_t n = it->second.size() < max ? it->second.size() : max;
    memcpy(buf, it->second.data(), n);
    return n;
  }
#define PREF_NUM(T, NAME)                                                          \
  size_t put##NAME(const char* k, T v) { return putBytes(k, &v, sizeof(T)); }      \
  T get##NAME(const char* k, T d = 0) const {                                     \
    T v = d;                                                                      \
    return getBytes(k, &v, sizeof(T)) == sizeof(T) ? v : d;                       \
  }
  PREF_NUM(uint8_t, UChar)
  PREF_NUM(int8_t, Char)
  PREF_NUM(uint16_t, UShort)
  PREF_NUM(int16_t, Short)
  PREF_NUM(uint32_t, UInt)
  PREF_NUM(int32_t, Int)
  PREF_NUM(uint64_t, ULong64)
  PREF_NUM(int64_t, Long64)
  PREF_NUM(float, Float)
  PREF_NUM(bool, Bool)
  size_t putString(const char* k, const char* v) { return putBytes(k, v, strlen(v)); }
  size_t putString(const char* k, const String& v) { return putString(k, v.c_str()); }
  String getString(const char* k, const String& d = String()) const {
    auto it = store().find(key(k));
    return it == store().end() ? d : String(it->second.c_str());
  }
};
