#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

// The lock code of a Wi-Fi transfer session. The reader makes a random six-digit code when the web server starts and
// shows it on its File Transfer screen; a browser types it once and gets a session cookie. A WebDAV client, which
// cannot show a page, may send the code as the password of HTTP Basic authentication instead. Pure logic: the random
// source and the clock are passed in, so it runs in host tests (test/web_lock).
namespace weblock {

constexpr size_t CODE_LEN = 6;
constexpr size_t TOKEN_LEN = 32;  // hex characters (128 bits)
constexpr size_t MAX_SESSIONS = 6;
constexpr uint8_t FREE_ATTEMPTS = 5;         // wrong codes in a row before the first wait
constexpr uint32_t BASE_WAIT_MS = 30000;     // the first wait; it doubles with each further run of wrong codes
constexpr uint32_t MAX_WAIT_MS = 15 * 60000;  // the longest wait
constexpr const char* COOKIE_NAME = "cfSession";

using RandomFn = uint32_t (*)();  // the hardware source on the reader (esp_random)

// Equal text of the same length, in time that does not depend on where the first difference is.
inline bool sameText(const char* a, const char* b, const size_t n) {
  uint8_t diff = 0;
  for (size_t i = 0; i < n; i++) diff |= static_cast<uint8_t>(a[i] ^ b[i]);
  return diff == 0;
}

class Gate {
 public:
  enum class Attempt { Accepted, Wrong, Locked };

  // Turns the lock on with a new code and no sessions.
  void begin(const RandomFn random) {
    random_ = random;
    enabled_ = true;
    failures_ = 0;
    waitUntil_ = 0;
    waiting_ = false;
    memset(sessions_, 0, sizeof(sessions_));
    next_ = 0;
    makeCode();
  }
  void disable() {
    enabled_ = false;
    memset(code_, 0, sizeof(code_));
    memset(sessions_, 0, sizeof(sessions_));
  }
  bool enabled() const { return enabled_; }
  const char* code() const { return code_; }

  // A typed code. Accepted fills `token` (TOKEN_LEN + 1 bytes) with a new session token. Locked: too many wrong codes,
  // `retryAfterSec` says how long the wait is. A code tried while locked does not count and is not looked at.
  Attempt tryCode(const char* typed, const uint32_t nowMs, char* token, uint32_t& retryAfterSec) {
    retryAfterSec = 0;
    if (!enabled_) return Attempt::Locked;
    if (waiting_) {
      const int32_t left = static_cast<int32_t>(waitUntil_ - nowMs);
      if (left > 0) {
        retryAfterSec = static_cast<uint32_t>(left + 999) / 1000;
        return Attempt::Locked;
      }
      waiting_ = false;
    }
    if (codeMatches(typed)) {
      failures_ = 0;
      newSession(token);
      return Attempt::Accepted;
    }
    failures_++;
    if (failures_ % FREE_ATTEMPTS == 0) {
      uint32_t wait = BASE_WAIT_MS;
      for (uint32_t runs = failures_ / FREE_ATTEMPTS; runs > 1 && wait < MAX_WAIT_MS; runs--) wait *= 2;
      if (wait > MAX_WAIT_MS) wait = MAX_WAIT_MS;
      waiting_ = true;
      waitUntil_ = nowMs + wait;
      retryAfterSec = wait / 1000;
      return Attempt::Locked;
    }
    return Attempt::Wrong;
  }

  // Whether a Cookie header carries a live session.
  bool sessionValid(const char* cookieHeader) const {
    if (!enabled_ || !cookieHeader) return false;
    const size_t nameLen = strlen(COOKIE_NAME);
    for (const char* p = cookieHeader; *p;) {
      while (*p == ' ' || *p == ';') p++;
      if (strncmp(p, COOKIE_NAME, nameLen) == 0 && p[nameLen] == '=') {
        const char* value = p + nameLen + 1;
        size_t len = 0;
        while (value[len] && value[len] != ';' && value[len] != ' ') len++;
        return len == TOKEN_LEN && knownToken(value);
      }
      while (*p && *p != ';') p++;
    }
    return false;
  }

  // Whether an Authorization header is HTTP Basic with the code as its password (any user name). A wrong password
  // counts as a wrong code, and a locked gate refuses without looking.
  bool basicValid(const char* authorization, const uint32_t nowMs) {
    if (!enabled_ || !authorization || strncmp(authorization, "Basic ", 6) != 0) return false;
    char decoded[64];
    const size_t len = decodeBase64(authorization + 6, decoded, sizeof(decoded) - 1);
    decoded[len] = '\0';
    const char* colon = strchr(decoded, ':');
    if (!colon) return false;
    char token[TOKEN_LEN + 1];
    uint32_t retry = 0;
    return tryCode(colon + 1, nowMs, token, retry) == Attempt::Accepted;
  }

  // The Set-Cookie value for a session token.
  static void cookieFor(const char* token, char* out, const size_t cap) {
    size_t n = 0;
    const auto put = [&](const char* s) {
      while (*s && n + 1 < cap) out[n++] = *s++;
    };
    put(COOKIE_NAME);
    put("=");
    put(token);
    put("; Path=/; HttpOnly; SameSite=Strict");
    out[n] = '\0';
  }

 private:
  bool codeMatches(const char* typed) const {
    if (!typed || strlen(typed) != CODE_LEN) return false;
    return sameText(typed, code_, CODE_LEN);
  }
  bool knownToken(const char* candidate) const {
    bool found = false;  // every slot is compared, so the time does not say which one matched
    for (const auto& s : sessions_) {
      if (s[0] && sameText(candidate, s, TOKEN_LEN)) found = true;
    }
    return found;
  }
  void makeCode() {
    // Six digits, every one equally likely: a draw from the top sliver of the 32-bit range is thrown away.
    constexpr uint32_t LIMIT = 4294000000u;  // the largest multiple of 1,000,000 that fits
    uint32_t r = random_();
    while (r >= LIMIT) r = random_();
    r %= 1000000u;
    for (int i = static_cast<int>(CODE_LEN) - 1; i >= 0; i--) {
      code_[i] = static_cast<char>('0' + r % 10);
      r /= 10;
    }
    code_[CODE_LEN] = '\0';
  }
  void newSession(char* token) {
    static const char HEX_DIGITS[] = "0123456789abcdef";
    for (size_t w = 0; w < TOKEN_LEN / 8; w++) {
      const uint32_t r = random_();
      for (size_t i = 0; i < 8; i++) token[w * 8 + i] = HEX_DIGITS[(r >> (28 - 4 * i)) & 0xF];
    }
    token[TOKEN_LEN] = '\0';
    memcpy(sessions_[next_], token, TOKEN_LEN + 1);  // the oldest session is replaced when all slots are taken
    next_ = (next_ + 1) % MAX_SESSIONS;
  }
  static size_t decodeBase64(const char* in, char* out, const size_t cap) {
    size_t n = 0;
    uint32_t acc = 0;
    int bits = 0;
    for (; *in && *in != '='; in++) {
      const char c = *in;
      int v;
      if (c >= 'A' && c <= 'Z') v = c - 'A';
      else if (c >= 'a' && c <= 'z') v = c - 'a' + 26;
      else if (c >= '0' && c <= '9') v = c - '0' + 52;
      else if (c == '+') v = 62;
      else if (c == '/') v = 63;
      else return 0;
      acc = (acc << 6) | static_cast<uint32_t>(v);
      bits += 6;
      if (bits >= 8) {
        bits -= 8;
        if (n < cap) out[n++] = static_cast<char>((acc >> bits) & 0xFF);
      }
    }
    return n;
  }

  RandomFn random_ = nullptr;
  bool enabled_ = false;
  char code_[CODE_LEN + 1] = {};
  char sessions_[MAX_SESSIONS][TOKEN_LEN + 1] = {};
  size_t next_ = 0;
  uint32_t failures_ = 0;
  bool waiting_ = false;
  uint32_t waitUntil_ = 0;
};

// The hotspot's WPA2 passphrase for one session: letters and digits that cannot be mistaken for each other when typed
// from the reader's screen (no 0/o, 1/l/i). Twelve of 31 symbols is about 59 bits. Writes `length` characters and a
// terminator into `out` (length + 1 bytes); WPA2 needs 8 to 63.
inline void randomPassphrase(const RandomFn random, char* out, const size_t length) {
  static const char ALPHABET[] = "23456789abcdefghjkmnpqrstuvwxyz";
  constexpr uint32_t N = sizeof(ALPHABET) - 1;
  constexpr uint32_t LIMIT = (0xFFFFFFFFu / N) * N;  // draws above this would favour the first symbols
  for (size_t i = 0; i < length; i++) {
    uint32_t r = random();
    while (r >= LIMIT) r = random();
    out[i] = ALPHABET[r % N];
  }
  out[length] = '\0';
}

}  // namespace weblock
