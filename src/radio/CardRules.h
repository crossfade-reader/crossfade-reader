#pragma once

#include <strings.h>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "DownloadRules.h"
#include "RadioHls.h"

// 7a-15: the pure parts of a request on the radio's network code that hands its answer over as it comes
// (RadioDevice.h fetchStream(), CardDownload.h): when a secure connection may start, where a redirect goes, and what
// an answer means for a part of the file already on the card. No network, no card, no clock. Host tests:
// test/radio_handoff.
namespace radio::card {

// ---- Memory for a secure connection ----
// A handshake beside the earbud link and Wi-Fi keeps 3.2 to 3.7 KB of internal RAM while the connection is open, and
// takes a little more for a moment (7a-14: 5.7 KB free before Find's lookup, 2.0 KB with it up, 1.75 KB the lowest).
// wolfSSL's own memory is in PSRAM (RadioDevice.cpp tlsMalloc()), so what a connection takes from internal RAM is
// lwIP's and Wi-Fi's: the socket (its netconn, its receive mailbox and the TCP control block, under 0.5 KB together),
// the segments it sends (a pbuf of up to one 1440-byte segment with its headers, about 1.5 KB) and the frames it
// receives (Wi-Fi's receive buffers, 1600 bytes each, freed as lwIP hands their bytes on). The largest of these single
// pieces is one frame buffer: kSecureBlockFloor is that with the allocator's overhead, rounded up to 2 KB.
// 7a-18: until then the floor was 8 KB free, which refused Podcasts' Update and its downloads at 8032 free while
// handshakes beside the earbuds were succeeding from 9.2 KB down to 2.2 KB at their lowest. 6 KB free and a 2 KB
// block: what the logs showed a handshake to need, with the earbud link's own margin kept. The log of every attempt
// (RadioDevice.cpp) says the lowest internal RAM it saw, to check this against. A station's own stream is not held
// to it.
constexpr uint32_t kSecureFreeFloor = 6 * 1024;
constexpr uint32_t kSecureBlockFloor = 2 * 1024;
inline bool secureMayStart(const uint32_t freeInternal, const uint32_t largestInternal) {
  return freeInternal >= kSecureFreeFloor && largestInternal >= kSecureBlockFloor;
}

// ---- Redirects ----
// Podcast hosts pass an episode through chains of tracking hosts (six hops seen, network/HttpDownloader.cpp), across
// hosts and from http to https.
constexpr int kMaxRedirects = 10;

// Where a redirect's Location goes from `base`: a whole address, one without its scheme ("//host/path": base's
// scheme), one from the host's root ("/path"), or one beside base's own path ("file.mp3"). A whole address and
// "/path" give what the radio's code gave before 7a-15. False: it would not fit cap (needed: its whole length, for
// the log), or base is not an address; out is "" then.
inline bool redirectTarget(const char* base, const char* location, char* out, const size_t cap, size_t& needed) {
  if (location[0] == '/' && location[1] == '/') {
    out[0] = '\0';
    needed = 0;
    const bool secure = strncasecmp(base, "https://", 8) == 0;
    if (!secure && strncasecmp(base, "http://", 7) != 0) return true;
    const int n = snprintf(out, cap, "%s:%s", secure ? "https" : "http", location);
    if (n < 0 || static_cast<size_t>(n) >= cap) {
      out[0] = '\0';
      needed = n < 0 ? 0 : static_cast<size_t>(n);
      return false;
    }
    return true;
  }
  return hls::resolve(base, location, out, cap, needed);
}

// ---- The answer's head ----
struct Answer {
  int code = 0;
  int64_t length = -1;      // Content-Length; -1: not said
  int64_t rangeFirst = -1;  // Content-Range: the first byte sent, and the whole file's size; -1: none
  int64_t rangeTotal = -1;
  // 7a-27: the file's version as the server names it (a strong ETag, else Last-Modified; "": none), and whether it
  // says it takes ranges (Accept-Ranges: bytes).
  char version[72] = "";
  bool acceptRanges = false;
  // rc3: the answer's ETag (a weak one too) and Last-Modified as sent, for a podcast feed's conditional request next
  // time (If-None-Match, If-Modified-Since). "": none, or too long to keep.
  char etag[72] = "";
  char lastModified[40] = "";
};

// "bytes 100-199/1000" (first 100, total 1000) or "bytes */1000" (first -1). False: neither.
inline bool parseContentRange(const char* v, int64_t& first, int64_t& total) {
  first = total = -1;
  while (*v == ' ') v++;
  if (strncasecmp(v, "bytes", 5) != 0) return false;
  v += 5;
  while (*v == ' ' || *v == '=') v++;
  if (*v == '*') {
    v++;
  } else {
    char* end = nullptr;
    const long long a = strtoll(v, &end, 10);
    if (end == v || *end != '-' || a < 0) return false;
    v = end + 1;
    const long long b = strtoll(v, &end, 10);
    if (end == v || b < a) return false;
    v = end;
    first = a;
  }
  if (*v != '/') return false;
  char* end = nullptr;
  const long long t = strtoll(v + 1, &end, 10);
  if (end == v + 1 || t <= 0 || (first >= 0 && t <= first)) {
    first = -1;
    return false;
  }
  total = t;
  return true;
}

// ---- A part already on the card ----
// A file comes in as "<path>.part"; "<path>.part.len" holds the whole file's size as the server gave it when the part
// was begun (network/HttpDownloader.cpp writes the same two files: a part begun by either goes on with either).
// have: the part's size; heldTotal: the size in .len (0: none). The part is gone on from only when both say it is a
// part of a larger file; else the file is asked for whole.
inline uint64_t resumeFrom(const uint64_t have, const uint64_t heldTotal) {
  return have > 0 && heldTotal > have ? have : 0;
}

// What an answer (200 or 206) to a request from byte `from` (0: the whole file) means for the part.
enum class Take : uint8_t {
  Fresh,    // the whole file from its first byte (asked for so, or a Range the server did not honour): begun again
  Append,   // the rest of the file, from the part's end: added to it
  Changed,  // not the file the part was begun from (another size), or another range: the part goes, asked again whole
};
// total: the whole file's size when the answer says it (0: not said).
inline Take take(const uint64_t from, const uint64_t heldTotal, const Answer& a, uint64_t& total) {
  total = 0;
  if (a.code != 206) {
    total = a.length > 0 ? static_cast<uint64_t>(a.length) : 0;
    return Take::Fresh;
  }
  if (from == 0 || a.rangeFirst < 0 || static_cast<uint64_t>(a.rangeFirst) != from || a.rangeTotal <= 0) {
    return Take::Changed;
  }
  total = static_cast<uint64_t>(a.rangeTotal);
  return heldTotal == 0 || total == heldTotal ? Take::Append : Take::Changed;
}

// 7a-27: a part may also be gone on from without the file's size (a calendar sent in chunks names none), when the
// answer it was begun from named the file's version and said the server takes ranges (tagged): the rest is asked for
// with "If-Range: <version>", so a file that changed since comes whole (200, Take::Fresh: the part begins again) and
// the same file comes as 206 from the part's end (Take::Append). A 206 that names another version is Changed too.
inline uint64_t resumeFromTagged(const uint64_t have, const uint64_t heldTotal, const bool tagged) {
  if (have == 0) return 0;
  if (heldTotal > have) return have;
  return heldTotal == 0 && tagged ? have : 0;
}
// The answer begun from may be gone on from in pieces: it named its version and takes ranges.
inline bool taggable(const Answer& a) { return a.acceptRanges && a.version[0] != '\0'; }
// A 206 to a tagged part: the version it names, when it names one, is the part's.
inline bool versionAgrees(const char* held, const Answer& a) {
  return held[0] == '\0' || a.version[0] == '\0' || strcmp(held, a.version) == 0;
}

// 7a-27: a calendar larger than one borrow of the network beside a station comes in pieces, one borrow each: a piece
// cut at the station's floor with its part kept and taggable goes on in the next borrow from the part's end, at most
// kCalendarPiecesMax borrows in one update; a piece that began the file again (it changed, or the server sent it
// whole), or any other end, stops it. What did not come whole is dropped (one temporary file serves every calendar,
// so a part is never kept for another update).
constexpr int kCalendarPiecesMax = 4;
enum class Piece : uint8_t { Done, Next, Stop };
inline Piece nextPiece(const bool done, const bool floorCut, const bool partKept, const bool resumable,
                       const bool begunAgain, const int piecesSoFar) {
  if (done) return Piece::Done;
  if (floorCut && partKept && resumable && !(begunAgain && piecesSoFar > 1) && piecesSoFar < kCalendarPiecesMax) {
    return Piece::Next;
  }
  return Piece::Stop;
}

// 7a-28: a calendar cut at the station's floor that cannot come in pieces (no version or no ranges) is marked too
// large to fetch beside a station: later updates beside one leave it at once (7a-27 at 684.7 s: Work, 64614 bytes in
// a 4.2 s borrow, then dropped, on every update). Fetched without a station, it keeps the mark unless its whole size
// shows it fits in what came in one borrow then.
inline bool markTooLarge(const bool done, const bool floorCut, const bool resumable) {
  return !done && floorCut && !resumable;
}
inline bool skipBesideStation(const bool marked, const bool station) { return marked && station; }
inline bool keepTooLarge(const uint64_t wholeBytes, const uint64_t oneBorrowBytes) { return wholeBytes > oneBorrowBytes; }

// An error answer to a part's Range: 416, the part is past the file's end (the file changed). Begun again whole.
inline bool rangeRefused(const uint64_t from, const int code) { return from > 0 && code == 416; }

// A part is not kept after a 4xx answer: the address is gone or refused, or the part does not fit it. A 5xx (the
// server's own trouble) and a dropped connection keep it for the next try.
inline bool dropPartAfter(const int code) { return code >= 400 && code < 500; }

inline bool tooLarge(const uint64_t bytes, const uint64_t maxBytes) { return maxBytes > 0 && bytes > maxBytes; }

// The body ended by its own length (or the last chunk), and the file is all there when its size was said.
inline bool complete(const bool bodyEnded, const uint64_t bytes, const uint64_t total) {
  return bodyEnded && (total == 0 || bytes == total);
}

// "Range: bytes=<from>-\r\n", or "" for the whole file.
inline void rangeLine(const uint64_t from, char* out, const size_t cap) {
  if (from == 0) {
    if (cap) out[0] = '\0';
    return;
  }
  snprintf(out, cap, "Range: bytes=%llu-\r\n", static_cast<unsigned long long>(from));
}

// ---- One request, its answer handed over as it comes ----
// The device's (RadioDevice.h fetchStream()) and the simulator's stand-in (CardDownload.cpp).
struct StreamAsk {
  const char* url = nullptr;
  const char* extra = "";  // more request lines, each ending "\r\n" (a Range)
  bool partial = false;    // a 206 answer is taken (a Range was asked for)
  void* ctx = nullptr;
  bool (*cut)(void* ctx) = nullptr;                               // asked every few ms: true ends the request
  bool (*head)(void* ctx, const Answer& a) = nullptr;             // a 200 / 206 answer's head: false reads no body
  bool (*body)(void* ctx, const uint8_t* p, size_t n) = nullptr;  // the body, a piece at a time: false stops
  // 7a-18: the settings its connection gets (DownloadRules.h; FastDownload.h Scope).
  dl::Mode mode = dl::Mode::BesideBluetooth;
  // 7a-18: two pieces in turn, so the caller may still be writing the last one to the card while the next is read:
  // body()'s bytes stay valid until the call after the next. settle() is called before the request lets go of its
  // buffers (the caller waits for its last write there), whatever way it ends.
  bool twoPieces = false;
  void (*settle)(void* ctx) = nullptr;
  // 7a-23 (the widgets, CosmosFetch.cpp): "POST" with `send` as its body (no redirect followed; nullptr: GET). An
  // Accept line in `extra` replaces the default "Accept: */*".
  const char* method = nullptr;
  const uint8_t* send = nullptr;
  size_t sendLen = 0;
  // 7a-23: how long the answer's head is waited for (0: the usual, RadioDevice.cpp kHeadTimeoutMs).
  uint32_t headWaitMs = 0;
  // rc3: body() gets at most this much at a time (0: kPieceBytes), so a feed's parser can stop sooner.
  size_t pieceBytes = 0;
};
enum class End : uint8_t {
  Whole,      // the body ended by its own length (or Connection: close with none said)
  Short,      // the connection ended before that
  Stalled,    // no bytes for kStallMs
  Cut,        // cut() said so
  Stopped,    // head() or body() said so
  NoWifi,     // no saved network joined, or Wi-Fi is another screen's
  Busy,       // the network could not be had from the radio's reader
  LowMemory,  // under the floor for a secure connection (secureMayStart()): none started
  Refused,    // an answer other than 200 / 206 (code)
  NoAnswer,   // no connection, no head
  NoMemory,   // no buffer for the body
  Yielded,    // 7a-18: the main task wanted the network (Find, the station list): stopped at a piece, to go on after
  Floor,      // 7a-27: a borrow cut at the station's floor (RadioHandoff.h): the server was answering; the part is kept
};
struct StreamResult {
  End end = End::NoAnswer;
  int code = 0;        // the last answer's status; 0: none came
  uint64_t bytes = 0;  // body bytes handed over
  char error[64] = "";
  uint32_t lowestInternal = 0;  // 7a-18: the lowest internal RAM free seen while it ran (0: not measured)
  bool headLate = false;  // 7a-23: connected, and no answer's head came within its wait (NoAnswer)
};
constexpr uint32_t kStallMs = 30000;
constexpr size_t kPieceBytes = 32 * 1024;  // body() gets at most this much at a time (one card write's worth)

// 7a-23: a file whose server sends no answer's head within the usual wait (6 s) is asked once more, waiting this long
// for it, before it fails (7a-21: a chapter of archive.org's that did not answer in 6 s paused its whole book). Once
// per download; a connection that never came up, or an answer cut short, is not asked again here.
constexpr uint32_t kSlowHeadWaitMs = 15000;
inline bool slowRetryDue(const End e, const bool headLate, const bool retried) {
  return e == End::NoAnswer && headLate && !retried;
}

inline const char* endName(const End e) {
  switch (e) {
    case End::Whole:
      return "whole";
    case End::Short:
      return "cut off by the server";
    case End::Stalled:
      return "stalled";
    case End::Cut:
      return "stopped by the user";
    case End::Stopped:
      return "stopped";
    case End::NoWifi:
      return "no Wi-Fi";
    case End::Busy:
      return "network busy";
    case End::LowMemory:
      return "internal RAM short";
    case End::Refused:
      return "refused";
    case End::NoAnswer:
      return "no answer";
    case End::NoMemory:
      return "no memory";
    case End::Yielded:
      return "the network was wanted";
    case End::Floor:
      return "cut to keep the station playing";
  }
  return "?";
}

}  // namespace radio::card
