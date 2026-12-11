#include "CfIndexShortcuts.h"

#if CROSSFADE_AUDIO || defined(CF_HOST_TEST)

#include <cstdio>
#include <cstring>

namespace cf::home::index {

bool has(const Shortcuts& s, const char* id) {
  if (!id) return false;
  for (int i = 0; i < s.count; ++i) {
    if (strcmp(s.id[i], id) == 0) return true;
  }
  return false;
}

bool add(Shortcuts& s, const char* id) {
  if (!id || !*id || strlen(id) >= kIdMax || s.count >= kMaxShortcuts || has(s, id)) return false;
  snprintf(s.id[s.count++], kIdMax, "%s", id);
  return true;
}

bool remove(Shortcuts& s, const int index) {
  if (index < 0 || index >= s.count) return false;
  for (int i = index; i + 1 < s.count; ++i) memcpy(s.id[i], s.id[i + 1], kIdMax);
  s.count--;
  memset(s.id[s.count], 0, kIdMax);
  return true;
}

bool move(Shortcuts& s, const int index, const int delta) {
  const int other = index + delta;
  if ((delta != 1 && delta != -1) || index < 0 || index >= s.count || other < 0 || other >= s.count) return false;
  char held[kIdMax];
  memcpy(held, s.id[index], kIdMax);
  memcpy(s.id[index], s.id[other], kIdMax);
  memcpy(s.id[other], held, kIdMax);
  return true;
}

void parse(const char* text, const size_t length, Shortcuts& out, bool (*keep)(const char* id)) {
  out = Shortcuts{};
  if (!text) return;
  size_t at = 0;
  while (at < length) {
    size_t end = at;
    while (end < length && text[end] != '\n') end++;
    // One line, without the spaces and the carriage return around it.
    size_t a = at;
    size_t b = end;
    while (a < b && (text[a] == ' ' || text[a] == '\t')) a++;
    while (b > a && (text[b - 1] == ' ' || text[b - 1] == '\t' || text[b - 1] == '\r')) b--;
    if (b > a && text[a] != '#' && b - a < static_cast<size_t>(kIdMax)) {
      char id[kIdMax];
      memcpy(id, text + a, b - a);
      id[b - a] = '\0';
      if (!keep || keep(id)) add(out, id);
    }
    at = end + 1;
  }
}

size_t format(const Shortcuts& s, char* out, const size_t cap) {
  size_t at = 0;
  if (cap) out[0] = '\0';
  for (int i = 0; i < s.count; ++i) {
    const int n = snprintf(out + at, cap - at, "%s\n", s.id[i]);
    if (n < 0 || at + static_cast<size_t>(n) >= cap) {
      if (cap) out[0] = '\0';
      return 0;
    }
    at += static_cast<size_t>(n);
  }
  return at;
}

Table table(const int shortcutCount) {
  Table t;
  const int shortcuts = shortcutCount < 0 ? 0 : shortcutCount > kMaxShortcuts ? kMaxShortcuts : shortcutCount;
  if (shortcuts == 0) {
    for (int i = 0; i < kSections; ++i) {
      const Cell cell{static_cast<uint8_t>(i + 1), false, static_cast<uint8_t>(i)};
      if (i < kSections / 2) {
        t.left[t.nLeft++] = cell;
      } else {
        t.right[t.nRight++] = cell;
      }
    }
    return t;
  }
  for (int i = 0; i < kSections; ++i) t.left[t.nLeft++] = Cell{static_cast<uint8_t>(i + 1), false, static_cast<uint8_t>(i)};
  for (int i = 0; i < shortcuts; ++i) {
    t.right[t.nRight++] = Cell{static_cast<uint8_t>(kSections + 1 + i), true, static_cast<uint8_t>(i)};
  }
  return t;
}

}  // namespace cf::home::index

#endif  // CROSSFADE_AUDIO || CF_HOST_TEST
