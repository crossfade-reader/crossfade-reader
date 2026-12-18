#include "AudioConfig.h"

#if CROSSFADE_AUDIO

#include <HalStorage.h>
#include <strings.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <utility>

#include "ListenRules.h"
#include "PodcastLibrary.h"

namespace audio::podcast {

namespace {

constexpr uint32_t kEpisodesMagic = 0x31535045;  // "EPS1"
constexpr uint32_t kStateMagic = 0x31545345;     // "EST1"
// notes.bin: the magic, the count, then per episode its id (4 bytes), the text's length (2 bytes) and the text
// (no NUL). Its own file: episodes.bin is read record by record at a fixed size by every build so far.
constexpr uint32_t kNotesMagic = 0x3143534E;  // "NSC1"
constexpr int kMaxStates = 160;
constexpr int kMaxEpisodesPerShow = kKeepPerShow * 2;

void* (*g_alloc)(size_t) = &malloc;
void (*g_release)(void*) = &free;

template <typename T>
T* allocArray(const size_t n) {
  void* p = g_alloc(sizeof(T) * (n ? n : 1));
  if (!p) return nullptr;
  T* a = static_cast<T*>(p);
  for (size_t i = 0; i < n; i++) new (&a[i]) T();
  return a;
}

bool readAll(HalFile& f, void* p, const size_t n) { return f.read(p, n) == static_cast<int>(n); }
bool writeAll(HalFile& f, const void* p, const size_t n) { return f.write(p, n) == n; }

void cat3(char* out, const size_t cap, const char* a, const char* b, const char* c) {
  snprintf(out, cap, "%s/%s/%s", a, b, c);
}

// FAT cannot rename onto an existing name: write <path>.tmp in full, move the old file to .bak, move .tmp into
// place. One complete copy is on the card at every step; loadSafely() reads them newest first.
bool saveSafely(const char* path, const void* head, const size_t headSize, const void* body, const size_t bodySize) {
  char tmp[160];
  char bak[160];
  snprintf(tmp, sizeof(tmp), "%s.tmp", path);
  snprintf(bak, sizeof(bak), "%s.bak", path);
  if (!Storage.exists(path) && Storage.exists(tmp)) Storage.rename(tmp, path);  // an earlier save cut short
  {
    HalFile f = Storage.open(tmp, O_WRONLY | O_CREAT | O_TRUNC);
    if (!f) return false;
    const bool ok = writeAll(f, head, headSize) && (bodySize == 0 || writeAll(f, body, bodySize));
    f.close();
    if (!ok) {
      Storage.remove(tmp);
      return false;
    }
  }
  if (Storage.exists(path)) {
    Storage.remove(bak);
    if (!Storage.rename(path, bak)) return false;
  }
  return Storage.rename(tmp, path);
}

// Opens the newest complete copy (path, .tmp, .bak) whose first 4 bytes are `magic`.
bool openSafely(const char* path, const uint32_t magic, HalFile& out) {
  char other[160];
  for (int i = 0; i < 3; i++) {
    if (i == 0) {
      snprintf(other, sizeof(other), "%s", path);
    } else {
      snprintf(other, sizeof(other), "%s.%s", path, i == 1 ? "tmp" : "bak");
    }
    HalFile f = Storage.open(other, O_RDONLY);
    if (!f) continue;
    uint32_t m = 0;
    if (readAll(f, &m, 4) && m == magic) {
      out = std::move(f);
      return true;
    }
  }
  return false;
}

// Reads episodes.bin of a show folder into `out` (at most cap). Returns how many.
int readEpisodes(const char* folder, Episode* out, const int cap) {
  char p[160];
  cat3(p, sizeof(p), kDir, folder, "episodes.bin");
  HalFile f;
  if (!openSafely(p, kEpisodesMagic, f)) return 0;
  uint32_t n = 0;
  if (!readAll(f, &n, 4)) return 0;
  int got = 0;
  for (uint32_t i = 0; i < n && got < cap; i++) {
    if (!readAll(f, &out[got], sizeof(Episode))) break;
    out[got].title[sizeof(out[got].title) - 1] = '\0';
    out[got].url[sizeof(out[got].url) - 1] = '\0';
    out[got].file[sizeof(out[got].file) - 1] = '\0';
    out[got].type[sizeof(out[got].type) - 1] = '\0';
    got++;
  }
  return got;
}

bool writeEpisodes(const char* folder, const Episode* eps, const int n) {
  char p[160];
  cat3(p, sizeof(p), kDir, folder, "episodes.bin");
  const uint32_t head[2] = {kEpisodesMagic, static_cast<uint32_t>(n)};
  return saveSafely(p, head, sizeof(head), eps, sizeof(Episode) * static_cast<size_t>(n));
}

// Finds an episode's text in a notes.bin image (after its 8-byte head). Returns its length, 0 when not there.
size_t findNote(const uint8_t* body, const size_t size, const uint32_t count, const uint32_t id, const uint8_t*& text) {
  size_t at = 0;
  for (uint32_t i = 0; i < count && at + 6 <= size; i++) {
    uint32_t recId;
    uint16_t len;
    memcpy(&recId, body + at, 4);
    memcpy(&len, body + at + 4, 2);
    at += 6;
    if (len > size - at) return 0;  // cut short
    if (recId == id) {
      text = body + at;
      return len;
    }
    at += len;
  }
  return 0;
}

// The show's notes.bin, whole, in memory from g_alloc (the caller releases it). nullptr when there is none.
uint8_t* readNotes(const char* folder, size_t& size, uint32_t& count) {
  size = 0;
  count = 0;
  char p[160];
  cat3(p, sizeof(p), kDir, folder, "notes.bin");
  HalFile f;
  if (!openSafely(p, kNotesMagic, f)) return nullptr;
  if (!readAll(f, &count, 4)) return nullptr;
  const size_t fileSize = f.fileSize();
  if (fileSize <= 8 || fileSize > 8 + static_cast<size_t>(kMaxEpisodesPerShow) * (6 + kDescriptionBytes)) return nullptr;
  uint8_t* body = static_cast<uint8_t*>(g_alloc(fileSize - 8));
  if (!body) return nullptr;
  if (!readAll(f, body, fileSize - 8)) {
    g_release(body);
    return nullptr;
  }
  size = fileSize - 8;
  return body;
}

// Writes the show's notes.bin for the episodes kept: the feed's description when it gave one, else the one stored
// before. Not having the memory, or the write failing, loses descriptions only.
void writeNotes(const char* folder, const Episode* kept, const int keptCount, const Episode* parsed,
                const int parsedCount, const char (*descriptions)[kDescriptionBytes]) {
  size_t oldSize = 0;
  uint32_t oldCount = 0;
  uint8_t* old = readNotes(folder, oldSize, oldCount);
  if (!descriptions && !old) return;
  uint8_t* body = static_cast<uint8_t*>(g_alloc(static_cast<size_t>(keptCount ? keptCount : 1) * (6 + kDescriptionBytes)));
  if (!body) {
    if (old) g_release(old);
    return;
  }
  size_t at = 0;
  uint32_t n = 0;
  for (int i = 0; i < keptCount; i++) {
    const uint32_t id = kept[i].id;
    const uint8_t* text = nullptr;
    size_t len = 0;
    for (int k = 0; descriptions && k < parsedCount; k++) {
      if (parsed[k].id != id) continue;
      len = strnlen(descriptions[k], kDescriptionBytes - 1);
      text = reinterpret_cast<const uint8_t*>(descriptions[k]);
      break;
    }
    if (len == 0 && old) len = findNote(old, oldSize, oldCount, id, text);
    if (len == 0) continue;
    if (len > kDescriptionBytes - 1) len = kDescriptionBytes - 1;
    const uint16_t len16 = static_cast<uint16_t>(len);
    memcpy(body + at, &id, 4);
    memcpy(body + at + 4, &len16, 2);
    memcpy(body + at + 6, text, len);
    at += 6 + len;
    n++;
  }
  char p[160];
  cat3(p, sizeof(p), kDir, folder, "notes.bin");
  const uint32_t head[2] = {kNotesMagic, n};
  saveSafely(p, head, sizeof(head), body, at);
  g_release(body);
  if (old) g_release(old);
}

int readStates(const char* folder, EpisodeState* out, const int cap) {
  char p[160];
  cat3(p, sizeof(p), kDir, folder, "state.bin");
  HalFile f;
  if (!openSafely(p, kStateMagic, f)) return 0;
  uint32_t n = 0;
  if (!readAll(f, &n, 4)) return 0;
  int got = 0;
  for (uint32_t i = 0; i < n && got < cap; i++) {
    if (!readAll(f, &out[got], sizeof(EpisodeState))) break;
    got++;
  }
  return got;
}

bool readShow(const char* folder, ShowRecord& out) {
  char p[160];
  cat3(p, sizeof(p), kDir, folder, "show.bin");
  HalFile f;
  if (!openSafely(p, ShowRecord{}.magic, f)) return false;
  f.seek(0);
  if (!readAll(f, &out, sizeof(out)) || out.magic != ShowRecord{}.magic) return false;
  out.feedUrl[sizeof(out.feedUrl) - 1] = '\0';
  out.title[sizeof(out.title) - 1] = '\0';
  out.author[sizeof(out.author) - 1] = '\0';
  out.artwork[sizeof(out.artwork) - 1] = '\0';
  out.coverFile[sizeof(out.coverFile) - 1] = '\0';
  return true;
}

bool writeShow(const char* folder, const ShowRecord& rec) {
  char p[160];
  cat3(p, sizeof(p), kDir, folder, "show.bin");
  return saveSafely(p, &rec, sizeof(rec), nullptr, 0);
}

// The files in a show's folder, by name hash, with their sizes.
struct FolderFile {
  uint32_t hash;
  uint32_t size;
};

int listFolder(const char* folder, FolderFile* out, const int cap) {
  char p[160];
  snprintf(p, sizeof(p), "%s/%s", kDir, folder);
  HalFile d = Storage.open(p, O_RDONLY);
  if (!d || !d.isDirectory()) return 0;
  int n = 0;
  char name[256];
  for (HalFile e = d.openNextFile(); e && n < cap; e = d.openNextFile()) {
    if (e.isDirectory()) continue;
    e.getName(name, sizeof(name));
    out[n].hash = rules::hashText(name);
    out[n].size = static_cast<uint32_t>(e.fileSize());
    n++;
  }
  return n;
}

const FolderFile* findFile(const FolderFile* files, const int n, const uint32_t hash) {
  for (int i = 0; i < n; i++) {
    if (files[i].hash == hash) return &files[i];
  }
  return nullptr;
}

void civil(const int64_t days, int& y, int& m, int& d) {
  const int64_t z = days + 719468;
  const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
  const unsigned doe = static_cast<unsigned>(z - era * 146097);
  const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const unsigned mp = (5 * doy + 2) / 153;
  d = static_cast<int>(doy - (153 * mp + 2) / 5 + 1);
  m = static_cast<int>(mp < 10 ? mp + 3 : mp - 9);
  y = static_cast<int>(yoe + era * 400 + (m <= 2));
}

bool isHttp(const char* url) { return strncasecmp(url, "http://", 7) == 0 || strncasecmp(url, "https://", 8) == 0; }

void trimLine(char* s) {
  size_t n = strlen(s);
  while (n > 0 && (s[n - 1] == '\r' || s[n - 1] == '\n' || s[n - 1] == ' ' || s[n - 1] == '\t')) s[--n] = '\0';
  size_t i = 0;
  while (s[i] == ' ' || s[i] == '\t') i++;
  if (i) memmove(s, s + i, n - i + 1);
}

// 7a-14: the name in a trimmed line "# name: The Show" (any case, any spaces after '#'); nullptr for any other line.
const char* nameNote(const char* line) {
  if (line[0] != '#') return nullptr;
  const char* p = line + 1;
  while (*p == ' ' || *p == '\t') p++;
  if (strncasecmp(p, "name:", 5) != 0) return nullptr;
  p += 5;
  while (*p == ' ' || *p == '\t') p++;
  return p;
}

// A show's name as it is saved: one line, trimmed, cut on a UTF-8 boundary to fit cap.
void nameLine(const char* in, char* out, const size_t cap) {
  if (!cap) return;
  size_t n = 0;
  for (const char* p = in ? in : ""; *p && n + 1 < cap; p++) {
    const char c = *p;
    out[n++] = c == '\r' || c == '\n' || c == '\t' ? ' ' : c;
  }
  if (in && strlen(in) >= cap && n > 0) {
    size_t k = n - 1;
    while (k > 0 && (static_cast<unsigned char>(out[k]) & 0xC0) == 0x80) k--;
    const unsigned char lead = static_cast<unsigned char>(out[k]);
    const size_t want = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
    if (n - k < want) n = k;
  }
  out[n] = '\0';
  trimLine(out);
}

}  // namespace

void dateLabel(const int64_t published, char* out, const size_t cap) {
  if (published <= 0) {
    if (cap) out[0] = '\0';
    return;
  }
  static const char* const kMonths[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                        "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
  int y, m, d;
  civil(published / 86400, y, m, d);
  snprintf(out, cap, "%s %d, %d", kMonths[(m - 1) % 12], d, y);
}

void safeName(const char* title, char* out, const size_t cap) {
  if (cap == 0) return;
  size_t o = 0;
  bool space = false;
  for (const char* p = title ? title : ""; *p; p++) {
    char c = *p;
    if (strchr("/\\:*?\"<>|", c) || static_cast<unsigned char>(c) < 0x20) c = ' ';
    if (c == ' ') {
      space = o > 0;
      continue;
    }
    if (space) {
      if (o + 1 >= cap) break;
      out[o++] = ' ';
      space = false;
    }
    if (o + 1 >= cap) break;
    out[o++] = c;
  }
  // Never end inside a UTF-8 sequence: drop a last character that was cut short.
  if (o > 0) {
    size_t k = o - 1;
    while (k > 0 && (static_cast<unsigned char>(out[k]) & 0xC0) == 0x80) k--;
    const unsigned char lead = static_cast<unsigned char>(out[k]);
    const size_t want = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
    if (o - k < want) o = k;
  }
  // No trailing dots or spaces (FAT drops them).
  while (o > 0 && (out[o - 1] == '.' || out[o - 1] == ' ')) o--;
  out[o] = '\0';
  if (o == 0) snprintf(out, cap, "Podcast");
}

void episodeFileName(const Episode& e, char* out, const size_t cap) {
  char name[72];
  safeName(e.title, name, sizeof(name));
  const char* ext = e.format == Format::M4a ? ".m4a" : ".mp3";
  if (e.published > 0) {
    int y, m, d;
    civil(e.published / 86400, y, m, d);
    snprintf(out, cap, "%04d-%02d-%02d %s%s", y, m, d, name, ext);
  } else {
    snprintf(out, cap, "%08lx %s%s", static_cast<unsigned long>(e.id), name, ext);
  }
}

void Library::setAllocator(void* (*alloc)(size_t), void (*release)(void*)) {
  g_alloc = alloc;
  g_release = release;
}

Library& Library::get() {
  static Library library;
  return library;
}

void Library::clear() {
  if (feeds_) g_release(feeds_);  // names_ with it (one block)
  if (shows_) g_release(shows_);
  if (rows_) g_release(rows_);
  feeds_ = nullptr;
  names_ = nullptr;
  shows_ = nullptr;
  rows_ = nullptr;
  feedCount_ = showCount_ = rowCount_ = rowCapacity_ = 0;
  loaded_ = false;
}

bool Library::readFeeds() {
  // The addresses and their names in one block: alone the names would be small enough for the internal RAM when the
  // allocator is the default one (the sleep screen reads the shows too).
  constexpr size_t kUrls = sizeof(char[512]) * kMaxFeeds;
  auto* block = static_cast<char*>(g_alloc(kUrls + sizeof(char[kFeedNameBytes]) * kMaxFeeds));
  if (!block) return false;
  feeds_ = reinterpret_cast<char (*)[512]>(block);
  names_ = reinterpret_cast<char (*)[kFeedNameBytes]>(block + kUrls);
  HalFile f = Storage.open(kFeedsFile, O_RDONLY);
  if (!f) return true;
  char line[512];
  size_t n = 0;
  char c;
  bool overlong = false;
  char name[kFeedNameBytes] = "";  // a name note's, for the address on the next line
  const auto take = [&]() {
    line[n] = '\0';
    trimLine(line);
    if (!overlong && line[0] && line[0] != '#' && isHttp(line) && feedCount_ < kMaxFeeds) {
      bool dup = false;
      for (int i = 0; i < feedCount_; i++) dup |= strcmp(feeds_[i], line) == 0;
      if (!dup) {
        snprintf(feeds_[feedCount_], 512, "%s", line);
        memcpy(names_[feedCount_], name, sizeof(name));
        feedCount_++;
      }
    }
    const char* note = overlong ? nullptr : nameNote(line);
    if (note) {
      nameLine(note, name, sizeof(name));
    } else {
      name[0] = '\0';
    }
    n = 0;
    overlong = false;
  };
  while (f.read(&c, 1) == 1) {
    if (c == '\n') {
      take();
    } else if (n + 1 < sizeof(line)) {
      line[n++] = c;
    } else {
      overlong = true;
    }
  }
  if (n > 0) take();
  return true;
}

bool Library::removeFeed(const char* urlIn) {
  char url[512];
  snprintf(url, sizeof(url), "%s", urlIn ? urlIn : "");
  trimLine(url);
  if (!url[0]) return false;
  char tmp[64];
  snprintf(tmp, sizeof(tmp), "%s.tmp", kFeedsFile);
  bool found = false;
  {
    HalFile in = Storage.open(kFeedsFile, O_RDONLY);
    if (!in) return false;
    HalFile out = Storage.open(tmp, O_WRONLY | O_CREAT | O_TRUNC);
    if (!out) return false;
    // Line by line (a line is at most an address: 511 bytes; longer ones are copied through in pieces). A name note
    // is held back a line: it goes with the address under it.
    char line[600];
    size_t n = 0;
    char held[600];
    size_t heldLen = 0;
    bool holding = false;
    auto flush = [&](const bool newline) {
      char trimmed[600];
      memcpy(trimmed, line, n);
      trimmed[n] = 0;
      trimLine(trimmed);
      if (strcmp(trimmed, url) == 0) {
        found = true;
        holding = false;
      } else {
        if (holding) {
          writeAll(out, held, heldLen);
          writeAll(out, "\n", 1);
          holding = false;
        }
        if (newline && nameNote(trimmed)) {
          memcpy(held, line, n);
          heldLen = n;
          holding = true;
        } else {
          writeAll(out, line, n);
          if (newline) writeAll(out, "\n", 1);
        }
      }
      n = 0;
    };
    char buf[256];
    for (int got = in.read(buf, sizeof(buf)); got > 0; got = in.read(buf, sizeof(buf))) {
      for (int i = 0; i < got; i++) {
        if (buf[i] == '\n') {
          flush(true);
        } else if (n < sizeof(line) - 1) {
          line[n++] = buf[i];
        }
      }
    }
    if (n > 0) flush(false);
    if (holding) {
      writeAll(out, held, heldLen);
      writeAll(out, "\n", 1);
    }
    in.close();
  }
  if (!found) {
    Storage.remove(tmp);
    return false;
  }
  if (!Storage.remove(kFeedsFile) || !Storage.rename(tmp, kFeedsFile)) return false;
  loaded_ = false;
  load();
  return true;
}

bool Library::addFeed(const char* urlIn, const char* nameIn) {
  char url[512];
  snprintf(url, sizeof(url), "%s", urlIn ? urlIn : "");
  trimLine(url);
  if (!isHttp(url) || strchr(url, ' ')) return false;
  {
    // A host needs a dot ("https://feex" was saved once, and then failed every update with no way to remove it).
    const char* host = strstr(url, "://");
    host = host ? host + 3 : url;
    const char* end = strchr(host, '/');
    const size_t len = end ? static_cast<size_t>(end - host) : strlen(host);
    const char* dot = static_cast<const char*>(memchr(host, '.', len));
    if (len < 4 || !dot || dot == host || dot == host + len - 1) return false;
  }
  if (!loaded_) load();
  for (int i = 0; i < feedCount_; i++) {
    if (strcmp(feeds_[i], url) == 0) return false;
  }
  char name[kFeedNameBytes];
  nameLine(nameIn, name, sizeof(name));
  Storage.mkdir(kDir);
  // Append: the whole file again (a user's own notes in it stay), through a .tmp copy.
  char tmp[64];
  snprintf(tmp, sizeof(tmp), "%s.tmp", kFeedsFile);
  {
    HalFile out = Storage.open(tmp, O_WRONLY | O_CREAT | O_TRUNC);
    if (!out) return false;
    HalFile in = Storage.open(kFeedsFile, O_RDONLY);
    char buf[256];
    char last = '\n';
    if (in) {
      for (int n = in.read(buf, sizeof(buf)); n > 0; n = in.read(buf, sizeof(buf))) {
        if (!writeAll(out, buf, static_cast<size_t>(n))) return false;
        last = buf[n - 1];
      }
      in.close();
    }
    if (last != '\n' && !writeAll(out, "\n", 1)) return false;
    if (name[0]) {
      static constexpr char kNote[] = "# name: ";
      if (!writeAll(out, kNote, sizeof(kNote) - 1) || !writeAll(out, name, strlen(name)) || !writeAll(out, "\n", 1))
        return false;
    }
    if (!writeAll(out, url, strlen(url)) || !writeAll(out, "\n", 1)) return false;
  }
  if (Storage.exists(kFeedsFile) && !Storage.remove(kFeedsFile)) return false;
  if (!Storage.rename(tmp, kFeedsFile)) return false;
  if (feeds_ && names_ && feedCount_ < kMaxFeeds) {
    snprintf(feeds_[feedCount_], 512, "%s", url);
    memcpy(names_[feedCount_], name, sizeof(name));
    feedCount_++;
  }
  return true;
}

bool Library::loadShow(const char* folder) {
  if (showCount_ >= kMaxShows) return false;
  ShowEntry& s = shows_[showCount_];
  s = ShowEntry{};
  if (!readShow(folder, s.rec)) return false;
  snprintf(s.folder, sizeof(s.folder), "%s", folder);
  Episode* eps = allocArray<Episode>(kMaxEpisodesPerShow);
  EpisodeState* states = allocArray<EpisodeState>(kMaxStates);
  FolderFile* files = allocArray<FolderFile>(kMaxEpisodesPerShow * 2 + 8);
  if (!eps || !states || !files) {
    if (eps) g_release(eps);
    if (states) g_release(states);
    if (files) g_release(files);
    return false;
  }
  const int n = readEpisodes(folder, eps, kMaxEpisodesPerShow);
  const int ns = readStates(folder, states, kMaxStates);
  const int nf = listFolder(folder, files, kMaxEpisodesPerShow * 2 + 8);
  if (rowCount_ + n > rowCapacity_) {
    const int cap = std::max(rowCapacity_ * 2, rowCount_ + n + 64);
    Row* grown = allocArray<Row>(static_cast<size_t>(cap));
    if (!grown) {
      g_release(eps);
      g_release(states);
      g_release(files);
      return false;
    }
    if (rows_) {
      memcpy(static_cast<void*>(grown), rows_, sizeof(Row) * rowCount_);
      g_release(rows_);
    }
    rows_ = grown;
    rowCapacity_ = cap;
  }
  for (int i = 0; i < n; i++) {
    const Episode& e = eps[i];
    Row& r = rows_[rowCount_++];
    r = Row{};
    r.id = e.id;
    r.show = static_cast<uint16_t>(showCount_);
    r.format = static_cast<uint8_t>(e.format);
    r.published = e.published;
    r.durationS = e.durationS;
    r.sizeBytes = e.sizeBytes;
    snprintf(r.title, sizeof(r.title), "%s", e.title);
    for (int k = 0; k < ns; k++) {
      if (states[k].id != e.id) continue;
      r.positionMs = states[k].positionMs;
      if (states[k].played) r.flags |= Row::kPlayed;
      if (r.durationS == 0 && states[k].durationMs) r.durationS = states[k].durationMs / 1000;
    }
    if (e.file[0]) {
      if (findFile(files, nf, rules::hashText(e.file))) {
        r.flags |= Row::kDownloaded;
        s.downloaded++;
      } else {
        char part[112];
        snprintf(part, sizeof(part), "%s.part", e.file);
        if (const FolderFile* pf = findFile(files, nf, rules::hashText(part))) {
          r.flags |= Row::kPartial;
          r.partBytes = pf->size;
        }
      }
    }
    s.episodes++;
  }
  g_release(eps);
  g_release(states);
  g_release(files);
  showCount_++;
  return true;
}

void Library::sortRows() {
  std::sort(rows_, rows_ + rowCount_, [](const Row& a, const Row& b) {
    if (a.published != b.published) return a.published > b.published;
    if (a.show != b.show) return a.show < b.show;
    return a.id < b.id;
  });
}

bool Library::load() {
  clear();
  shows_ = allocArray<ShowEntry>(kMaxShows);
  if (!shows_ || !readFeeds()) {
    clear();
    return false;
  }
  HalFile d = Storage.open(kDir, O_RDONLY);
  if (d && d.isDirectory()) {
    char name[128];
    for (HalFile e = d.openNextFile(); e; e = d.openNextFile()) {
      if (!e.isDirectory()) continue;
      e.getName(name, sizeof(name));
      if (name[0] == '.') continue;
      e.close();
      loadShow(name);
    }
  }
  sortRows();
  loaded_ = true;
  return true;
}

namespace {
// version.bin (rc3): the feed's ETag and Last-Modified at its last complete read.
struct FeedVersionRecord {
  uint32_t magic = 0x31525646;  // "FVR1"
  char etag[72] = {};
  char modified[40] = {};
};

// A header value as it may be sent back: printable ASCII only (no line breaks), and it fits.
bool sendable(const char* v, const size_t cap) {
  const size_t n = strnlen(v, cap);
  if (n == 0 || n >= cap) return false;
  for (size_t i = 0; i < n; i++) {
    const unsigned char c = static_cast<unsigned char>(v[i]);
    if (c < 0x20 || c > 0x7E) return false;
  }
  return true;
}
}  // namespace

int Library::knownEpisodes(const char* feedUrl, Known* out, const int cap, Episode* scratch,
                           const int scratchCapacity) const {
  const int show = showForFeed(feedUrl);
  if (show < 0 || !out || !scratch) return 0;
  const int n = readEpisodes(shows_[show].folder, scratch, scratchCapacity);
  int got = 0;
  for (int i = 0; i < n && got < cap; i++) {
    out[got].id = scratch[i].id;
    out[got].published = scratch[i].published;
    out[got].titleKey = titleKey(scratch[i].title);
    got++;
  }
  return got;
}

bool Library::feedVersion(const char* feedUrl, char* etag, const size_t etagCap, char* modified,
                          const size_t modifiedCap) const {
  if (etagCap) etag[0] = '\0';
  if (modifiedCap) modified[0] = '\0';
  const int show = showForFeed(feedUrl);
  if (show < 0) return false;
  char p[160];
  cat3(p, sizeof(p), kDir, shows_[show].folder, "version.bin");
  HalFile f;
  if (!openSafely(p, FeedVersionRecord{}.magic, f)) return false;
  FeedVersionRecord r;
  if (!readAll(f, reinterpret_cast<uint8_t*>(&r) + 4, sizeof(r) - 4)) return false;
  r.etag[sizeof(r.etag) - 1] = '\0';
  r.modified[sizeof(r.modified) - 1] = '\0';
  if (sendable(r.etag, sizeof(r.etag))) snprintf(etag, etagCap, "%s", r.etag);
  if (sendable(r.modified, sizeof(r.modified))) snprintf(modified, modifiedCap, "%s", r.modified);
  return etag[0] || modified[0];
}

void Library::setFeedVersion(const char* feedUrl, const char* etag, const char* modified) {
  const int show = showForFeed(feedUrl);
  if (show < 0) return;
  char p[160];
  cat3(p, sizeof(p), kDir, shows_[show].folder, "version.bin");
  FeedVersionRecord r;
  if (etag && sendable(etag, sizeof(r.etag))) snprintf(r.etag, sizeof(r.etag), "%s", etag);
  if (modified && sendable(modified, sizeof(r.modified))) snprintf(r.modified, sizeof(r.modified), "%s", modified);
  if (!r.etag[0] && !r.modified[0]) {
    char other[168];
    for (const char* tail : {"", ".tmp", ".bak"}) {
      snprintf(other, sizeof(other), "%s%s", p, tail);
      if (Storage.exists(other)) Storage.remove(other);
    }
    return;
  }
  saveSafely(p, &r, sizeof(r), nullptr, 0);
}

int Library::showForFeed(const char* url) const {
  for (int i = 0; i < showCount_; i++) {
    if (strcmp(shows_[i].rec.feedUrl, url) == 0) return i;
  }
  return -1;
}

void Library::showCover(const int show, CoverRef& out) const {
  out = CoverRef{};
  if (show < 0 || show >= showCount_ || !shows_[show].rec.coverFile[0]) return;
  const ShowEntry& s = shows_[show];
  snprintf(out.path, sizeof(out.path), "%s/%s/%s", kDir, s.folder, s.rec.coverFile);
  out.type = strcasecmp(strrchr(s.rec.coverFile, '.') ? strrchr(s.rec.coverFile, '.') : "", ".png") == 0
                 ? CoverType::Png
                 : CoverType::Jpeg;
}

void Library::artworkPath(const int show, char* out, const size_t cap) const {
  if (show < 0 || show >= showCount_) {
    if (cap) out[0] = '\0';
    return;
  }
  const ShowEntry& s = shows_[show];
  const char* url = s.rec.artwork;
  const char* end = url;
  while (*end && *end != '?' && *end != '#') end++;
  const bool png = end - url >= 4 && strncasecmp(end - 4, ".png", 4) == 0;
  snprintf(out, cap, "%s/%s/%s", kDir, s.folder, png ? "cover.png" : "cover.jpg");
}

void Library::setCoverFetched(const int show, const char* fileName) {
  if (show < 0 || show >= showCount_) return;
  ShowEntry& s = shows_[show];
  snprintf(s.rec.coverFile, sizeof(s.rec.coverFile), "%s", fileName ? fileName : "");
  writeShow(s.folder, s.rec);
}

int Library::findRow(const uint16_t show, const uint32_t id) const {
  for (int i = 0; i < rowCount_; i++) {
    if (rows_[i].show == show && rows_[i].id == id) return i;
  }
  return -1;
}

int Library::storeFeed(const char* feedUrl, const Show& parsed, const Episode* episodes, const int count,
                       Episode* scratch, const int scratchCapacity,
                       const char (*descriptions)[kDescriptionBytes]) {
  if (!loaded_ && !load()) return -1;
  int show = showForFeed(feedUrl);
  Storage.mkdir(kDir);
  if (show < 0) {
    if (showCount_ >= kMaxShows) return -1;
    char base[56];
    safeName(parsed.title[0] ? parsed.title : "Podcast", base, sizeof(base));
    char folder[64];
    snprintf(folder, sizeof(folder), "%s", base);
    for (int k = 2; k < 100; k++) {
      char p[160];
      snprintf(p, sizeof(p), "%s/%s", kDir, folder);
      if (!Storage.exists(p)) break;
      snprintf(folder, sizeof(folder), "%s %d", base, k);
    }
    char p[160];
    snprintf(p, sizeof(p), "%s/%s", kDir, folder);
    if (!Storage.mkdir(p)) return -1;
    show = showCount_++;
    shows_[show] = ShowEntry{};
    snprintf(shows_[show].folder, sizeof(shows_[show].folder), "%s", folder);
    shows_[show].rec.feedId = rules::hashText(feedUrl);
    snprintf(shows_[show].rec.feedUrl, sizeof(shows_[show].rec.feedUrl), "%s", feedUrl);
  }
  ShowEntry& s = shows_[show];
  if (parsed.title[0]) snprintf(s.rec.title, sizeof(s.rec.title), "%s", parsed.title);
  if (!s.rec.title[0]) snprintf(s.rec.title, sizeof(s.rec.title), "%s", s.folder);
  snprintf(s.rec.author, sizeof(s.rec.author), "%s", parsed.author);
  if (strcmp(s.rec.artwork, parsed.artwork) != 0) {
    snprintf(s.rec.artwork, sizeof(s.rec.artwork), "%s", parsed.artwork);
    s.rec.coverFile[0] = '\0';  // new artwork: fetched again
  }
  // Merge what was kept with what the feed has now (by id); the feed's text wins, a kept file name stays.
  int n = readEpisodes(s.folder, scratch, scratchCapacity);
  for (int i = 0; i < count; i++) {
    const Episode& e = episodes[i];
    int at = -1;
    for (int k = 0; k < n; k++) {
      if (scratch[k].id == e.id) at = k;
    }
    if (at >= 0) {
      char file[sizeof(e.file)];
      snprintf(file, sizeof(file), "%s", scratch[at].file);
      scratch[at] = e;
      snprintf(scratch[at].file, sizeof(scratch[at].file), "%s", file);
    } else if (n < scratchCapacity) {
      scratch[n++] = e;
      scratch[n - 1].file[0] = '\0';
    }
  }
  std::sort(scratch, scratch + n, [](const Episode& a, const Episode& b) { return a.published > b.published; });
  // The newest kKeepPerShow stay, and any older one that has a download (or an unfinished one).
  int kept = 0;
  for (int i = 0; i < n; i++) {
    bool keep = i < kKeepPerShow;
    if (!keep && scratch[i].file[0]) {
      char p[200];
      snprintf(p, sizeof(p), "%s/%s/%s", kDir, s.folder, scratch[i].file);
      char part[208];
      snprintf(part, sizeof(part), "%s.part", p);
      keep = Storage.exists(p) || Storage.exists(part);
    }
    if (!keep) continue;
    if (kept != i) scratch[kept] = scratch[i];
    kept++;
  }
  // File names for the new ones, distinct within the show.
  for (int i = 0; i < kept; i++) {
    if (scratch[i].file[0]) continue;
    episodeFileName(scratch[i], scratch[i].file, sizeof(scratch[i].file));
    for (int k = 0; k < kept; k++) {
      if (k == i || strcmp(scratch[k].file, scratch[i].file) != 0) continue;
      char name[60];
      safeName(scratch[i].title, name, sizeof(name));
      snprintf(scratch[i].file, sizeof(scratch[i].file), "%08lx %s%s", static_cast<unsigned long>(scratch[i].id), name,
               scratch[i].format == Format::M4a ? ".m4a" : ".mp3");
      break;
    }
  }
  s.episodes = kept;
  if (!writeEpisodes(s.folder, scratch, kept) || !writeShow(s.folder, s.rec)) return -1;
  writeNotes(s.folder, scratch, kept, episodes, count, descriptions);
  return show;
}

bool Library::readDescription(const int row, char* out, const size_t cap) const {
  if (cap == 0) return false;
  out[0] = '\0';
  if (row < 0 || row >= rowCount_) return false;
  const Row& r = rows_[row];
  size_t size = 0;
  uint32_t count = 0;
  uint8_t* notes = readNotes(shows_[r.show].folder, size, count);
  if (!notes) return false;
  const uint8_t* text = nullptr;
  size_t len = findNote(notes, size, count, r.id, text);
  if (len > cap - 1) {
    // A smaller buffer than the text: cut on a UTF-8 boundary.
    len = cap - 1;
    while (len > 0 && (text[len] & 0xC0) == 0x80) len--;
  }
  if (len) memcpy(out, text, len);
  out[len] = '\0';
  g_release(notes);
  return len > 0;
}

bool Library::showHasDescriptions(const int row) const {
  if (row < 0 || row >= rowCount_) return false;
  char p[160];
  cat3(p, sizeof(p), kDir, shows_[rows_[row].show].folder, "notes.bin");
  return Storage.exists(p);
}

bool Library::readEpisode(const int row, Episode& out) const {
  if (row < 0 || row >= rowCount_) return false;
  const Row& r = rows_[row];
  const ShowEntry& s = shows_[r.show];
  char p[160];
  cat3(p, sizeof(p), kDir, s.folder, "episodes.bin");
  HalFile f;
  if (!openSafely(p, kEpisodesMagic, f)) return false;
  uint32_t n = 0;
  if (!readAll(f, &n, 4)) return false;
  for (uint32_t i = 0; i < n; i++) {
    if (!readAll(f, &out, sizeof(Episode))) return false;
    if (out.id == r.id) {
      out.title[sizeof(out.title) - 1] = '\0';
      out.url[sizeof(out.url) - 1] = '\0';
      out.file[sizeof(out.file) - 1] = '\0';
      out.type[sizeof(out.type) - 1] = '\0';
      return true;
    }
  }
  return false;
}

bool Library::audioPath(const int row, char* out, const size_t cap) const {
  Episode e;
  if (!readEpisode(row, e) || !e.file[0]) return false;
  snprintf(out, cap, "%s/%s/%s", kDir, shows_[rows_[row].show].folder, e.file);
  return true;
}

void Library::refreshDownload(const int row) {
  if (row < 0 || row >= rowCount_) return;
  Row& r = rows_[row];
  char p[256];
  if (!audioPath(row, p, sizeof(p))) return;
  const bool was = r.downloaded();
  r.flags &= static_cast<uint8_t>(~(Row::kDownloaded | Row::kPartial));
  r.partBytes = 0;
  if (Storage.exists(p)) {
    r.flags |= Row::kDownloaded;
  } else {
    char part[264];
    snprintf(part, sizeof(part), "%s.part", p);
    HalFile f = Storage.open(part, O_RDONLY);
    if (f) {
      r.flags |= Row::kPartial;
      r.partBytes = static_cast<uint32_t>(f.fileSize());
    }
  }
  ShowEntry& s = shows_[r.show];
  if (was != r.downloaded()) s.downloaded += r.downloaded() ? 1 : -1;
}

bool Library::deleteDownload(const int row) {
  char p[256];
  if (!audioPath(row, p, sizeof(p))) return false;
  char part[272];
  snprintf(part, sizeof(part), "%s.part", p);
  if (Storage.exists(part)) Storage.remove(part);
  snprintf(part, sizeof(part), "%s.part.len", p);  // the resumable download's note of the file's size
  if (Storage.exists(part)) Storage.remove(part);
  const bool ok = !Storage.exists(p) || Storage.remove(p);
  refreshDownload(row);
  return ok;
}

void Library::setPlayed(const int row, const bool played) {
  if (row < 0 || row >= rowCount_) return;
  Row& r = rows_[row];
  if (played) {
    r.flags |= Row::kPlayed;
    r.positionMs = 0;
  } else {
    r.flags &= static_cast<uint8_t>(~Row::kPlayed);
  }
  savePosition(shows_[r.show].folder, r.id, r.positionMs, r.durationS * 1000, played);
}

bool Library::savePosition(const char* folder, const uint32_t id, const uint32_t positionMs, const uint32_t durationMs,
                           const bool played) {
  EpisodeState* states = allocArray<EpisodeState>(kMaxStates);
  if (!states) return false;
  int n = readStates(folder, states, kMaxStates);
  int at = -1;
  for (int i = 0; i < n; i++) {
    if (states[i].id == id) at = i;
  }
  if (at < 0) {
    if (n == kMaxStates) {
      // The oldest entries are for episodes long gone from the feed: drop the first.
      memmove(static_cast<void*>(states), states + 1, sizeof(EpisodeState) * (kMaxStates - 1));
      n--;
    }
    at = n++;
    states[at] = EpisodeState{};
    states[at].id = id;
  }
  states[at].positionMs = played ? 0 : positionMs;
  if (durationMs) states[at].durationMs = durationMs;
  states[at].played = played ? 1 : 0;
  char p[160];
  cat3(p, sizeof(p), kDir, folder, "state.bin");
  const uint32_t head[2] = {kStateMagic, static_cast<uint32_t>(n)};
  const bool ok = saveSafely(p, head, sizeof(head), states, sizeof(EpisodeState) * static_cast<size_t>(n));
  g_release(states);
  // The index, when loaded, follows.
  Library& lib = get();
  if (lib.loaded_) {
    for (int s = 0; s < lib.showCount_; s++) {
      if (strcmp(lib.shows_[s].folder, folder) != 0) continue;
      const int r = lib.findRow(static_cast<uint16_t>(s), id);
      if (r < 0) break;
      lib.rows_[r].positionMs = played ? 0 : positionMs;
      if (played) {
        lib.rows_[r].flags |= Row::kPlayed;
      } else {
        lib.rows_[r].flags &= static_cast<uint8_t>(~Row::kPlayed);
      }
      break;
    }
  }
  return ok;
}

bool Library::loadPosition(const char* folder, const uint32_t id, EpisodeState& out) {
  EpisodeState* states = allocArray<EpisodeState>(kMaxStates);
  if (!states) return false;
  const int n = readStates(folder, states, kMaxStates);
  bool found = false;
  for (int i = 0; i < n; i++) {
    if (states[i].id == id) {
      out = states[i];
      found = true;
    }
  }
  g_release(states);
  return found;
}

}  // namespace audio::podcast

#endif  // CROSSFADE_AUDIO
