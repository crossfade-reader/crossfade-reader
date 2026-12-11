#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

class Epub;
class Xtc;

// Saved reading percentage, or -1 when unavailable. Never builds reading caches.
// 5j: answered from the remembered percents (BookProgressCache.h) while the book's saved place is the one the
// percent was worked out for; only a book not remembered is opened ("[HOME] progress worked out"), once.
int loadBookProgress(const std::string& path);

// How the Library asks (6h): it lists many books, most never opened, and must not push Home's recent books out of
// the remembered table.
enum class ProgressLookup : uint8_t {
  RememberedOnly,  // no book is opened: kProgressNotRemembered for a saved place whose percent is not remembered
  OpenNotRemember,  // the book is opened when needed, and what is worked out is not remembered
};
constexpr int kProgressNotRemembered = -2;
// As above, with no log line for a book that has never been opened (no saved place).
int loadBookProgress(const std::string& path, ProgressLookup how);

// The reader has just saved this place (the bytes of progress.bin) for the book it has open: the percent is
// remembered, so Home does not open the book to ask. Arithmetic on what the reader holds; no card access.
void noteBookProgressSaved(const Epub& epub, const uint8_t* place, size_t size);
void noteBookProgressSaved(const std::string& path, const Xtc& xtc, const uint8_t* place, size_t size);
