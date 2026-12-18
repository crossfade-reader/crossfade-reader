#pragma once

// A reader for the directory's answers: a JSON array of flat objects. No tree is built (the answers are tens of
// kilobytes and the device's small heap has none to spare): objects are found in the text, and a field's value is
// read out of one object as text. Pure.

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace radio::json {

// Past the string that starts at p (p[0] == '"'); nullptr when it does not end.
inline const char* skipString(const char* p, const char* end) {
  for (++p; p < end; ++p) {
    if (*p == '\\') {
      ++p;
    } else if (*p == '"') {
      return p + 1;
    }
  }
  return nullptr;
}

// The next object of the array at or after p: [objStart, objEnd) with its braces. False: no more.
inline bool nextObject(const char*& p, const char* end, const char*& objStart, const char*& objEnd) {
  while (p < end && *p != '{') {
    if (*p == '"') {
      p = skipString(p, end);
      if (!p) return false;
      continue;
    }
    ++p;
  }
  if (p >= end) return false;
  objStart = p;
  int depth = 0;
  while (p < end) {
    if (*p == '"') {
      p = skipString(p, end);
      if (!p) return false;
      continue;
    }
    if (*p == '{' || *p == '[') depth++;
    if (*p == '}' || *p == ']') {
      depth--;
      if (depth == 0) {
        objEnd = ++p;
        return true;
      }
    }
    ++p;
  }
  return false;
}

inline int hexVal(const char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

inline void putUtf8(uint32_t cp, char* out, size_t cap, size_t& n) {
  char b[4];
  int len = 0;
  if (cp < 0x80) {
    b[len++] = static_cast<char>(cp);
  } else if (cp < 0x800) {
    b[len++] = static_cast<char>(0xC0 | (cp >> 6));
    b[len++] = static_cast<char>(0x80 | (cp & 0x3F));
  } else if (cp < 0x10000) {
    b[len++] = static_cast<char>(0xE0 | (cp >> 12));
    b[len++] = static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
    b[len++] = static_cast<char>(0x80 | (cp & 0x3F));
  } else {
    b[len++] = static_cast<char>(0xF0 | (cp >> 18));
    b[len++] = static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
    b[len++] = static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
    b[len++] = static_cast<char>(0x80 | (cp & 0x3F));
  }
  if (n + static_cast<size_t>(len) >= cap) {
    n = cap;  // full: nothing more is taken, so no half character is left at the end
    return;
  }
  for (int i = 0; i < len; i++) out[n++] = b[i];
}

// A string cut at n bytes: n moved back to the start of a character the cut would leave unfinished (7a-14).
inline size_t wholeUtf8(const char* s, size_t n) {
  if (n == 0) return 0;
  size_t k = n - 1;
  while (k > 0 && (static_cast<uint8_t>(s[k]) & 0xC0) == 0x80) k--;
  const uint8_t lead = static_cast<uint8_t>(s[k]);
  const size_t want = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
  return n - k < want ? k : n;
}

// The value of `key` in the object [obj, objEnd): a string without its quotes and escapes, or a number, true, false
// or null as written. False (out ""): no such key. A string longer than cap is cut on a character's boundary.
inline bool field(const char* obj, const char* objEnd, const char* key, char* out, const size_t cap) {
  if (cap) out[0] = '\0';
  const size_t keyLen = strlen(key);
  const char* p = obj + 1;
  int depth = 0;
  while (p < objEnd) {
    if (*p == '{' || *p == '[') depth++;
    if (*p == '}' || *p == ']') depth--;
    if (*p != '"') {
      ++p;
      continue;
    }
    const char* strEnd = skipString(p, objEnd);
    if (!strEnd) return false;
    const bool isKey = depth == 0 && static_cast<size_t>(strEnd - p) == keyLen + 2 && memcmp(p + 1, key, keyLen) == 0;
    p = strEnd;
    if (!isKey) continue;
    while (p < objEnd && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) ++p;
    if (p >= objEnd || *p != ':') continue;  // it was a value that reads like the key
    ++p;
    while (p < objEnd && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) ++p;
    size_t n = 0;
    if (p < objEnd && *p == '"') {
      const char* valEnd = skipString(p, objEnd);
      if (!valEnd) return false;
      const char* q = p + 1;
      for (; q < valEnd - 1 && n + 1 < cap; ++q) {
        if (*q != '\\') {
          out[n++] = *q;
          continue;
        }
        ++q;
        switch (*q) {
          case 'n':
          case 'r':
          case 't':
          case 'b':
          case 'f':
            out[n++] = ' ';
            break;
          case 'u': {
            uint32_t cp = 0;
            bool ok = q + 4 < valEnd;
            for (int i = 1; ok && i <= 4; i++) {
              const int h = hexVal(q[i]);
              if (h < 0) ok = false;
              cp = (cp << 4) | static_cast<uint32_t>(h < 0 ? 0 : h);
            }
            if (!ok) break;
            q += 4;
            if (cp >= 0xD800 && cp <= 0xDBFF && q + 6 < valEnd && q[1] == '\\' && q[2] == 'u') {
              uint32_t lo = 0;
              bool ok2 = true;
              for (int i = 3; i <= 6; i++) {
                const int h = hexVal(q[i]);
                if (h < 0) ok2 = false;
                lo = (lo << 4) | static_cast<uint32_t>(h < 0 ? 0 : h);
              }
              if (ok2 && lo >= 0xDC00 && lo <= 0xDFFF) {
                cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                q += 6;
              }
            }
            if (cp >= 0xD800 && cp <= 0xDFFF) break;  // half of a pair alone: no character (7a-14)
            if (cp < 0x20) cp = ' ';
            putUtf8(cp, out, cap, n);
            if (n >= cap) n = cap - 1;
            break;
          }
          default:
            out[n++] = *q;  // \" \\ \/
        }
      }
      if (q < valEnd - 1) n = wholeUtf8(out, n);  // cut short
    } else {
      while (p < objEnd && *p != ',' && *p != '}' && *p != ' ' && *p != '\n' && *p != '\r' && n + 1 < cap) out[n++] = *p++;
    }
    if (cap) out[n < cap ? n : cap - 1] = '\0';
    return true;
  }
  return false;
}

}  // namespace radio::json
