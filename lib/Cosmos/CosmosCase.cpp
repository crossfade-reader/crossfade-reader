#include "CosmosCase.h"

#include <cstring>

namespace cosmos::casing {
namespace {

// Ranges where upper and lower case alternate: `from`..`to`, upper case on the even code points (evenUpper) or on
// the odd ones.
struct Pairs {
  unsigned from, to;
  bool evenUpper;
};
constexpr Pairs kPairs[] = {
    {0x0100, 0x012F, true},  {0x0132, 0x0137, true},  {0x0139, 0x0148, false}, {0x014A, 0x0177, true},
    {0x0179, 0x017E, false}, {0x01A0, 0x01A1, true},  {0x01AF, 0x01B0, false}, {0x0218, 0x021B, true},
    {0x0460, 0x0481, true},  {0x048A, 0x04BF, true},  {0x04C1, 0x04CE, false}, {0x04D0, 0x04FF, true},
    {0x1E00, 0x1E95, true},  {0x1EA0, 0x1EFF, true},
};

// The code point's other case within its pair range (wantLower: from upper to lower), or the code point.
unsigned paired(const unsigned cp, const bool wantLower) {
  for (const Pairs& p : kPairs) {
    if (cp < p.from || cp > p.to) continue;
    const bool isUpper = ((cp & 1u) == 0) == p.evenUpper;
    if (isUpper == wantLower) return wantLower ? cp + 1 : cp - 1;
    return cp;
  }
  return cp;
}

unsigned decode(const char* s, size_t& n) {
  const auto* u = reinterpret_cast<const unsigned char*>(s);
  if (u[0] < 0x80) {
    n = u[0] ? 1 : 0;
    return u[0];
  }
  if ((u[0] & 0xE0) == 0xC0 && (u[1] & 0xC0) == 0x80) {
    n = 2;
    return ((u[0] & 0x1Fu) << 6) | (u[1] & 0x3Fu);
  }
  if ((u[0] & 0xF0) == 0xE0 && (u[1] & 0xC0) == 0x80 && (u[2] & 0xC0) == 0x80) {
    n = 3;
    return ((u[0] & 0x0Fu) << 12) | ((u[1] & 0x3Fu) << 6) | (u[2] & 0x3Fu);
  }
  n = 0;  // a longer or broken sequence: left alone
  return 0;
}

size_t encode(const unsigned cp, char* out) {
  if (cp < 0x80) {
    out[0] = static_cast<char>(cp);
    return 1;
  }
  if (cp < 0x800) {
    out[0] = static_cast<char>(0xC0 | (cp >> 6));
    out[1] = static_cast<char>(0x80 | (cp & 0x3F));
    return 2;
  }
  out[0] = static_cast<char>(0xE0 | (cp >> 12));
  out[1] = static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
  out[2] = static_cast<char>(0x80 | (cp & 0x3F));
  return 3;
}

char* change(char* s, const size_t cap, const bool toUpper, const bool turkic) {
  if (!s || cap == 0) return s;
  size_t n = 0;
  const unsigned cp = decode(s, n);
  if (n == 0) return s;
  const unsigned to = toUpper ? upper(cp, turkic) : lower(cp, turkic);
  if (to == cp) return s;
  char bytes[3];
  const size_t m = encode(to, bytes);
  const size_t rest = std::strlen(s + n);
  if (m != n) {
    if (m + rest + 1 > cap) return s;
    std::memmove(s + m, s + n, rest + 1);
  }
  std::memcpy(s, bytes, m);
  return s;
}

}  // namespace

unsigned upper(const unsigned cp, const bool turkic) {
  if (cp >= 'a' && cp <= 'z') return turkic && cp == 'i' ? 0x0130 : cp - 32;
  if (turkic && cp == 0x0131) return 'I';
  if ((cp >= 0xE0 && cp <= 0xFE && cp != 0xF7)) return cp - 32;
  if (cp >= 0x0430 && cp <= 0x044F) return cp - 32;
  if (cp >= 0x0450 && cp <= 0x045F) return cp - 80;
  if (cp == 0x0259) return 0x018F;  // Azerbaijani schwa
  return paired(cp, false);
}

unsigned lower(const unsigned cp, const bool turkic) {
  if (cp >= 'A' && cp <= 'Z') return turkic && cp == 'I' ? 0x0131 : cp + 32;
  if (turkic && cp == 0x0130) return 'i';
  if ((cp >= 0xC0 && cp <= 0xDE && cp != 0xD7)) return cp + 32;
  if (cp >= 0x0410 && cp <= 0x042F) return cp + 32;
  if (cp >= 0x0400 && cp <= 0x040F) return cp + 80;
  if (cp == 0x018F) return 0x0259;
  return paired(cp, true);
}

char* upperFirst(char* s, const size_t cap, const bool turkic) { return change(s, cap, true, turkic); }
char* lowerFirst(char* s, const size_t cap, const bool turkic) { return change(s, cap, false, turkic); }

char* lowerAll(char* s, const size_t cap, const bool turkic) {
  if (!s || cap == 0) return s;
  for (size_t at = 0; s[at] && at < cap;) {
    change(s + at, cap - at, false, turkic);
    size_t n = 0;
    decode(s + at, n);
    at += n ? n : 1;
  }
  return s;
}

}  // namespace cosmos::casing
