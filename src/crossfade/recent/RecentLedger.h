#pragma once

// The order of use across books and audio: a counter stamped on an item (by a hash of its key) when it is used.
// LedgerTable is the pure part (host-tested); ledger() is the device's copy, kept in
// /.crosspoint/crossfade/recent-ledger.bin (a few hundred bytes, written only when a stamp changes).

#include <cstddef>
#include <cstdint>

namespace cf::recent {

uint32_t keyHash(const char* key);  // FNV-1a, never 0

class LedgerTable {
 public:
  static constexpr int kCapacity = 48;
  struct Rec {
    uint32_t hash;
    uint32_t stamp;
  };

  // 0 when the key was never stamped (or was dropped as the oldest).
  uint32_t stampOf(const char* key) const;
  // Stamps the key as the most recent use. Returns the new stamp. A full table drops its oldest entry.
  uint32_t touch(const char* key);
  // Books: CrossPoint's recents say which book was opened last but not when. Stamps the book when it is not the
  // last book stamped already (opening a book again from the Library does not move it ahead of music played since:
  // Home stamps it when it resumes it). Returns true when it stamped.
  bool touchBookIfNew(const char* path);
  // The reader opened this book: stamped as the most recent use every time, also when it was the last book stamped
  // already (music played since then no longer stays ahead of it). touchBookIfNew() for the same book then does
  // nothing, so drawing Home again does not move the book ahead of audio played after it.
  uint32_t touchBookOpened(const char* path);

  // A flat byte image for the file: next, lastBook, count, then the records (little-endian host order).
  size_t serialize(uint8_t* out, size_t cap) const;
  bool parse(const uint8_t* in, size_t len);
  static constexpr size_t kMaxBytes = 12 + kCapacity * sizeof(Rec);

  int count() const { return count_; }
  bool dirty() const { return dirty_; }
  void clean() { dirty_ = false; }

 private:
  Rec recs_[kCapacity] = {};
  int count_ = 0;
  uint32_t next_ = 1;
  uint32_t lastBook_ = 0;
  bool dirty_ = false;
};

// The device's ledger, loaded from the card on first use (main task).
LedgerTable& ledger();
// Writes it when it changed. Main task.
void saveLedger();
// The reader has opened (and drawn) a book: stamps it and saves. Main task. Nothing on boards without the
// CrossFade screens.
void noteBookOpened(const char* path);

}  // namespace cf::recent
