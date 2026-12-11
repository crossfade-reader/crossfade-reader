#pragma once

// How far each recent book is read, remembered (5j) so Home does not open every recent book to ask.
//
// Until 5i loadBookProgress() loaded the whole EPUB (spine and sizes) for each book on every Home entry: 8 loads,
// about 1.8 s under earbud audio. The percent depends only on the book and on the few bytes of its progress.bin,
// so it is kept here against exactly those bytes: an entry answers only while the saved place is still the one it
// was worked out for (a place moved by a sync, a cleared cache, another build's file: no match, worked out again).
// The reader puts the percent in when it saves a place, so Home normally opens no book at all.
//
// The table lives in RTC memory (BookProgress.cpp): 200 bytes that survive restarts and deep sleep and cost no
// card write. After a power loss it starts empty and Home works each book out once more.
//
// Pure: host-tested in test/store_memo.

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace bookprogress {

constexpr int kEntries = 12;        // the recent books list holds 10
constexpr size_t kMaxPlaceBytes = 10;  // progress.bin: 4 (XTC, old EPUB), 6 or 10 bytes
constexpr uint32_t kMagic = 0x42504333u;  // "BPC3"

struct Entry {
  uint32_t path;  // FNV-1a of the book's path, never 0 (0: empty)
  uint8_t place[kMaxPlaceBytes];
  uint8_t size;
  int8_t percent;
};

struct Table {
  uint32_t magic;
  Entry entries[kEntries];  // the newest first
  uint32_t sum;
};

static_assert(sizeof(Entry) == 16 && sizeof(Table) == 8 + kEntries * 16, "the table has padding");

inline uint32_t fnv(const uint8_t* p, const size_t n, uint32_t h = 2166136261u) {
  for (size_t i = 0; i < n; i++) {
    h ^= p[i];
    h *= 16777619u;
  }
  return h;
}

inline uint32_t pathKey(const char* path) {
  const uint32_t h = fnv(reinterpret_cast<const uint8_t*>(path ? path : ""), path ? strlen(path) : 0);
  return h ? h : 1;
}

inline uint32_t tableSum(const Table& t) {
  return fnv(reinterpret_cast<const uint8_t*>(&t), offsetof(Table, sum));
}

// RTC memory holds anything at all after a power-on.
inline bool valid(const Table& t) {
  if (t.magic != kMagic || t.sum != tableSum(t)) return false;
  for (const Entry& e : t.entries) {
    if (e.size > kMaxPlaceBytes || e.percent < 0 || e.percent > 100) return false;
  }
  return true;
}

inline void reset(Table& t) {
  memset(&t, 0, sizeof(t));
  t.magic = kMagic;
  t.sum = tableSum(t);
}

// The percent remembered for this book at exactly this saved place; -1: not known.
inline int find(const Table& t, const char* path, const uint8_t* place, const size_t size) {
  if (!valid(t) || size == 0 || size > kMaxPlaceBytes) return -1;
  const uint32_t key = pathKey(path);
  for (const Entry& e : t.entries) {
    if (e.path == key && e.size == size && memcmp(e.place, place, size) == 0) return e.percent;
  }
  return -1;
}

// Remembers it (one entry per book: the place before is forgotten). An unusable table starts empty. False: nothing
// to remember (no percent, no place).
inline bool put(Table& t, const char* path, const uint8_t* place, const size_t size, const int percent) {
  if (percent < 0 || percent > 100 || size == 0 || size > kMaxPlaceBytes) return false;
  if (!valid(t)) reset(t);
  const uint32_t key = pathKey(path);
  int at = kEntries - 1;  // the oldest makes room
  for (int i = 0; i < kEntries; i++) {
    if (t.entries[i].path == key || t.entries[i].path == 0) {
      at = i;
      break;
    }
  }
  memmove(&t.entries[1], &t.entries[0], static_cast<size_t>(at) * sizeof(Entry));
  Entry& e = t.entries[0];
  memset(&e, 0, sizeof(e));
  e.path = key;
  memcpy(e.place, place, size);
  e.size = static_cast<uint8_t>(size);
  e.percent = static_cast<int8_t>(percent);
  t.sum = tableSum(t);
  return true;
}

}  // namespace bookprogress
