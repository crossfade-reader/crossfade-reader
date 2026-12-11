#include "CalSubscriptions.h"

#include <cctype>
#include <cstdio>
#include <initializer_list>
#include <cstring>

namespace cal {

uint32_t hashText(const char* text, const size_t length) {
  uint32_t h = 2166136261u;
  for (size_t i = 0; i < length; ++i) {
    h ^= static_cast<uint8_t>(text[i]);
    h *= 16777619u;
  }
  return h ? h : 1;
}

const char* lineResultText(const LineResult result) {
  switch (result) {
    case LineResult::Accepted:
      return "accepted";
    case LineResult::AcceptedHttp:
      return "accepted, http read as https";
    case LineResult::NotAnAddress:
      return "not an address";
    case LineResult::NotHttps:
      return "not https or webcal";
    case LineResult::EmptyHost:
      return "no host";
    case LineResult::BadCharacter:
      return "bad character";
    case LineResult::TooLong:
      return "too long";
    case LineResult::TooMany:
      return "too many";
  }
  return "";
}

namespace {

bool startsWithNoCase(const char* s, const size_t len, const char* prefix) {
  const size_t n = strlen(prefix);
  if (len < n) return false;
  for (size_t i = 0; i < n; ++i) {
    if (tolower(static_cast<unsigned char>(s[i])) != prefix[i]) return false;
  }
  return true;
}

bool bytesAt(const char* s, const size_t len, const char* bytes) {
  const size_t n = strlen(bytes);
  return len >= n && memcmp(s, bytes, n) == 0;
}

// Bytes of white space at the start of s: a space, a tab, a non-breaking space, a zero-width space or a byte-order
// mark. 0 when there is none.
size_t spaceAtStart(const char* s, const size_t len) {
  if (len == 0) return 0;
  if (*s == ' ' || *s == '\t') return 1;
  if (bytesAt(s, len, "\xC2\xA0")) return 2;
  if (bytesAt(s, len, "\xE2\x80\x8B") || bytesAt(s, len, "\xEF\xBB\xBF")) return 3;
  return 0;
}
size_t spaceAtEnd(const char* s, const size_t len) {
  if (len == 0) return 0;
  if (s[len - 1] == ' ' || s[len - 1] == '\t') return 1;
  if (len >= 2 && bytesAt(s + len - 2, 2, "\xC2\xA0")) return 2;
  if (len >= 3 && (bytesAt(s + len - 3, 3, "\xE2\x80\x8B") || bytesAt(s + len - 3, 3, "\xEF\xBB\xBF"))) return 3;
  return 0;
}
// The same for a quote: " ' < > and the curly ones a word processor or a phone puts in.
size_t quoteAtStart(const char* s, const size_t len) {
  if (len == 0) return 0;
  if (*s == '"' || *s == '\'' || *s == '<') return 1;
  for (const char* q : {"\xE2\x80\x9C", "\xE2\x80\x9D", "\xE2\x80\x98", "\xE2\x80\x99"}) {
    if (bytesAt(s, len, q)) return 3;
  }
  if (bytesAt(s, len, "\xC2\xAB")) return 2;
  return 0;
}
size_t quoteAtEnd(const char* s, const size_t len) {
  if (len == 0) return 0;
  if (s[len - 1] == '"' || s[len - 1] == '\'' || s[len - 1] == '>') return 1;
  if (len >= 3) {
    for (const char* q : {"\xE2\x80\x9C", "\xE2\x80\x9D", "\xE2\x80\x98", "\xE2\x80\x99"}) {
      if (bytesAt(s + len - 3, 3, q)) return 3;
    }
  }
  if (len >= 2 && bytesAt(s + len - 2, 2, "\xC2\xBB")) return 2;
  return 0;
}

void trim(const char*& s, size_t& len) {
  for (size_t n; (n = spaceAtStart(s, len)) != 0;) {
    s += n;
    len -= n;
  }
  for (size_t n; (n = spaceAtEnd(s, len)) != 0;) len -= n;
}

// White space and quotes off both ends, in any order ("  “https://…” ").
void strip(const char*& s, size_t& len) {
  for (;;) {
    trim(s, len);
    const size_t a = quoteAtStart(s, len);
    s += a;
    len -= a;
    const size_t b = quoteAtEnd(s, len);
    len -= b;
    if (a == 0 && b == 0) return;
  }
}

// The length of the scheme an address starts with ("https://", "webcal://", "webcals://", "http://"); 0 when none.
size_t schemeAt(const char* s, const size_t len, bool* http = nullptr) {
  if (http) *http = false;
  if (startsWithNoCase(s, len, "https://")) return 8;
  if (startsWithNoCase(s, len, "webcals://")) return 10;
  if (startsWithNoCase(s, len, "webcal://")) return 9;
  if (startsWithNoCase(s, len, "http://")) {
    if (http) *http = true;
    return 7;
  }
  return 0;
}

// Where in the line an address starts; len when nowhere.
size_t findAddress(const char* s, const size_t len) {
  for (size_t i = 0; i < len; ++i) {
    if ((s[i] == 'h' || s[i] == 'H' || s[i] == 'w' || s[i] == 'W') && schemeAt(s + i, len - i) != 0) return i;
  }
  return len;
}

// Copies an address as https://...
LineResult copyAddress(const char* s, size_t len, char* out, const size_t cap, char* host, const size_t hostCap) {
  bool http = false;
  const size_t skip = schemeAt(s, len, &http);
  if (skip == 0) return LineResult::NotHttps;
  s += skip;
  len -= skip;
  if (len == 0 || *s == '/' || *s == '?' || *s == '#') return LineResult::EmptyHost;
  size_t hostLen = 0;
  while (hostLen < len && s[hostLen] != '/' && s[hostLen] != '?' && s[hostLen] != '#' && s[hostLen] != '@' &&
         static_cast<unsigned char>(s[hostLen]) > ' ') {
    ++hostLen;
  }
  // "user:secret@host" would put a secret into the log: no host is noted for such an address.
  if (hostLen < len && s[hostLen] == '@') hostLen = 0;
  snprintf(host, hostCap, "%.*s", static_cast<int>(hostLen), s);
  for (size_t i = 0; i < len; ++i) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    if (c <= ' ' || c == 0x7F) return LineResult::BadCharacter;
  }
  if (8 + len + 1 > cap) return LineResult::TooLong;
  memcpy(out, "https://", 8);
  memcpy(out + 8, s, len);
  out[8 + len] = '\0';
  return http ? LineResult::AcceptedHttp : LineResult::Accepted;
}

void copyName(const char* name, const size_t nameLen, char* out, const size_t cap) {
  // Cut on a UTF-8 character boundary.
  size_t cut = nameLen < cap - 1 ? nameLen : cap - 1;
  while (cut > 0 && cut < nameLen && (static_cast<uint8_t>(name[cut]) & 0xC0) == 0x80) --cut;
  while (cut > 0 && name[cut - 1] == ' ') --cut;
  memcpy(out, name, cut);
  out[cut] = '\0';
}

}  // namespace

namespace {

// The length in bytes of the line break at s (0: none there). \r\n is one break.
size_t lineBreakAt(const char* s, const size_t n) {
  const unsigned char c = static_cast<unsigned char>(s[0]);
  if (c == '\r') return n > 1 && s[1] == '\n' ? 2 : 1;
  if (c == '\n' || c == '\v' || c == '\f') return 1;
  if (c == 0xC2 && n > 1 && static_cast<unsigned char>(s[1]) == 0x85) return 2;
  if (c == 0xE2 && n > 2 && static_cast<unsigned char>(s[1]) == 0x80 &&
      (static_cast<unsigned char>(s[2]) == 0xA8 || static_cast<unsigned char>(s[2]) == 0xA9)) {
    return 3;
  }
  return 0;
}

}  // namespace

int parseSubscriptions(const char* text, const size_t length, Subscription* out, const int max,
                       SubscriptionTally* tally) {
  if (tally) *tally = SubscriptionTally{};
  if (!text || !out) return 0;
  int n = 0;
  size_t pos = 0;
  // A UTF-8 byte-order mark from a Windows editor.
  if (bytesAt(text, length, "\xEF\xBB\xBF")) pos = 3;
  // A rich-text document (TextEdit's default on a Mac, WordPad's on Windows) is not this file.
  if (bytesAt(text + pos, length - pos, "{\\rtf")) {
    if (tally) tally->rtf = true;
    return 0;
  }
  int number = 0;
  while (pos < length) {
    // A line ends with \n, \r\n or a lone \r, and with what pasted text carries in their place: a vertical tab
    // or form feed, NEL (U+0085), LINE SEPARATOR (U+2028, a "soft return") and PARAGRAPH SEPARATOR (U+2029).
    size_t end = pos;
    size_t breakLen = 0;
    while (end < length && (breakLen = lineBreakAt(text + end, length - end)) == 0) ++end;
    const char* line = text + pos;
    size_t len = end - pos;
    pos = end + (breakLen ? breakLen : 1);
    ++number;
    trim(line, len);
    if (len == 0 || *line == '#') continue;

    const char* name = nullptr;
    size_t nameLen = 0;
    const char* address = line;
    size_t addressLen = len;
    strip(address, addressLen);
    LineResult result = LineResult::Accepted;
    // "Name = address": the first '=' splits, unless the line already starts with an address (whose query may
    // hold '=' itself). Without an '=', an address further along the line has the name before it ("Name: address").
    if (schemeAt(address, addressLen) == 0) {
      const char* eq = static_cast<const char*>(memchr(line, '=', len));
      const size_t at = findAddress(line, len);
      if (eq && static_cast<size_t>(eq - line) < at) {
        name = line;
        nameLen = static_cast<size_t>(eq - line);
        address = eq + 1;
        addressLen = len - nameLen - 1;
      } else if (at < len) {
        name = line;
        nameLen = at;
        address = line + at;
        addressLen = len - at;
        // The ':' or '-' that stood for the '='.
        trim(name, nameLen);
        while (nameLen && (name[nameLen - 1] == ':' || name[nameLen - 1] == '-')) --nameLen;
      } else {
        result = LineResult::NotAnAddress;
      }
      strip(name, nameLen);
      strip(address, addressLen);
    }
    Subscription s;
    char host[sizeof(SubscriptionTally::Line::host)] = "";
    if (result == LineResult::Accepted) result = copyAddress(address, addressLen, s.url, sizeof(s.url), host, sizeof(host));
    if (name && nameLen) copyName(name, nameLen, s.name, sizeof(s.name));
    if (accepted(result) && n >= max) result = LineResult::TooMany;
    if (accepted(result)) {
      s.id = hashText(s.url, strlen(s.url));
      out[n++] = s;
    }
    if (tally) {
      ++tally->lines;
      ++(accepted(result) ? tally->accepted : tally->rejected);
      if (tally->lineCount < SubscriptionTally::kMaxLines) {
        SubscriptionTally::Line& l = tally->line[tally->lineCount++];
        l.number = static_cast<uint16_t>(number > 65535 ? 65535 : number);
        l.result = result;
        snprintf(l.name, sizeof(l.name), "%s", s.name);
        snprintf(l.host, sizeof(l.host), "%s", host);
      }
    }
  }
  return n;
}

}  // namespace cal
