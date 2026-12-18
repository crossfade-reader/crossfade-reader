#pragma once

#include <cstdint>
#include <cstdio>
#include <cstring>

// 7a-11, sound first: what the radio's reader task (RadioDevice.cpp) does besides reading the station - a
// broadcaster's song details, the station's logo - and when. The reader is one task, and while it waits on such a
// round it reads no sound. So a round starts only while the sound plays with plenty buffered, and it is cut off at a
// fixed time: the buffer cannot run out because of it. (7a-9: the BBC's programme service was asked 2 s after the
// sound began, with 10 s buffered; it took 7 s to say nothing, then 12 s for a handshake, and the sound ran out.)
// 7a-13: the logo also gets the time the station fills before the player starts (nothing plays then), and its
// round while the sound plays may take what the buffer can spare. (7a-12: of 12 stations none got its logo: two
// handshakes ran past 2.5 s, the rest never had 8 s buffered before the owner moved on.)
// Pure: no clock, no network. Host tests: test/radio_handoff.
namespace radio::extras {

// Sound buffered before a round may start. Live streams arrive at playing speed, so their buffer stays near the
// start burst, about 10 s (measured: ordinary MP3/AAC 3-13 s, BBC HLS 16-20 s); a higher bar meant extras almost
// never ran. 8 s still leaves three times the longest round (kRoundMs) in hand.
constexpr uint32_t kComfortMs = 8000;
// A round's whole time: the connect, the https handshake, the question and the answer. Past it the round is given
// up and its connection closed.
constexpr uint32_t kRoundMs = 2500;
// Song details: asked for this often while they answer, and this long after a time they did not.
constexpr uint32_t kDetailsEveryMs = 20000;
constexpr uint32_t kDetailsAfterFailMs = 60000;
// A logo's body is read a slice at a time between the station's own reads, so the stream keeps its turn. The
// slices stop (and the logo is tried again later) when the buffer falls under kLogoFloorMs or the body has taken
// kLogoBodyMs; after kLogoTries such tries the station plays on with the radio sign.
constexpr uint32_t kLogoFloorMs = 5000;
constexpr uint32_t kLogoBodyMs = 20000;
constexpr uint32_t kLogoSliceBytes = 8 * 1024;
// 7a-13: 15 s, not a minute: in 7a-12 the owner changed station before the minute was up, and no logo came.
constexpr uint32_t kLogoAfterFailMs = 15000;
constexpr int kLogoTries = 3;
// 7a-13, logos while the station fills: the time between the stream's open and the player's start (6-9 s on a
// station with no head start) is spent on the logo too. Its connect, handshake and answer's head get this long; the
// station is read on meanwhile (its connection stays open), and the player starts at its start level whatever the
// logo is doing. (7a-12: a handshake beside the earbuds took 0.6-2.7 s.)
constexpr uint32_t kLogoFillRoundMs = 6000;
// 7a-13, a logo's round while the sound plays: as long as the buffer can spare, keeping kLogoSpareMs of sound in
// hand at its end, at most kLogoRoundMaxMs; none when that is under kRoundMs. Song details keep kRoundMs.
constexpr uint32_t kLogoRoundMaxMs = 6000;
constexpr uint32_t kLogoSpareMs = 4000;
// 7a-13, logos ahead of time (Favorites and recently played, RadioHandoff.h aheadMayRun()): a logo's connect and
// answer's head get this long. Shorter than while a station fills: the earbuds may ask for the radio's idle Wi-Fi
// meanwhile and wait about 5 s for it, and a TCP connect cannot be cut short. A slower host gets its turn when its
// station plays.
constexpr uint32_t kAheadRoundMs = 4000;
// A logo larger than this is not fetched (7a-9: two stations' logos of 380 KB and 203 KB took 15 s each before the
// stream opened, and still did not arrive whole). The station keeps the radio sign, and the card remembers it.
constexpr uint32_t kLogoMaxBytes = 150 * 1024;

// How much sound `bytes` of the station hold at `perSecond` (0 when the rate is not known).
inline uint32_t bufferedMs(const uint32_t bytes, const uint32_t perSecond) {
  return perSecond == 0 ? 0 : static_cast<uint32_t>(static_cast<uint64_t>(bytes) * 1000u / perSecond);
}

// A station in pieces (HLS): its reading comes first while a piece is being read, or while the list is due to be
// asked again for the next one (the buffer is under what is held and the next look is due).
inline bool pieceDue(const bool pieceOpen, const uint32_t bufferedBytes, const uint32_t holdBytes, const bool lookDue) {
  return pieceOpen || (bufferedBytes < holdBytes && lookDue);
}

// What the reader sees when it could start a round.
struct Now {
  uint32_t bufferedBytes = 0;   // the station's bytes waiting in the ring
  uint32_t bytesPerSecond = 0;  // the station's rate: measured from a piece, named by its list, or its bit rate
  bool playing = false;         // the player is on the stream and not paused
  bool filling = false;         // 7a-13: the station is read and the player has not started on it (nor paused)
  bool delivering = false;      // 7a-13: the station's bytes are coming: a direct stream, or a piece being read
  bool pieceDue = false;        // see pieceDue()
  uint32_t playingForMs = 0;    // 7a-20: how long the player has been on the stream (0: not playing)
};

// A round of something that is not the stream may start now.
inline bool roundMayStart(const Now& n) {
  return n.playing && !n.pieceDue && bufferedMs(n.bufferedBytes, n.bytesPerSecond) >= kComfortMs;
}
// 7a-20: the song details (the BBC's programme service) as 7a-9 asked for them: a few seconds after the player starts
// and at their refresh times. 7a-11's gate (roundMayStart(): no piece due and 8 s in hand) was never met on the BBC's
// stations in pieces (6.4 s pieces arriving at playing speed: "a piece due in 100%" of passes, 7a-11c and 7a-19 logs),
// so the details came 19-46 s late or never. The round is cut at kRoundMs whatever happens, so the one protection kept
// is that the sound plays with more than that round in hand (kDetailsFloorMs).
constexpr uint32_t kDetailsAfterStartMs = 2000;
constexpr uint32_t kDetailsFloorMs = kRoundMs + 1000;
inline bool detailsMayStart(const Now& n) {
  return n.playing && n.playingForMs >= kDetailsAfterStartMs &&
         bufferedMs(n.bufferedBytes, n.bytesPerSecond) >= kDetailsFloorMs;
}

// 7a-13: the logo's round may start while the station fills: nothing plays yet, and the station's connection is
// open and bringing bytes (a station in pieces: a piece is being read), so it is read on beside the logo's connect.
inline bool logoFillMayStart(const Now& n) { return n.filling && !n.playing && n.delivering; }
// 7a-13: the time a logo's round may take while the sound plays (kLogoSpareMs of sound left at its end, at most
// kLogoRoundMaxMs); 0: no round.
inline uint32_t logoRoundMs(const Now& n) {
  const uint32_t ms = bufferedMs(n.bufferedBytes, n.bytesPerSecond);
  if (ms < kLogoSpareMs + kRoundMs) return 0;
  return ms - kLogoSpareMs < kLogoRoundMaxMs ? ms - kLogoSpareMs : kLogoRoundMaxMs;
}
// 7a-13b: a logo's round may start while the sound plays as soon as logoRoundMs() gives it a round, which is at
// kLogoSpareMs + kRoundMs buffered (6.5 s). It does not wait for kComfortMs as the song details do: stations that
// arrive at playing speed hold about 7 s, and under the 8 s bar their logo was never asked for again (7a-13 log:
// "buffer 6.5-7.3 s of 8.0 needed, under the bar in 100% of passes").
inline bool logoRoundMayStart(const Now& n) { return n.playing && !n.pieceDue && logoRoundMs(n) > 0; }
// A logo's slices may go on: while the station fills (7a-13), or while the sound plays with kLogoFloorMs in hand.
inline bool logoMayGoOn(const Now& n) {
  if (n.filling && !n.playing) return true;
  return n.playing && bufferedMs(n.bufferedBytes, n.bytesPerSecond) >= kLogoFloorMs;
}

// A logo that is too big: its answer says so before its body (Content-Length, -1 when it does not say), or its
// body has passed the limit.
inline bool logoTooBig(const long announced, const uint32_t got) {
  return announced > static_cast<long>(kLogoMaxBytes) || got > kLogoMaxBytes;
}

// A time limit on a 32-bit millisecond clock that may wrap (none until start()).
struct Deadline {
  uint32_t untilMs = 0;
  bool set = false;

  void start(const uint32_t nowMs, const uint32_t forMs) {
    untilMs = nowMs + forMs;
    set = true;
  }
  void clear() { set = false; }
  bool passed(const uint32_t nowMs) const { return set && static_cast<int32_t>(nowMs - untilMs) >= 0; }
  // What is left of it, at most `capMs` (capMs when none is set).
  uint32_t left(const uint32_t nowMs, const uint32_t capMs) const {
    if (!set) return capMs;
    if (passed(nowMs)) return 0;
    const uint32_t l = untilMs - nowMs;
    return l < capMs ? l : capMs;
  }
};

// When a kind of round is asked for next: everyMs after one that was answered, afterFailMs after one that was not.
struct Pace {
  uint32_t everyMs = 0;
  uint32_t afterFailMs = 0;
  uint32_t nextMs = 0;
  int fails = 0;  // in a row

  Pace(const uint32_t every, const uint32_t afterFail) : everyMs(every), afterFailMs(afterFail) {}
  bool due(const uint32_t nowMs) const { return static_cast<int32_t>(nowMs - nextMs) >= 0; }
  // A new station: asked for at the first chance.
  void reset(const uint32_t nowMs) {
    nextMs = nowMs;
    fails = 0;
  }
  void answered(const uint32_t nowMs) {
    fails = 0;
    nextMs = nowMs + everyMs;
  }
  void failed(const uint32_t nowMs) {
    fails++;
    nextMs = nowMs + afterFailMs;
  }
  // Cut short for a command or a lease (not the round's fault): asked again once the station is read again.
  void again(const uint32_t nowMs) { nextMs = nowMs; }
  // 7a-13: cut short by the sound's start (not the round's fault either, so not counted): asked again afterFailMs
  // later, under the rules for while the sound plays.
  void later(const uint32_t nowMs) { nextMs = nowMs + afterFailMs; }
};

// 7a-13b: Wikimedia's picture server answers 400 to a thumbnail of any width but its standard ones (measured: the
// directory's 1024px and 1890px addresses refused, 250px answered with 4 KB). Many stations' logos are such
// thumbnails. An address of the form https://upload.wikimedia.org/.../thumb/.../<digits>px-<name> is written to
// `out` with kWikimediaPx for its width and true is returned; any other address is left alone (false).
constexpr unsigned kWikimediaPx = 250;
inline bool wikimediaThumb(const char* in, char* out, const size_t cap) {
  static const char kHost[] = "upload.wikimedia.org/";
  const char* host = strstr(in, "://");
  if (!host || strncmp(host + 3, kHost, sizeof(kHost) - 1) != 0) return false;
  if (!strstr(host, "/thumb/")) return false;
  const char* name = strrchr(in, '/');
  if (!name) return false;
  name++;
  const char* p = name;
  while (*p >= '0' && *p <= '9') p++;
  if (p == name || strncmp(p, "px-", 3) != 0) return false;
  const int n = snprintf(out, cap, "%.*s%upx-%s", static_cast<int>(name - in), in, kWikimediaPx, p + 3);
  return n > 0 && static_cast<size_t>(n) < cap;
}

}  // namespace radio::extras
