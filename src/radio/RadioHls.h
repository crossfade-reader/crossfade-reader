#pragma once

#include <strings.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

// The addresses the radio's reader task asks for (RadioDevice.cpp), and the numbers of a station's pieces (HLS).
// Pure: no network, no log. Host tests: test/radio_handoff.
namespace radio::hls {

// 7a-13: the longest address kept whole: a list's, a piece's, a redirect's (Live365's pieces are about 560
// characters, and were cut at 500 so that none opened). One that is longer is not cut: the station cannot be played.
constexpr size_t kAddressMax = 1024;

inline bool isHttp(const char* url) {
  return strncasecmp(url, "http://", 7) == 0 || strncasecmp(url, "https://", 8) == 0;
}

// secure: the address is https (7a-5).
inline bool splitUrl(const char* url, char* host, const size_t hostLen, uint16_t& port, const char*& path,
                     bool& secure) {
  secure = strncasecmp(url, "https://", 8) == 0;
  if (!secure && strncasecmp(url, "http://", 7) != 0) return false;
  const char* h = url + (secure ? 8 : 7);
  const char* slash = strpbrk(h, "/?");
  path = slash ? slash : "/";
  const size_t hostPart = slash ? static_cast<size_t>(slash - h) : strlen(h);
  const char* at = static_cast<const char*>(memchr(h, '@', hostPart));
  if (at) return false;  // a name and password in the address: not sent
  const char* colon = static_cast<const char*>(memchr(h, ':', hostPart));
  const size_t nameLen = colon ? static_cast<size_t>(colon - h) : hostPart;
  if (nameLen == 0 || nameLen >= hostLen) return false;
  memcpy(host, h, nameLen);
  host[nameLen] = '\0';
  port = colon ? static_cast<uint16_t>(atoi(colon + 1)) : secure ? 443 : 80;
  return port != 0;
}

// An address named in a list, against the list's own address. 7a-13: false when the whole address would not fit
// `cap` (needed: its length, for the log; nothing is cut short). out is "" then, and when base is not an address.
inline bool resolve(const char* base, const char* name, char* out, const size_t cap, size_t& needed) {
  out[0] = '\0';
  needed = 0;
  int n = 0;
  if (isHttp(name)) {
    n = snprintf(out, cap, "%s", name);
  } else {
    char host[96];
    uint16_t port = 80;
    const char* path = "/";
    bool secure = false;
    if (!splitUrl(base, host, sizeof(host), port, path, secure)) return true;
    char root[120];  // the scheme, a host name under 96 characters and a port: it fits
    if (port == (secure ? 443 : 80)) {
      snprintf(root, sizeof(root), "%s://%s", secure ? "https" : "http", host);
    } else {
      snprintf(root, sizeof(root), "%s://%s:%u", secure ? "https" : "http", host, static_cast<unsigned>(port));
    }
    if (name[0] == '/') {
      n = snprintf(out, cap, "%s%s", root, name);
    } else {
      // The list's folder: its path up to the last '/' before any '?' (read in place: it may be long).
      const char* query = strchr(path, '?');
      size_t dirLen = query ? static_cast<size_t>(query - path) : strlen(path);
      while (dirLen > 0 && path[dirLen - 1] != '/') dirLen--;
      n = dirLen == 0 ? snprintf(out, cap, "%s/%s", root, name)
                      : snprintf(out, cap, "%s%.*s%s", root, static_cast<int>(dirLen), path, name);
    }
  }
  if (n < 0 || static_cast<size_t>(n) >= cap) {
    out[0] = '\0';
    needed = n < 0 ? 0 : static_cast<size_t>(n);
    return false;
  }
  return true;
}

// 7a-13: a list whose numbers start again well below the piece wanted next. Live365 numbers each listening session's
// pieces from 0, and a station opened again after trouble (or after a long pause) is a new session: its list is
// followed as a new one. A list a piece or two late (a slow server) is waited for as before.
constexpr uint64_t kStartedOverSlack = 3;
inline bool startedOver(const uint64_t nextSeq, const uint64_t first, const int count) {
  return nextSeq > first + static_cast<uint64_t>(count) + kStartedOverSlack;
}

// ---- A piece's start (7a-13) ----
// A piece that is not a transport stream ("packed audio": MP3, or AAC in ADTS frames) starts with an ID3 tag (Apple's
// PRIV timestamp, often the title too). The tag is not sound: it is left out of the ring, at the start of EVERY piece.
// For MP3 this matters at each join: a piece's first frame borrows up to 511 bytes from the frames before it (the bit
// reservoir; Live365, 7a-13 capture), and the MP3 decoder (minimp3) starts over whenever it has to look for a frame,
// so a tag between two pieces would cost a frame and a click at every join. The first frame header after the tag
// says what the sound is.

// The length of the ID3v2 tag whose 10-byte header is at d: header, body and footer; 0 when it is not one.
inline uint32_t id3TagLength(const uint8_t* d) {
  if (d[0] != 'I' || d[1] != 'D' || d[2] != '3') return 0;
  if (d[3] < 2 || d[3] > 4 || d[4] == 0xFF || ((d[6] | d[7] | d[8] | d[9]) & 0x80)) return 0;
  const uint32_t body = (static_cast<uint32_t>(d[6]) << 21) | (static_cast<uint32_t>(d[7]) << 14) |
                        (static_cast<uint32_t>(d[8]) << 7) | d[9];
  return 10 + body + ((d[5] & 0x10) ? 10 : 0);
}

// An MPEG audio layer III frame header at p (4 bytes): its sync, a version that exists (1, 2 or 2.5), layer III, and
// a bit rate and a sample rate that exist.
inline bool mp3Header(const uint8_t* p) {
  if (p[0] != 0xFF || (p[1] & 0xE0) != 0xE0) return false;
  const int version = (p[1] >> 3) & 3;  // 3: MPEG 1, 2: MPEG 2, 0: MPEG 2.5, 1: none
  const int layer = (p[1] >> 1) & 3;    // 1: layer III
  const int bitrate = p[2] >> 4;        // 0: free, 15: none
  const int rate = (p[2] >> 2) & 3;     // 3: none
  return version != 1 && layer == 1 && bitrate != 0 && bitrate != 15 && rate != 3;
}

// An ADTS (AAC) frame header at p (7 bytes): its sync with layer 0, a sample rate that exists, a frame longer than
// its header.
inline bool adtsHeader(const uint8_t* p) {
  if (p[0] != 0xFF || (p[1] & 0xF6) != 0xF0 || ((p[2] >> 2) & 0x0F) >= 13) return false;
  const uint32_t length = (static_cast<uint32_t>(p[3] & 3) << 11) | (static_cast<uint32_t>(p[4]) << 3) | (p[5] >> 5);
  return length > 7;
}

// A piece that is a transport stream (TS packets, each starting 0x47): its sound is AAC, taken out of its packets.
inline bool transportStream(const uint8_t first) { return first == 0x47; }

enum class Codec : uint8_t { Unknown, Mp3, Aac };

// What the frame header at p says (n bytes there; Unknown with too few, or with no header).
inline Codec codecAt(const uint8_t* p, const size_t n) {
  if (n >= 4 && mp3Header(p)) return Codec::Mp3;
  if (n >= 7 && adtsHeader(p)) return Codec::Aac;
  return Codec::Unknown;
}

// Takes a piece's bytes as they come, in reads of any size: its ID3 tags (of any size, one after another) are left
// out, the rest is handed on as sound, and the first frame header after them says the codec. Up to kHold bytes are
// held back while a tag's header or that frame header is not whole yet.
class PieceStart {
 public:
  static constexpr size_t kHold = 10;  // an ID3 tag's header
  static constexpr size_t kHead = 7;   // enough for either frame header

  // A new piece.
  void begin() { *this = PieceStart(); }

  // `n` more bytes of the piece; its sound goes to sound(p, len).
  template <typename Sound>
  void feed(const uint8_t* d, size_t n, Sound&& sound) {
    while (n > 0) {
      if (phase_ == Phase::Sound) {
        sound(d, n);
        return;
      }
      if (phase_ == Phase::Skip) {
        const size_t k = n < skip_ ? n : static_cast<size_t>(skip_);
        skip_ -= k;
        tagBytes_ += k;
        d += k;
        n -= k;
        if (skip_ == 0) phase_ = Phase::Tag;  // another tag may follow
        continue;
      }
      const size_t want = phase_ == Phase::Tag ? kHold : kHead;
      size_t k = held_ < want ? want - held_ : 0;
      if (k > n) k = n;
      memcpy(hold_ + held_, d, k);
      held_ += k;
      d += k;
      n -= k;
      if (phase_ == Phase::Tag) {
        const size_t look = held_ < 3 ? held_ : 3;
        if (memcmp(hold_, "ID3", look) != 0) {
          phase_ = Phase::Head;  // not a tag: these bytes are the sound's first
        } else if (held_ < kHold) {
          continue;  // a tag's header, not whole yet (n is 0 here)
        } else if (const uint32_t len = id3TagLength(hold_)) {
          tagBytes_ += kHold;
          skip_ = len - kHold;
          held_ = 0;
          phase_ = skip_ > 0 ? Phase::Skip : Phase::Tag;
          continue;
        } else {
          phase_ = Phase::Head;  // "ID3" with a header that is not a tag's: sound, as it comes
        }
      }
      if (held_ < kHead && n == 0) return;  // the frame header is not whole yet
      startSound(sound);
    }
  }

  // The piece is over: what is held is sound.
  template <typename Sound>
  void end(Sound&& sound) {
    if (phase_ == Phase::Tag || phase_ == Phase::Head) {
      if (held_ > 0) startSound(sound);
    }
  }

  // Unknown until the first sound bytes were handed on.
  Codec codec() const { return codec_; }
  bool soundBegun() const { return phase_ == Phase::Sound; }
  uint64_t tagBytes() const { return tagBytes_; }  // left out of this piece so far

 private:
  enum class Phase : uint8_t { Tag, Skip, Head, Sound };

  template <typename Sound>
  void startSound(Sound&& sound) {
    codec_ = codecAt(hold_, held_);
    phase_ = Phase::Sound;
    const size_t held = held_;
    held_ = 0;
    if (held > 0) sound(hold_, held);
  }

  Phase phase_ = Phase::Tag;
  uint8_t hold_[kHold] = {};
  size_t held_ = 0;
  uint64_t skip_ = 0;
  uint64_t tagBytes_ = 0;
  Codec codec_ = Codec::Unknown;
};

}  // namespace radio::hls
