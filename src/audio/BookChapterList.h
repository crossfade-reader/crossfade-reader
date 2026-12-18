#pragma once

// A folder book's chapter list (BookLibrary.h kBookChapterList): what a download knows of the whole book before its
// files are all on the card. Pure, so the host tests read it (test/audio_engine/BookMetaTest.cpp).
//
//   CrossFade book 1
//   title<TAB>The Red House Mystery
//   author<TAB>A. A. Milne
//   narrator<TAB>Kristin Hughes
//   librivox<TAB>308
//   cover<TAB>https://archive.org/services/img/red_house_mystery_librivox
//   chapter<TAB>01 - Mrs. Stevens is Frightened.mp3<TAB>1023000<TAB>Mrs. Stevens is Frightened<TAB>https://...mp3
//
// Lines end with LF (a CR before it is dropped); unknown keys are skipped, so later versions can add lines. 7a-17:
// "librivox" (the catalogue's number of the book a download is of), "cover" (where its picture is) and a chapter's
// address after its title (where the download fetches it from); a list without them still reads.

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace audio {

struct ListedChapter {
  std::string file;  // relative to the book's folder
  uint32_t lengthMs = 0;
  std::string title;
  std::string url;  // where a download fetches it ("" when the list does not say)
};

struct ListedBook {
  bool valid = false;  // the first line names the format
  std::string title;
  std::string author;
  std::string narrator;
  uint32_t librivox = 0;  // the LibriVox book a download is of (0: none)
  std::string cover;      // its picture's address ("" none)
  std::vector<ListedChapter> chapters;
};

constexpr const char* kChapterListHeader = "CrossFade book 1";

inline bool parseChapterList(const char* text, ListedBook& out) {
  out = ListedBook{};
  if (!text) return false;
  const char* p = text;
  bool first = true;
  while (*p) {
    const char* end = strchr(p, '\n');
    const size_t n = end ? static_cast<size_t>(end - p) : strlen(p);
    std::string line(p, n);
    if (!line.empty() && line.back() == '\r') line.pop_back();
    p = end ? end + 1 : p + n;
    if (first) {
      first = false;
      // A UTF-8 byte order mark before the header is allowed.
      if (line.compare(0, 3, "\xEF\xBB\xBF") == 0) line.erase(0, 3);
      if (line != kChapterListHeader) return false;
      out.valid = true;
      continue;
    }
    std::vector<std::string> f;
    size_t from = 0;
    for (;;) {
      const size_t tab = line.find('\t', from);
      f.push_back(line.substr(from, tab == std::string::npos ? std::string::npos : tab - from));
      if (tab == std::string::npos) break;
      from = tab + 1;
    }
    if (f.size() >= 2 && f[0] == "title") {
      out.title = f[1];
    } else if (f.size() >= 2 && f[0] == "author") {
      out.author = f[1];
    } else if (f.size() >= 2 && f[0] == "narrator") {
      out.narrator = f[1];
    } else if (f.size() >= 2 && f[0] == "cover") {
      out.cover = f[1];
    } else if (f.size() >= 2 && f[0] == "librivox") {
      out.librivox = static_cast<uint32_t>(strtoul(f[1].c_str(), nullptr, 10));
    } else if (f.size() >= 3 && f[0] == "chapter" && !f[1].empty()) {
      ListedChapter c;
      c.file = f[1];
      c.lengthMs = static_cast<uint32_t>(strtoul(f[2].c_str(), nullptr, 10));
      if (f.size() >= 4) c.title = f[3];
      if (f.size() >= 5) c.url = f[4];
      out.chapters.push_back(std::move(c));
    }
  }
  return out.valid;
}

}  // namespace audio
