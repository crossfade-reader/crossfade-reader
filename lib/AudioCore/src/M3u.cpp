#include "M3u.h"

#include <cstring>

namespace audio {
namespace {

constexpr size_t kLine = 600;
constexpr size_t kPath = 512;

// Collapses "." and ".." segments and duplicate slashes in an absolute path, in place.
void normalize(char* p) {
  char* w = p;
  const char* r = p;
  while (*r) {
    if (*r == '/') {
      if (w == p || w[-1] != '/') *w++ = '/';
      r++;
      continue;
    }
    const char* seg = r;
    while (*r && *r != '/') r++;
    const size_t n = static_cast<size_t>(r - seg);
    if (n == 1 && seg[0] == '.') continue;
    if (n == 2 && seg[0] == '.' && seg[1] == '.') {
      // drop the previous segment
      if (w > p + 1) {
        w--;                                // the slash before ".."
        while (w > p && w[-1] != '/') w--;  // previous segment
      }
      continue;
    }
    std::memmove(w, seg, n);
    w += n;
  }
  if (w > p + 1 && w[-1] == '/') w--;
  *w = 0;
}

bool handleLine(char* line, const char* dir, bool (*cb)(const char*, void*), void* ctx, bool& keepGoing) {
  size_t n = std::strlen(line);
  while (n && (line[n - 1] == '\r' || line[n - 1] == ' ' || line[n - 1] == '\t')) line[--n] = 0;
  char* s = line;
  while (*s == ' ' || *s == '\t') s++;
  if (!*s || *s == '#') return true;
  for (char* c = s; *c; c++)
    if (*c == '\\') *c = '/';
  if (std::strstr(s, "://")) return true;                                                          // URL
  if (((s[0] >= 'A' && s[0] <= 'Z') || (s[0] >= 'a' && s[0] <= 'z')) && s[1] == ':') return true;  // drive letter
  char abs[kPath];
  size_t dl = std::strlen(dir);
  while (dl > 1 && dir[dl - 1] == '/') dl--;
  if (s[0] == '/') {
    if (std::strlen(s) >= kPath) return true;
    std::strcpy(abs, s);
  } else {
    if (dl + 1 + std::strlen(s) >= kPath) return true;
    std::memcpy(abs, dir, dl);
    abs[dl] = 0;
    if (dl == 0 || abs[dl - 1] != '/') std::strcat(abs, "/");
    std::strcat(abs, s);
  }
  normalize(abs);
  keepGoing = cb(abs, ctx);
  return true;
}

}  // namespace

bool parseM3u(AudioFile& f, const char* dir, bool (*onEntry)(const char*, void*), void* ctx) {
  if (!f.seek(0)) return false;
  char chunk[256];
  char line[kLine];
  size_t len = 0;
  bool overflow = false, first = true, keepGoing = true;
  for (;;) {
    const int32_t r = f.read(chunk, sizeof(chunk));
    if (r < 0) return false;
    if (r == 0) break;
    for (int32_t i = 0; i < r && keepGoing; i++) {
      const char c = chunk[i];
      if (c == '\n') {
        line[len] = 0;
        if (!overflow) handleLine(line, dir, onEntry, ctx, keepGoing);
        len = 0;
        overflow = false;
        first = false;
        continue;
      }
      if (len + 1 < kLine) {
        line[len++] = c;
        if (first && len == 3 && static_cast<uint8_t>(line[0]) == 0xEF && static_cast<uint8_t>(line[1]) == 0xBB &&
            static_cast<uint8_t>(line[2]) == 0xBF)
          len = 0;  // UTF-8 BOM
      } else {
        overflow = true;
      }
    }
    if (!keepGoing) return true;
  }
  if (len && !overflow) {
    line[len] = 0;
    handleLine(line, dir, onEntry, ctx, keepGoing);
  }
  return true;
}

}  // namespace audio
