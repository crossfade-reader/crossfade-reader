#pragma once

// What each store file last held (5j): a hash and the length of the text last written to, or loaded from, a path.
// PersistableStoreBase::writeDocToFile() asks it before every write and leaves the card alone when the new text is
// the same. Under earbud audio one small JSON save cost 1.8 to 3.6 s and held the card's lock for as long (5i
// hardware run: the music buffer fell from 8 s to 1 s), and most saves change nothing.
//
// Pure (no Arduino, no card): host-tested in test/store_memo. 16 paths, 24 bytes each; the path used longest ago
// makes room for a new one, and a path that is not remembered is simply written.

#include <cstddef>
#include <cstdint>

class WriteMemo {
 public:
  static constexpr int kSlots = 16;

  // FNV-1a, 64 bit.
  static uint64_t hash(const char* data, const size_t len) {
    uint64_t h = 14695981039346656037ull;
    for (size_t i = 0; i < len; i++) {
      h ^= static_cast<uint8_t>(data[i]);
      h *= 1099511628211ull;
    }
    return h;
  }

  // The path is known to hold exactly this text.
  bool same(const char* path, const char* data, const size_t len) {
    Slot* s = find(pathKey(path));
    if (!s || s->len != len || s->content != hash(data, len)) return false;
    s->used = ++tick_;
    return true;
  }

  // The path now holds this text (written in full, or just read).
  void record(const char* path, const char* data, const size_t len) {
    const uint64_t key = pathKey(path);
    Slot* s = find(key);
    if (!s) {
      s = &slots_[0];
      for (Slot& c : slots_) {
        if (c.used < s->used) s = &c;  // an empty slot (0) first, else the one used longest ago
      }
    }
    s->path = key;
    s->content = hash(data, len);
    s->len = static_cast<uint32_t>(len);
    s->used = ++tick_;
  }

  // What the path holds is not known any more (a write failed, the file could not be read).
  void forget(const char* path) {
    if (Slot* s = find(pathKey(path))) *s = Slot{};
  }

  bool knows(const char* path) { return find(pathKey(path)) != nullptr; }

 private:
  struct Slot {
    uint64_t path = 0;
    uint64_t content = 0;
    uint32_t len = 0;
    uint32_t used = 0;  // 0: empty
  };

  static uint64_t pathKey(const char* path) {
    size_t n = 0;
    while (path && path[n]) n++;
    return hash(path, n);
  }

  Slot* find(const uint64_t key) {
    for (Slot& s : slots_) {
      if (s.used != 0 && s.path == key) return &s;
    }
    return nullptr;
  }

  Slot slots_[kSlots] = {};
  uint32_t tick_ = 0;
};
