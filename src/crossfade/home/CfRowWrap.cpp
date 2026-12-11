#include "CfRowWrap.h"

#include <cstdio>
#include <cstring>

namespace cf::home::rowwrap {

namespace {

constexpr char kEllipsis[] = "\xE2\x80\xA6";

bool continuation(const char c) { return (static_cast<unsigned char>(c) & 0xC0) == 0x80; }

// `len` bytes of s, then the tail, into out (cut short at a character's start if it would not fit the buffer).
void join(char* out, const char* s, int len, const char* tail) {
  const int tailLen = static_cast<int>(strlen(tail));
  if (len > kLineBytes - 1 - tailLen) {
    len = kLineBytes - 1 - tailLen;
    while (len > 0 && continuation(s[len])) --len;
  }
  if (len < 0) len = 0;
  memcpy(out, s, static_cast<size_t>(len));
  memcpy(out + len, tail, static_cast<size_t>(tailLen) + 1);
}

int trimEnd(const char* s, int len) {
  while (len > 0 && s[len - 1] == ' ') --len;
  return len;
}

const char* skipSpaces(const char* s) {
  while (*s == ' ') ++s;
  return s;
}

// The longest start of s (whole characters, at least one when s has any) that fits room with `after` behind it.
int fitLetters(const char* s, const char* after, const int room, const Measure measure, const void* context) {
  char buf[kLineBytes];
  const int n = static_cast<int>(strlen(s));
  int best = 0;
  for (int at = 1; at <= n; ++at) {
    if (at < n && continuation(s[at])) continue;
    join(buf, s, at, after);
    if (measure(context, buf) > room) break;
    best = at;
  }
  return best;
}

}  // namespace

void layout(const char* name, const char* tail, const int room, const Measure measure, const void* context,
            Lines& out) {
  out = Lines{};
  name = skipSpaces(name ? name : "");
  tail = tail ? tail : "";
  const int nameLen = trimEnd(name, static_cast<int>(strlen(name)));
  if (nameLen == 0 && !*tail) return;
  char buf[kLineBytes];
  join(buf, name, nameLen, tail);
  if (measure(context, buf) <= room || nameLen == 0) {
    memcpy(out.line[0], buf, sizeof(buf));
    out.count = 1;
    return;
  }

  // The first line: the most whole words that fit (ends[] holds where each word that fits ends).
  int ends[kLineBytes / 2];
  int words = 0;
  for (int at = 0; at < nameLen && words < kLineBytes / 2;) {
    int end = at;
    while (end < nameLen && name[end] != ' ') ++end;
    join(buf, name, end, "");
    if (measure(context, buf) > room) break;
    ends[words++] = end;
    at = end;
    while (at < nameLen && name[at] == ' ') ++at;
  }
  int firstLen;
  if (words == 0) {
    // One word wider than the room: as many of its letters as fit, at least one.
    char word[kLineBytes];
    int end = 0;
    while (end < nameLen && name[end] != ' ') ++end;
    join(word, name, end, "");
    firstLen = fitLetters(word, "", room, measure, context);
    if (firstLen == 0) {
      firstLen = 1;
      while (firstLen < end && continuation(name[firstLen])) ++firstLen;
    }
  } else {
    firstLen = ends[words - 1];
    // The whole name fits the first line but not with the tail: its last word goes down with it, where it fits.
    if (firstLen >= nameLen && words >= 2 && *tail) {
      const char* last = skipSpaces(name + ends[words - 2]);
      join(buf, last, nameLen - static_cast<int>(last - name), tail);
      if (measure(context, buf) <= room) firstLen = ends[words - 2];
    }
  }
  join(out.line[0], name, trimEnd(name, firstLen), "");
  out.count = 2;

  // The second line: the rest and the tail; shortened before the tail when it does not fit.
  const char* rest = skipSpaces(name + firstLen);
  const int restLen = nameLen - static_cast<int>(rest - name);
  const char* tailHere = restLen > 0 ? tail : skipSpaces(tail);  // a tail on its own line has no leading space
  join(out.line[1], rest, restLen, tailHere);
  // Fits; or nothing of the name is on it (a tail wider than the room is drawn whole: it is never shortened).
  if (measure(context, out.line[1]) <= room || restLen == 0) return;
  char restText[kLineBytes];
  join(restText, rest, restLen, "");
  char after[kLineBytes];
  snprintf(after, sizeof(after), "%s%s", kEllipsis, tailHere);
  const int keep = fitLetters(restText, after, room, measure, context);
  join(buf, restText, trimEnd(restText, keep), "");
  snprintf(out.line[1], sizeof(out.line[1]), "%s%s", buf, after);
  out.shortened = true;
}

}  // namespace cf::home::rowwrap
