#include "Text.h"

#include <cstring>

namespace audio {
namespace {
inline int lower(int c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }
inline bool isDigit(int c) { return c >= '0' && c <= '9'; }
inline bool isAlnumAscii(unsigned c) {
  return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c >= 0x80;
}
}  // namespace

int naturalCompare(const char* a, const char* b) {
  while (*a && *b) {
    if (isDigit(*a) && isDigit(*b)) {
      while (*a == '0' && isDigit(a[1])) a++;
      while (*b == '0' && isDigit(b[1])) b++;
      const char* ea = a;
      const char* eb = b;
      while (isDigit(*ea)) ea++;
      while (isDigit(*eb)) eb++;
      const size_t la = static_cast<size_t>(ea - a), lb = static_cast<size_t>(eb - b);
      if (la != lb) return la < lb ? -1 : 1;
      const int c = std::memcmp(a, b, la);
      if (c) return c < 0 ? -1 : 1;
      a = ea;
      b = eb;
      continue;
    }
    const int ca = lower(static_cast<unsigned char>(*a)), cb = lower(static_cast<unsigned char>(*b));
    if (ca != cb) return ca < cb ? -1 : 1;
    a++;
    b++;
  }
  if (*a) return 1;
  if (*b) return -1;
  return 0;
}
bool naturalLess(const char* a, const char* b) { return naturalCompare(a, b) < 0; }

void copyTrunc(char* dst, size_t cap, const char* src) {
  Utf8Out o(dst, cap);
  o.putUtf8(reinterpret_cast<const uint8_t*>(src), std::strlen(src));
}

void sortKey(const char* in, char* out, size_t outSize) {
  if (!outSize) return;
  const char* p = in;
  while (*p && !isAlnumAscii(static_cast<unsigned char>(*p))) p++;
  if ((p[0] == 'T' || p[0] == 't') && (p[1] == 'H' || p[1] == 'h') && (p[2] == 'E' || p[2] == 'e') && p[3] == ' ' &&
      p[4]) {
    p += 4;
  } else if ((p[0] == 'A' || p[0] == 'a') && p[1] == ' ' && p[2]) {
    p += 2;
  }
  while (*p == ' ') p++;
  copyTrunc(out, outSize, p);
}

void Utf8Out::put(uint32_t cp) {
  if (full_ || !cap_) return;
  if (cp > 0x10FFFF || (cp >= 0xD800 && cp < 0xE000)) cp = '?';
  uint8_t buf[4];
  int n;
  if (cp < 0x80) {
    buf[0] = static_cast<uint8_t>(cp);
    n = 1;
  } else if (cp < 0x800) {
    buf[0] = static_cast<uint8_t>(0xC0 | (cp >> 6));
    buf[1] = static_cast<uint8_t>(0x80 | (cp & 0x3F));
    n = 2;
  } else if (cp < 0x10000) {
    buf[0] = static_cast<uint8_t>(0xE0 | (cp >> 12));
    buf[1] = static_cast<uint8_t>(0x80 | ((cp >> 6) & 0x3F));
    buf[2] = static_cast<uint8_t>(0x80 | (cp & 0x3F));
    n = 3;
  } else {
    buf[0] = static_cast<uint8_t>(0xF0 | (cp >> 18));
    buf[1] = static_cast<uint8_t>(0x80 | ((cp >> 12) & 0x3F));
    buf[2] = static_cast<uint8_t>(0x80 | ((cp >> 6) & 0x3F));
    buf[3] = static_cast<uint8_t>(0x80 | (cp & 0x3F));
    n = 4;
  }
  if (len_ + static_cast<size_t>(n) + 1 > cap_) {
    full_ = true;
    return;
  }
  std::memcpy(d_ + len_, buf, static_cast<size_t>(n));
  len_ += static_cast<size_t>(n);
  d_[len_] = 0;
}

void Utf8Out::putUtf8(const uint8_t* s, size_t n) {
  size_t i = 0;
  while (i < n && !full_) {
    const uint8_t c = s[i];
    if (c == 0) break;
    int need = 0;
    uint32_t cp = 0, minv = 0;
    if (c < 0x80) {
      put(c);
      i++;
      continue;
    } else if (c >= 0xC2 && c < 0xE0) {
      need = 1;
      cp = c & 0x1F;
      minv = 0x80;
    } else if (c >= 0xE0 && c < 0xF0) {
      need = 2;
      cp = c & 0x0F;
      minv = 0x800;
    } else if (c >= 0xF0 && c < 0xF5) {
      need = 3;
      cp = c & 0x07;
      minv = 0x10000;
    } else {
      put('?');
      i++;
      continue;
    }
    if (i + static_cast<size_t>(need) >= n) {  // truncated sequence at the end
      put('?');
      break;
    }
    bool ok = true;
    for (int k = 1; k <= need; k++) {
      const uint8_t cc = s[i + static_cast<size_t>(k)];
      if ((cc & 0xC0) != 0x80) {
        ok = false;
        break;
      }
      cp = (cp << 6) | (cc & 0x3F);
    }
    if (!ok || cp < minv) {
      put('?');
      i++;
    } else {
      put(cp);
      i += static_cast<size_t>(need) + 1;
    }
  }
}

size_t decodeId3Text(uint8_t enc, const uint8_t* s, size_t n, Utf8Out& out) {
  size_t i = 0;
  if (enc == 0) {
    while (i < n && s[i]) out.put(s[i++]);
    return i < n ? i + 1 : i;
  }
  if (enc == 3) {
    size_t e = 0;
    while (e < n && s[e]) e++;
    out.putUtf8(s, e);
    return e < n ? e + 1 : e;
  }
  // UTF-16
  bool be = (enc == 2);
  if (enc == 1 && n >= 2) {
    if (s[0] == 0xFF && s[1] == 0xFE) {
      be = false;
      i = 2;
    } else if (s[0] == 0xFE && s[1] == 0xFF) {
      be = true;
      i = 2;
    }
  }
  while (i + 1 < n) {
    uint32_t u = be ? (static_cast<uint32_t>(s[i]) << 8 | s[i + 1]) : (static_cast<uint32_t>(s[i + 1]) << 8 | s[i]);
    i += 2;
    if (u == 0) return i;
    if (u >= 0xD800 && u < 0xDC00 && i + 1 < n) {
      const uint32_t u2 =
          be ? (static_cast<uint32_t>(s[i]) << 8 | s[i + 1]) : (static_cast<uint32_t>(s[i + 1]) << 8 | s[i]);
      if (u2 >= 0xDC00 && u2 < 0xE000) {
        u = 0x10000 + ((u - 0xD800) << 10) + (u2 - 0xDC00);
        i += 2;
      }
    }
    out.put(u);
  }
  return i;
}

}  // namespace audio
