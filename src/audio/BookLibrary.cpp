#include "AudioConfig.h"

#if CROSSFADE_AUDIO

#include <Arduino.h>
#include <HalStorage.h>
#include <Logging.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>

#include "AudioLog.h"
#include "BookChapterList.h"
#include "BookLibrary.h"
#include "HalAudioFile.h"

namespace audio {

namespace {

constexpr uint32_t kMetaMagic = 0x314D4250;   // "PBM1"
constexpr uint32_t kStateMagic = 0x31534250;  // "PBS1"
// 3 (7a): the reader's name and the chapters not on the card, in a block after the names (MetaExtra). A version 2
// cache, from before, still loads: the same layout without that block.
constexpr uint32_t kMetaVersion = 3;
constexpr uint32_t kMetaVersionOld = 2;
constexpr uint32_t kExtraMagic = 0x31585042;  // "BPX1"
// 7a-17: a download's list carries each chapter's address too (600 chapters: about 110 KB).
constexpr size_t kChapterListMax = 160 * 1024;

bool endsWithNoCase(const char* s, const char* suffix) {
  const size_t n = strlen(s);
  const size_t m = strlen(suffix);
  if (m > n) return false;
  return strcasecmp(s + n - m, suffix) == 0;
}

bool isImageName(const char* name) {
  return endsWithNoCase(name, ".jpg") || endsWithNoCase(name, ".jpeg") || endsWithNoCase(name, ".png");
}

const char* baseName(const char* path) {
  const char* slash = strrchr(path, '/');
  return slash ? slash + 1 : path;
}

void stem(const char* path, char* out, size_t cap) {
  copyTrunc(out, cap, baseName(path));
  char* dot = strrchr(out, '.');
  if (dot && dot != out) *dot = '\0';
}

uint32_t fnv1a(const char* s) {
  uint32_t h = 2166136261u;
  for (; *s; s++) {
    h ^= static_cast<uint8_t>(*s);
    h *= 16777619u;
  }
  return h;
}

void statePath(const char* bookPath, const char* ext, char* out, size_t cap) {
  char id[9];
  bookId(bookPath, id);
  snprintf(out, cap, "%s/%s.%s", kBookStateDir, id, ext);
}

// Audio files of a folder book (relative paths, one level of sub-folders),
// with a signature of names and sizes for the cache check.
struct Listing {
  std::vector<std::string> files;
  std::string image;         // a cover picture in the folder, relative
  bool chapterList = false;  // the folder has a chapter list (kBookChapterList)
  uint32_t signature = 2166136261u;
};

void mix(uint32_t& sig, const char* s) {
  for (; *s; s++) {
    sig ^= static_cast<uint8_t>(*s);
    sig *= 16777619u;
  }
}

void listFolder(const char* root, const char* rel, const int depth, Listing& out) {
  std::string dirPath = std::string(root) + (rel[0] ? "/" : "") + rel;
  HalFile dir = Storage.open(dirPath.c_str(), O_RDONLY);
  if (!dir || !dir.isDirectory()) return;
  char name[256];
  for (HalFile entry = dir.openNextFile(); entry; entry = dir.openNextFile()) {
    entry.getName(name, sizeof(name));
    if (depth == 0 && strcmp(name, kBookChapterList) == 0 && !entry.isDirectory()) {
      // A download's list of every chapter: its size joins the signature (a book without one keeps the signature
      // it always had, so its cache stays good).
      out.chapterList = true;
      char size[24];
      snprintf(size, sizeof(size), "list:%lu", static_cast<unsigned long>(entry.fileSize()));
      mix(out.signature, size);
      continue;
    }
    if (name[0] == '.') continue;
    std::string relPath = std::string(rel) + (rel[0] ? "/" : "") + name;
    if (entry.isDirectory()) {
      if (depth < 1 && out.files.size() < kBookMaxFiles) listFolder(root, relPath.c_str(), depth + 1, out);
      continue;
    }
    if (formatFromPath(name) != Format::Unknown) {
      if (out.files.size() < kBookMaxFiles) {
        out.files.push_back(relPath);
        mix(out.signature, relPath.c_str());
        char size[16];
        snprintf(size, sizeof(size), ":%lu", static_cast<unsigned long>(entry.fileSize()));
        mix(out.signature, size);
      }
    } else if (isImageName(name)) {
      // Prefer cover.* / folder.*; otherwise the first picture found.
      const bool named = strncasecmp(name, "cover.", 6) == 0 || strncasecmp(name, "folder.", 7) == 0;
      if (out.image.empty() || named) out.image = relPath;
    }
  }
  // 7a-19 (B4): a download's folder (one with a chapter list) whose picture came after the book was read (its cover's
  // fetch failed then, and came at a later try): its picture joins the signature, so the book is read again and its
  // cover shows. Other books keep the signature they always had.
  if (depth == 0 && out.chapterList && !out.image.empty()) {
    mix(out.signature, "image:");
    mix(out.signature, out.image.c_str());
  }
  std::sort(out.files.begin(), out.files.end(),
            [](const std::string& a, const std::string& b) { return naturalLess(a.c_str(), b.c_str()); });
}

uint32_t fileSignature(const char* path) {
  HalFile f = Storage.open(path, O_RDONLY);
  if (!f) return 0;
  uint32_t sig = 2166136261u;
  char size[24];
  snprintf(size, sizeof(size), "%llu", static_cast<unsigned long long>(f.fileSize64()));
  mix(sig, size);
  return sig;
}

bool writeAll(HalFile& f, const void* p, size_t n) { return f.write(p, n) == n; }
bool readAll(HalFile& f, void* p, size_t n) { return f.read(p, n) == static_cast<int>(n); }

// After the header, the files, the chapters and the names (version 3).
struct MetaExtra {
  uint32_t magic;
  uint16_t size;  // of this block, for later additions
  uint16_t chaptersOnCard;
  char narrator[64];
};

struct MetaHeader {
  uint32_t magic;
  uint32_t version;
  uint32_t signature;
  char title[96];
  char author[64];
  uint8_t folder;
  uint8_t format;
  uint8_t coverType;
  uint8_t pad;
  uint32_t totalMs;
  uint16_t fileCount;
  uint16_t chapterCount;
  uint32_t namesSize;
  char coverPath[256];
  uint64_t coverOffset;
  uint32_t coverLength;
};

}  // namespace

void bookId(const char* bookPath, char out[9]) {
  snprintf(out, 9, "%08lx", static_cast<unsigned long>(fnv1a(bookPath)));
}

const char* formatLabel(const Format f, const char* path) {
  switch (f) {
    case Format::Mp3:
      return "MP3";
    case Format::Mp4Aac:
      return path && endsWithNoCase(path, ".m4a") ? "M4A" : "M4B";
    case Format::Flac:
      return "FLAC";
    case Format::Unknown:
      break;
  }
  return "";
}

BookMeta::~BookMeta() { clear(); }

void BookMeta::clear() {
  release(files_);
  release(chapters_);
  release(names_);
  files_ = nullptr;
  chapters_ = nullptr;
  names_ = nullptr;
  fileCount_ = chapterCount_ = 0;
  namesSize_ = 0;
  totalMs_ = 0;
  title_[0] = author_[0] = narrator_[0] = '\0';
  narratorKnown_ = false;
  chaptersOnCard_ = 0;
  cover_ = CoverRef{};
}

void BookMeta::filePath(const int i, char* out, const size_t cap) const {
  if (!folder_) {
    copyTrunc(out, cap, path_);
    return;
  }
  snprintf(out, cap, "%s/%s", path_, names_ + files_[i].nameOffset);
}

int BookMeta::chapterAt(const int file, const uint32_t positionMs) const {
  int best = 0;
  for (int i = 0; i < chapterCount_; i++) {
    const BookChapter& c = chapters_[i];
    if (c.file < file || (c.file == file && c.startMs <= positionMs)) best = i;
  }
  return best;
}

uint32_t BookMeta::bookPosition(const int file, const uint32_t positionMs) const {
  if (file < 0 || file >= fileCount_) return 0;
  return files_[file].bookStartMs + positionMs;
}

bool BookMeta::load(const char* bookPath) {
  clear();
  copyTrunc(path_, sizeof(path_), bookPath);
  HalFile probe = Storage.open(bookPath, O_RDONLY);
  if (!probe) return false;
  folder_ = probe.isDirectory();
  probe.close();
  uint32_t signature;
  if (folder_) {
    Listing listing;
    listFolder(bookPath, "", 0, listing);
    if (listing.files.empty()) return false;
    signature = listing.signature;
  } else {
    signature = fileSignature(bookPath);
  }
  signature_ = signature;
  const bool folder = folder_;
  if (readCache(signature)) return true;
  clear();
  copyTrunc(path_, sizeof(path_), bookPath);
  folder_ = folder;  // a stale cache may have said otherwise
  const unsigned long t0 = millis();
  const bool ok = build(signature);
  log::line("book read in %lu ms: %s (%d files, %d chapters)", millis() - t0, bookPath, fileCount_, chapterCount_);
  if (ok) writeCache(signature);
  return ok;
}

bool BookMeta::build(const uint32_t signature) {
  (void)signature;
  std::vector<std::string> rel;
  std::string image;
  bool chapterList = false;
  if (folder_) {
    Listing listing;
    listFolder(path_, "", 0, listing);
    rel = std::move(listing.files);
    image = listing.image;
    chapterList = listing.chapterList;
  } else {
    rel.push_back(baseName(path_));
  }
  if (rel.empty()) return false;
  fileCount_ = static_cast<int>(rel.size());
  size_t namesSize = 0;
  for (const auto& r : rel) namesSize += r.size() + 1;
  if (namesSize > 65535) return false;
  files_ = static_cast<File*>(allocate(sizeof(File) * fileCount_));
  names_ = static_cast<char*>(allocate(namesSize));
  chapters_ = static_cast<BookChapter*>(allocate(sizeof(BookChapter) * kBookMaxChapters));
  if (!files_ || !names_ || !chapters_) return false;
  namesSize_ = static_cast<uint32_t>(namesSize);
  size_t off = 0;
  for (int i = 0; i < fileCount_; i++) {
    memcpy(names_ + off, rel[i].c_str(), rel[i].size() + 1);
    files_[i].nameOffset = static_cast<uint16_t>(off);
    off += rel[i].size() + 1;
  }

  struct Scratch {
    Chapter* p = static_cast<Chapter*>(allocate(sizeof(Chapter) * kBookMaxChapters));
    ~Scratch() { release(p); }
  } scratch;
  if (!scratch.p) return false;
  Chapter* embedded = scratch.p;
  TrackInfo info;
  uint32_t bookMs = 0;
  char full[320];
  for (int i = 0; i < fileCount_; i++) {
    filePath(i, full, sizeof(full));
    files_[i].bookStartMs = bookMs;
    files_[i].durationMs = 0;
    HalAudioFile f;
    int nChapters = 0;
    memset(&info, 0, sizeof(info));
    const Format fmt = formatFromPath(full);
    const bool ok = f.open(full) && readTrackInfo(f, fmt, info, embedded, kBookMaxChapters, nChapters);
    if (ok) {
      files_[i].durationMs = info.durationMs;
      if (i == 0) {
        format_ = fmt;
        const bool single = !folder_;
        copyTrunc(title_, sizeof(title_), single ? (info.title[0] ? info.title : info.album) : info.album);
        copyTrunc(author_, sizeof(author_), info.albumArtist[0] ? info.albumArtist : info.artist);
        copyTrunc(narrator_, sizeof(narrator_), info.narrator);
      }
      if (!cover_.valid() && info.coverType != CoverType::None && info.coverLength > 0) {
        copyTrunc(cover_.path, sizeof(cover_.path), full);
        cover_.offset = info.coverOffset;
        cover_.length = info.coverLength;
        cover_.type = info.coverType;
      }
    }
    if (nChapters > 0) {
      for (int c = 0; c < nChapters && chapterCount_ < kBookMaxChapters; c++) {
        BookChapter& ch = chapters_[chapterCount_++];
        ch.file = static_cast<uint16_t>(i);
        ch.startMs = embedded[c].startMs;
        const uint32_t end = c + 1 < nChapters ? embedded[c + 1].startMs : files_[i].durationMs;
        ch.durationMs = end > ch.startMs ? end - ch.startMs : 0;
        ch.bookStartMs = bookMs + ch.startMs;
        if (embedded[c].title[0]) {
          copyTrunc(ch.title, sizeof(ch.title), embedded[c].title);
        } else {
          snprintf(ch.title, sizeof(ch.title), "Chapter %d", chapterCount_);
        }
      }
    } else if (chapterCount_ < kBookMaxChapters) {
      BookChapter& ch = chapters_[chapterCount_++];
      ch.file = static_cast<uint16_t>(i);
      ch.startMs = 0;
      ch.durationMs = files_[i].durationMs;
      ch.bookStartMs = bookMs;
      if (ok && info.title[0] && folder_) {
        copyTrunc(ch.title, sizeof(ch.title), info.title);
      } else if (folder_) {
        stem(full, ch.title, sizeof(ch.title));
      } else {
        snprintf(ch.title, sizeof(ch.title), "%s", title_[0] ? title_ : "Chapter 1");
      }
    }
    bookMs += files_[i].durationMs;
  }
  totalMs_ = bookMs;
  narratorKnown_ = true;
  chaptersOnCard_ = chapterCount_;
  if (chapterList) {
    char listPath[300];
    snprintf(listPath, sizeof(listPath), "%s/%s", path_, kBookChapterList);
    addListedChapters(listPath);
  }
  if (!title_[0]) {
    if (folder_) {
      copyTrunc(title_, sizeof(title_), baseName(path_));
    } else {
      stem(path_, title_, sizeof(title_));
    }
  }
  if (!cover_.valid() && !image.empty()) {
    snprintf(cover_.path, sizeof(cover_.path), "%s/%s", path_, image.c_str());
    cover_.offset = 0;
    cover_.length = 0;
    cover_.type = endsWithNoCase(image.c_str(), ".png") ? CoverType::Png : CoverType::Jpeg;
  }
  if (!folder_ && !cover_.valid()) {
    // A picture beside a single-file book with the same name: "Book.m4b" + "Book.jpg".
    char base[300];
    copyTrunc(base, sizeof(base), path_);
    char* dot = strrchr(base, '.');
    if (dot) {
      const char* exts[] = {".jpg", ".jpeg", ".png"};
      for (const char* ext : exts) {
        snprintf(dot, sizeof(base) - (dot - base), "%s", ext);
        if (Storage.exists(base)) {
          copyTrunc(cover_.path, sizeof(cover_.path), base);
          cover_.type = strcmp(ext, ".png") == 0 ? CoverType::Png : CoverType::Jpeg;
          break;
        }
      }
    }
  }
  return chapterCount_ > 0;
}

bool BookMeta::readCache(const uint32_t signature) {
  char p[64];
  statePath(path_, "meta", p, sizeof(p));
  HalFile f = Storage.open(p, O_RDONLY);
  if (!f) return false;
  MetaHeader h;
  if (!readAll(f, &h, sizeof(h)) || h.magic != kMetaMagic ||
      (h.version != kMetaVersion && h.version != kMetaVersionOld) || h.signature != signature) {
    return false;
  }
  if (h.fileCount == 0 || h.fileCount > kBookMaxFiles || h.chapterCount > kBookMaxChapters || h.namesSize > 65535) {
    return false;
  }
  fileCount_ = h.fileCount;
  chapterCount_ = h.chapterCount;
  namesSize_ = h.namesSize;
  files_ = static_cast<File*>(allocate(sizeof(File) * fileCount_));
  chapters_ = static_cast<BookChapter*>(allocate(sizeof(BookChapter) * std::max(1, chapterCount_)));
  names_ = static_cast<char*>(allocate(std::max<uint32_t>(1, namesSize_)));
  if (!files_ || !chapters_ || !names_) return false;
  if (!readAll(f, files_, sizeof(File) * fileCount_) || !readAll(f, chapters_, sizeof(BookChapter) * chapterCount_) ||
      !readAll(f, names_, namesSize_)) {
    return false;
  }
  chaptersOnCard_ = chapterCount_;
  narratorKnown_ = false;
  if (h.version == kMetaVersion) {
    MetaExtra x;
    if (!readAll(f, &x, sizeof(x)) || x.magic != kExtraMagic || x.size < sizeof(x) ||
        x.chaptersOnCard > chapterCount_) {
      return false;
    }
    copyTrunc(narrator_, sizeof(narrator_), x.narrator);
    narratorKnown_ = true;
    chaptersOnCard_ = x.chaptersOnCard;
  }
  // A chapter's file is one of the book's, or not on the card (a version 2 cache has every chapter on it).
  for (int i = 0; i < chapterCount_; i++) {
    if (chapters_[i].file != kChapterNotOnCard && chapters_[i].file >= fileCount_) return false;
  }
  copyTrunc(title_, sizeof(title_), h.title);
  copyTrunc(author_, sizeof(author_), h.author);
  folder_ = h.folder != 0;
  format_ = static_cast<Format>(h.format);
  totalMs_ = h.totalMs;
  copyTrunc(cover_.path, sizeof(cover_.path), h.coverPath);
  cover_.offset = h.coverOffset;
  cover_.length = h.coverLength;
  cover_.type = static_cast<CoverType>(h.coverType);
  return true;
}

void BookMeta::writeCache(const uint32_t signature) const {
  Storage.mkdir(kBookStateDir);
  char p[64];
  statePath(path_, "meta", p, sizeof(p));
  char tmp[72];
  snprintf(tmp, sizeof(tmp), "%s.tmp", p);
  HalFile f = Storage.open(tmp, O_WRONLY | O_CREAT | O_TRUNC);
  if (!f) return;
  MetaHeader h;
  memset(&h, 0, sizeof(h));
  h.magic = kMetaMagic;
  h.version = kMetaVersion;
  h.signature = signature;
  copyTrunc(h.title, sizeof(h.title), title_);
  copyTrunc(h.author, sizeof(h.author), author_);
  h.folder = folder_;
  h.format = static_cast<uint8_t>(format_);
  h.coverType = static_cast<uint8_t>(cover_.type);
  h.totalMs = totalMs_;
  h.fileCount = static_cast<uint16_t>(fileCount_);
  h.chapterCount = static_cast<uint16_t>(chapterCount_);
  h.namesSize = namesSize_;
  copyTrunc(h.coverPath, sizeof(h.coverPath), cover_.path);
  h.coverOffset = cover_.offset;
  h.coverLength = cover_.length;
  MetaExtra x;
  memset(&x, 0, sizeof(x));
  x.magic = kExtraMagic;
  x.size = sizeof(x);
  x.chaptersOnCard = static_cast<uint16_t>(chaptersOnCard_);
  copyTrunc(x.narrator, sizeof(x.narrator), narrator_);
  const bool ok = writeAll(f, &h, sizeof(h)) && writeAll(f, files_, sizeof(File) * fileCount_) &&
                  writeAll(f, chapters_, sizeof(BookChapter) * chapterCount_) && writeAll(f, names_, namesSize_) &&
                  writeAll(f, &x, sizeof(x));
  f.close();
  if (!ok) {
    Storage.remove(tmp);
    return;
  }
  Storage.remove(p);
  Storage.rename(tmp, p);
}

// A cache from before 7a does not say who reads the book: the first file's tags do (its header only, not the
// whole book), and the cache is written again with it.
void BookMeta::learnNarrator() {
  if (narratorKnown_ || fileCount_ <= 0) return;
  char full[320];
  filePath(0, full, sizeof(full));
  HalAudioFile f;
  TrackInfo info;
  memset(&info, 0, sizeof(info));
  int n = 0;
  if (!f.open(full) || !readTrackInfo(f, formatFromPath(full), info, nullptr, 0, n)) return;
  copyTrunc(narrator_, sizeof(narrator_), info.narrator);
  narratorKnown_ = true;
  writeCache(signature_);
}

uint64_t BookMeta::bytesOnCard() const {
  uint64_t total = 0;
  if (!folder_) {
    HalFile f = Storage.open(path_, O_RDONLY);
    if (f) total += f.fileSize64();
    if (cover_.valid() && cover_.length == 0) {
      HalFile c = Storage.open(cover_.path, O_RDONLY);
      if (c) total += c.fileSize64();
    }
    return total;
  }
  // Everything in the folder and its sub-folders (one level, as the book is read).
  HalFile dir = Storage.open(path_, O_RDONLY);
  if (!dir || !dir.isDirectory()) return 0;
  char name[256];
  for (HalFile e = dir.openNextFile(); e; e = dir.openNextFile()) {
    if (!e.isDirectory()) {
      total += e.fileSize64();
      continue;
    }
    e.getName(name, sizeof(name));
    std::string sub = std::string(path_) + "/" + name;
    HalFile d = Storage.open(sub.c_str(), O_RDONLY);
    if (!d || !d.isDirectory()) continue;
    for (HalFile g = d.openNextFile(); g; g = d.openNextFile()) {
      if (!g.isDirectory()) total += g.fileSize64();
    }
  }
  return total;
}

// The chapter list of a download (kBookChapterList): its title, author and reader override the tags; each chapter
// whose file is not among the book's files is added after them, not on the card, with the length the list gives.
void BookMeta::addListedChapters(const char* listPath) {
  HalFile f = Storage.open(listPath, O_RDONLY);
  if (!f) return;
  const size_t size = static_cast<size_t>(f.fileSize64());
  if (size == 0 || size > kChapterListMax) return;
  char* text = static_cast<char*>(allocate(size + 1));
  if (!text) return;
  const bool ok = readAll(f, text, size);
  f.close();
  text[ok ? size : 0] = '\0';
  psram::Scope psramFirst;  // the list's strings (a long book's are a few KB)
  ListedBook listed;
  if (ok) parseChapterList(text, listed);
  if (listed.valid) {
    if (!listed.title.empty()) copyTrunc(title_, sizeof(title_), listed.title.c_str());
    if (!listed.author.empty()) copyTrunc(author_, sizeof(author_), listed.author.c_str());
    if (!listed.narrator.empty()) copyTrunc(narrator_, sizeof(narrator_), listed.narrator.c_str());
    for (const ListedChapter& c : listed.chapters) {
      if (chapterCount_ >= kBookMaxChapters) break;
      int file = -1;
      for (int i = 0; i < fileCount_; i++) {
        if (strcmp(names_ + files_[i].nameOffset, c.file.c_str()) == 0) file = i;
      }
      if (file >= 0) {
        // On the card: the list's title for its chapter (a file of one chapter).
        for (int k = 0; k < chapterCount_; k++) {
          if (chapters_[k].file == file && !c.title.empty()) {
            copyTrunc(chapters_[k].title, sizeof(chapters_[k].title), c.title.c_str());
            break;
          }
        }
        continue;
      }
      BookChapter& ch = chapters_[chapterCount_++];
      ch = BookChapter{};
      ch.file = kChapterNotOnCard;
      ch.startMs = 0;
      ch.durationMs = c.lengthMs;
      ch.bookStartMs = totalMs_;
      copyTrunc(ch.title, sizeof(ch.title), c.title.empty() ? c.file.c_str() : c.title.c_str());
      totalMs_ += c.lengthMs;
    }
  }
  release(text);
}

namespace {

bool readState(const char* path, BookState& out) {
  HalFile f = Storage.open(path, O_RDONLY);
  if (!f) return false;
  uint32_t magic = 0;
  BookState s;
  if (!readAll(f, &magic, 4) || magic != kStateMagic || !readAll(f, &s, sizeof(s))) return false;
  s.speedX100 = std::max<uint16_t>(50, std::min<uint16_t>(300, s.speedX100));
  out = s;
  return true;
}

}  // namespace

// The position is saved every 15 s while a book plays, so the power can go in
// the middle of a save. FAT cannot rename onto an existing name, so the save
// is: write <id>.state.tmp in full; move the old .state aside to .state.bak;
// move .tmp into place. At every step one complete copy is on the card, and
// this reads them newest first: .state, a finished .tmp (the power went
// before its rename), then .bak.
bool loadBookState(const char* bookPath, BookState& out) {
  char p[64];
  statePath(bookPath, "state", p, sizeof(p));
  char other[72];
  if (readState(p, out)) return true;
  snprintf(other, sizeof(other), "%s.tmp", p);
  if (readState(other, out)) return true;
  snprintf(other, sizeof(other), "%s.bak", p);
  return readState(other, out);
}

bool saveBookState(const char* bookPath, const BookState& state) {
  Storage.mkdir(kBookStateDir);
  char p[64];
  statePath(bookPath, "state", p, sizeof(p));
  char tmp[72];
  snprintf(tmp, sizeof(tmp), "%s.tmp", p);
  char bak[72];
  snprintf(bak, sizeof(bak), "%s.bak", p);
  // A save the power cut short after the old file had stepped aside: its
  // finished .tmp is the newest position. Put it in place before writing over it.
  if (!Storage.exists(p)) {
    BookState left;
    if (readState(tmp, left)) Storage.rename(tmp, p);
  }
  {
    HalFile f = Storage.open(tmp, O_WRONLY | O_CREAT | O_TRUNC);
    if (!f) return false;
    const uint32_t magic = kStateMagic;
    const bool ok = writeAll(f, &magic, 4) && writeAll(f, &state, sizeof(state));
    f.close();
    if (!ok) return false;
  }
  // (Until c.8.3: remove the old file, then rename. A cut between the two
  // left only the .tmp, which nothing read: the place in the book was lost.)
  if (Storage.exists(p)) {
    Storage.remove(bak);
    if (!Storage.rename(p, bak)) return false;
  }
  return Storage.rename(tmp, p);
}

uint32_t nextPlayCounter() {
  char p[64];
  snprintf(p, sizeof(p), "%s/counter.bin", kBookStateDir);
  uint32_t n = 0;
  {
    HalFile f = Storage.open(p, O_RDONLY);
    if (f) readAll(f, &n, 4);
  }
  n++;
  Storage.mkdir(kBookStateDir);
  HalFile f = Storage.open(p, O_WRONLY | O_CREAT | O_TRUNC);
  if (f) writeAll(f, &n, 4);
  return n;
}

bool lastBook(char* out, const size_t cap) {
  char p[64];
  snprintf(p, sizeof(p), "%s/last.txt", kBookStateDir);
  out[0] = '\0';
  HalFile f = Storage.open(p, O_RDONLY);
  if (!f) return false;
  const int n = f.read(out, cap - 1);
  out[n > 0 ? n : 0] = '\0';
  return out[0] != '\0' && Storage.exists(out);
}

void setLastBook(const char* path) {
  Storage.mkdir(kBookStateDir);
  char p[64];
  snprintf(p, sizeof(p), "%s/last.txt", kBookStateDir);
  HalFile f = Storage.open(p, O_WRONLY | O_CREAT | O_TRUNC);
  if (f) f.write(path, strlen(path));
}

bool readBookEntry(const char* bookPath, const uint32_t arrival, BookMeta& meta, BookEntry& e) {
  if (!meta.load(bookPath)) return false;
  e = BookEntry{};
  copyTrunc(e.path, sizeof(e.path), meta.path());
  copyTrunc(e.title, sizeof(e.title), meta.title());
  copyTrunc(e.author, sizeof(e.author), meta.author());
  e.format = meta.format();
  e.folder = meta.folder();
  e.totalMs = meta.totalMs();
  e.fileCount = meta.fileCount();
  e.chapterCount = meta.chapterCount();
  e.chaptersOnCard = meta.chaptersOnCard();
  e.cover = meta.cover();
  e.arrival = arrival;
  BookState st;
  if (loadBookState(e.path, st)) {
    const int file = std::min<int>(st.file, meta.fileCount() - 1);
    e.positionMs = meta.bookPosition(file, st.positionMs);
    e.started = e.positionMs > 0 || st.finished;
    e.finished = st.finished != 0;
    e.lastPlayed = st.lastPlayed;
  }
  return true;
}

bool scanBooks(BookList& out, void (*progress)(int, int, void*), void* ctx) {
  out.clear();
  struct Found {
    std::string path;
    uint32_t arrival;
  };
  std::vector<Found> found;
  {
    HalFile dir = Storage.open(kBooksDir, O_RDONLY);
    if (!dir || !dir.isDirectory()) return false;
    char name[256];
    for (HalFile e = dir.openNextFile(); e; e = dir.openNextFile()) {
      e.getName(name, sizeof(name));
      if (name[0] == '.') continue;
      if (!e.isDirectory() && formatFromPath(name) == Format::Unknown) continue;
      found.push_back(Found{std::string(kBooksDir) + "/" + name, e.modificationTime()});
    }
  }
  out.reserve(found.size());
  BookMeta meta;
  for (size_t i = 0; i < found.size(); i++) {
    if (progress) progress(static_cast<int>(i), static_cast<int>(found.size()), ctx);
    BookEntry e;
    if (readBookEntry(found[i].path.c_str(), found[i].arrival, meta, e)) out.push_back(e);
  }
  std::sort(out.begin(), out.end(), [](const BookEntry& a, const BookEntry& b) {
    char ka[96], kb[96];
    sortKey(a.title, ka, sizeof(ka));
    sortKey(b.title, kb, sizeof(kb));
    return naturalLess(ka, kb);
  });
  return true;
}

bool deleteBook(const char* bookPath) {
  // Only a book in the books folder, never the folder itself.
  const size_t root = strlen(kBooksDir);
  if (!bookPath || strncmp(bookPath, kBooksDir, root) != 0 || bookPath[root] != '/' || !bookPath[root + 1] ||
      strstr(bookPath, "/..")) {
    return false;
  }
  bool folder = false;
  {
    HalFile probe = Storage.open(bookPath, O_RDONLY);
    if (!probe) return false;
    folder = probe.isDirectory();
  }
  char last[256];
  const bool wasLast = lastBook(last, sizeof(last)) && strcmp(last, bookPath) == 0;  // asked while it is there
  bool gone;
  if (folder) {
    gone = Storage.removeDir(bookPath);
  } else {
    gone = Storage.remove(bookPath);
    // The picture beside it with its name ("Book.m4b" + "Book.jpg").
    char base[300];
    copyTrunc(base, sizeof(base), bookPath);
    if (char* dot = strrchr(base, '.')) {
      for (const char* ext : {".jpg", ".jpeg", ".png", ".JPG", ".JPEG", ".PNG"}) {
        snprintf(dot, sizeof(base) - (dot - base), "%s", ext);
        if (Storage.exists(base)) Storage.remove(base);
      }
    }
  }
  // What the library kept of it: the description, the place (and the copies a save leaves on the way).
  const char* kinds[] = {"meta", "meta.tmp", "state", "state.tmp", "state.bak"};
  for (const char* kind : kinds) {
    char p[72];
    statePath(bookPath, kind, p, sizeof(p));
    if (Storage.exists(p)) Storage.remove(p);
  }
  if (wasLast) {
    char p[64];
    snprintf(p, sizeof(p), "%s/last.txt", kBookStateDir);
    Storage.remove(p);
  }
  log::line("book deleted: %s (%s)", bookPath, gone ? "done" : "failed");
  return gone && !Storage.exists(bookPath);
}

}  // namespace audio

#endif  // CROSSFADE_AUDIO
