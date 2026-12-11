#pragma once

#include <I18n.h>

#include <cstddef>

#include "components/themes/BaseTheme.h"

// Extra rows for the Home menu, after the built-in ones. An optional feature
// registers its entry once at start; Home lists the entries whose shown() is
// true and calls open() when one is chosen. The list homes (Classic, Lyra,
// RoundedRaff) draw them; the cover grid home has a fixed tab bar and does not.
namespace home_extras {

struct Entry {
  StrId label;
  UIIcon icon;
  bool (*shown)();  // asked each time Home is built; nullptr = always
  void (*open)();   // on the main task, from HomeActivity::loop()
};

inline constexpr size_t MAX_ENTRIES = 4;
inline Entry entries[MAX_ENTRIES] = {};
inline size_t entryCount = 0;

// False when the table is full.
inline bool add(const Entry& entry) {
  if (entryCount >= MAX_ENTRIES) return false;
  entries[entryCount++] = entry;
  return true;
}

// Number of entries shown now.
inline int count() {
  int n = 0;
  for (size_t i = 0; i < entryCount; ++i) {
    if (!entries[i].shown || entries[i].shown()) ++n;
  }
  return n;
}

// The index-th shown entry, or nullptr.
inline const Entry* at(int index) {
  for (size_t i = 0; i < entryCount; ++i) {
    if (entries[i].shown && !entries[i].shown()) continue;
    if (index-- == 0) return &entries[i];
  }
  return nullptr;
}

}  // namespace home_extras
