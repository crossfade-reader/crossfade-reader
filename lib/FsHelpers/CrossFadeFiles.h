#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

// CrossFade's own files and working folders on the card: the audio apps' folders, the apps' set-up files and data,
// and the logs. None of them is a book: recents never keep them (RecentBooksStore), and the file browser hides the
// ones not marked `browsable` unless "Show hidden files" is on. (The Library lists /books alone: LibraryBuilder.)
// The CrossFade files of src/network/ProtectedPaths.h are all covered here (test/crossfade_files checks it).
//
// Paths are from the card root and match in any case (FAT names are case-insensitive):
//   "/name/"    that folder and everything in it
//   "/a/name."  the files directly in /a whose name starts with "name." (a file with its misnamed or rotated copies)
//   "/a/name"   that one file
namespace crossfadefiles {

struct OwnPath {
  const char* path;
  bool browsable;  // the file browser still shows it
};

inline constexpr OwnPath OWN_PATHS[] = {
    // Audio for the Music, Audiobooks and Podcasts apps; Podcasts also keeps each show's data there. The file
    // browser shows these folders (it lists no audio files).
    {"/music/", true},
    {"/audiobooks/", true},
    {"/podcasts/", true},
    // Podcast subscriptions, with copies such as feeds.sample.txt.
    {"/podcasts/feeds.", false},
    // The Podcasts app's Downloading group (downloads.bin and its .tmp copy while one is written).
    {"/podcasts/downloads.", false},
    // The To-do list and calendar subscriptions, the horoscope's API key, transit station lists, the Crossword's
    // puzzle bank.
    {"/data/", false},
    {"/cosmos/", false},
    {"/transit/", false},
    {"/crossword/", false},
    // Calendar subscriptions saved at the root by mistake, which the calendar still reads.
    {"/calendars.", false},
    // Logs and reports.
    {"/audio-log.", false},
    {"/audio-link.", false},
    {"/audio-trace.", false},
    {"/audio-check.", false},
    {"/crash_report.txt", false},
    // The dictionary's word list: the reader's own notes, still in the file browser like "My Clippings.txt".
    {"/Vocabulary.txt", true},
};

enum class Use : uint8_t { Library, FileBrowser };

namespace detail {

inline char lowerAscii(const char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c; }

// Without leading "/" and "./" (the library walk's names for the root) or trailing "/".
inline std::string_view fromRoot(std::string_view p) {
  while (!p.empty()) {
    if (p.front() == '/') {
      p.remove_prefix(1);
    } else if (p.size() >= 2 && p[0] == '.' && p[1] == '/') {
      p.remove_prefix(2);
    } else if (p == ".") {
      return {};
    } else {
      break;
    }
  }
  while (!p.empty() && p.back() == '/') p.remove_suffix(1);
  return p;
}

// `dir` + "/" + `name` (only `name` in the root), read a character at a time rather than built.
struct JoinedPath {
  std::string_view dir;
  std::string_view name;
  size_t size() const { return dir.empty() ? name.size() : dir.size() + 1 + name.size(); }
  char operator[](const size_t i) const {
    if (dir.empty()) return name[i];
    if (i < dir.size()) return dir[i];
    return i == dir.size() ? '/' : name[i - dir.size() - 1];
  }
};

inline bool covers(const JoinedPath& p, std::string_view entry) {
  entry.remove_prefix(1);  // every entry starts with '/'
  const bool folder = entry.back() == '/';
  const size_t n = folder ? entry.size() - 1 : entry.size();
  if (p.size() < n) return false;
  for (size_t i = 0; i < n; i++) {
    if (lowerAscii(p[i]) != lowerAscii(entry[i])) return false;
  }
  if (folder) return p.size() == n || p[n] == '/';
  if (entry.back() == '.') {
    for (size_t i = n; i < p.size(); i++) {
      if (p[i] == '/') return false;
    }
    return true;
  }
  return p.size() == n;
}

}  // namespace detail

// Whether `name` in folder `dir` ("/" for the root) is one of CrossFade's own files or folders that `use` leaves out.
inline bool isOwn(std::string_view dir, std::string_view name, const Use use) {
  const detail::JoinedPath p{detail::fromRoot(dir), name};
  for (const OwnPath& own : OWN_PATHS) {
    if (use == Use::FileBrowser && own.browsable) continue;
    if (detail::covers(p, own.path)) return true;
  }
  return false;
}

// The same for a path from the card root.
inline bool isOwn(const std::string_view path, const Use use) { return isOwn({}, detail::fromRoot(path), use); }

}  // namespace crossfadefiles
