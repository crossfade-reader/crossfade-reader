#pragma once

#include <AudioCore.h>

#include <cstdint>
#include <vector>

// Audiobooks on the SD card: /audiobooks holds one folder per book (MP3, M4A or
// FLAC files, one per chapter, in natural order: "2" before "10"; files in
// sub-folders such as "CD 1" count too) or single .m4b/.m4a/.mp3 files (their
// chapter marks come from the file). Everything learned about a book (titles,
// lengths, chapters) is cached in /audiobooks/.picco-state/<id>.meta, and where
// the listener is in <id>.state, so the library opens quickly.
namespace audio {

constexpr const char* kBooksDir = "/audiobooks";
constexpr const char* kBookStateDir = "/audiobooks/.picco-state";
constexpr int kBookMaxFiles = 400;
constexpr int kBookMaxChapters = 600;

// Where a cover picture lives: a whole image file (length 0) or bytes inside an audio file.
struct CoverRef {
  char path[256] = {};
  uint64_t offset = 0;
  uint32_t length = 0;
  CoverType type = CoverType::None;
  bool valid() const { return type != CoverType::None && path[0]; }
};

struct BookChapter {
  uint16_t file = 0;
  uint32_t startMs = 0;  // in that file
  uint32_t durationMs = 0;
  uint32_t bookStartMs = 0;  // in the whole book
  char title[72] = {};
};

// What the player remembers per book.
struct BookState {
  uint16_t file = 0;
  uint32_t positionMs = 0;  // in that file
  uint16_t speedX100 = 100;
  uint8_t finished = 0;
  uint32_t lastPlayed = 0;  // a counter, larger = more recent
};

class BookMeta {
 public:
  ~BookMeta();
  // Loads the cached description of the book at `bookPath`, rebuilding it when
  // the files changed (that reads every file's header: a few seconds for a big
  // MP3 book). False when there is nothing playable.
  bool load(const char* bookPath);

  const char* path() const { return path_; }
  const char* title() const { return title_; }
  const char* author() const { return author_; }
  bool folder() const { return folder_; }
  Format format() const { return format_; }
  uint32_t totalMs() const { return totalMs_; }
  int fileCount() const { return fileCount_; }
  int chapterCount() const { return chapterCount_; }
  const BookChapter& chapter(int i) const { return chapters_[i]; }
  // Absolute path of file i.
  void filePath(int i, char* out, size_t cap) const;
  uint32_t fileDurationMs(int i) const { return files_[i].durationMs; }
  uint32_t fileStartMs(int i) const { return files_[i].bookStartMs; }
  const CoverRef& cover() const { return cover_; }
  // The chapter playing at `positionMs` of file `file`.
  int chapterAt(int file, uint32_t positionMs) const;
  uint32_t bookPosition(int file, uint32_t positionMs) const;

 private:
  struct File {
    uint32_t durationMs;
    uint32_t bookStartMs;
    uint16_t nameOffset;  // into names_
  };
  bool build(uint32_t signature);
  bool readCache(uint32_t signature);
  void writeCache(uint32_t signature) const;
  void clear();

  char path_[256] = {};
  char title_[96] = {};
  char author_[64] = {};
  bool folder_ = false;
  Format format_ = Format::Unknown;
  uint32_t totalMs_ = 0;
  int fileCount_ = 0;
  int chapterCount_ = 0;
  File* files_ = nullptr;
  BookChapter* chapters_ = nullptr;
  char* names_ = nullptr;  // relative file paths, NUL separated
  uint32_t namesSize_ = 0;
  CoverRef cover_;
};

// A row of the library list.
struct BookEntry {
  char path[256] = {};
  char title[96] = {};
  char author[64] = {};
  Format format = Format::Unknown;
  bool folder = false;
  uint32_t totalMs = 0;
  uint32_t positionMs = 0;  // in the whole book
  bool started = false;
  bool finished = false;
  uint32_t lastPlayed = 0;
  int fileCount = 0;
  int chapterCount = 0;
  CoverRef cover;
};

// Every book in /audiobooks, A-Z by title. `progress` (may be null) is called
// with (done, total) while books are read for the first time.
bool scanBooks(std::vector<BookEntry>& out, void (*progress)(int, int, void*) = nullptr, void* ctx = nullptr);
// The book listened to last (empty when none).
bool lastBook(char* out, size_t cap);
void setLastBook(const char* path);

bool loadBookState(const char* bookPath, BookState& out);
bool saveBookState(const char* bookPath, const BookState& state);
uint32_t nextPlayCounter();

// "MP3", "M4B" (M4A/M4B), "FLAC".
const char* formatLabel(Format f, const char* path);
// 8 hex digits for file names in the state folder.
void bookId(const char* bookPath, char out[9]);

}  // namespace audio
